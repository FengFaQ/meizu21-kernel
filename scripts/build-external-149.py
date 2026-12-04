#!/usr/bin/env python3
# -*- coding: utf-8 -*-
# SPDX-License-Identifier: GPL-2.0-only
"""Build all 149 out-of-tree modules of the MZ21 open-source release.

Stages (fixed order):  pass1 -> retry -> special3 -> addons3

  pass1     138 base modules in one topological pass from external-build-149.tsv
  retry     btpower, stm_nfc_i2c, rmnet_core, ubwcp + the qca direct retry
  special3  frpc-adsprpc, msm-eva (private O copies), stub_dlkm (main O)
  addons3   camera, mz_qbt_handler, stability_test

Every source path in the table is relative to the release repository's
``external/`` directory.  No host-specific absolute path is baked in: the
kernel tree, kernel output tree, external root, toolchain and output directory
are all explicit arguments.  Tokens accepted inside table fields:

  @EXT@        external root (or the private ext-work copy)
  @K@          kernel source tree
  @O@          kernel output tree (O=)
  @TOOLCHAIN@  toolchain bin directory
  @COMPAT@     private compatibility include root under --out
  @SRC@        alias of @EXT@ (legacy manifests)

The builder never writes into --ext-root.  When the exported tree still
carries exFAT ``SYMLINK.txt`` placeholders or needs the pure-archive links, it
copies the tree to --ext-work and restores the links there.

make(1) runs with TMPDIR on tmpfs when the output filesystem is exFAT/vfat,
because GNU make's jobserver needs mkfifo(2), which exFAT cannot provide.
"""

from __future__ import annotations

import argparse
import csv
import glob
import hashlib
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

STAGES = ("pass1", "retry", "special3", "addons3")
REQUIRED_COLS = ("stage", "module", "ko_name", "src_subdir",
                 "kbuild_extra_args", "provider_symvers", "extra_configs")

# Canonical release names that predate the final external/ layout.
CANONICAL_ALIASES = {
    "eva-msm": "modules-src/msm_eva",
    "stub-codecs": "audio-kernel-ar/asoc/codecs",
}

UNSUPPORTED_FS = {"exfat", "msdos", "vfat", "fuseblk"}


def say(msg):
    print(msg, flush=True)


def warn(msg):
    print("build-external-149: WARN: " + msg, file=sys.stderr, flush=True)


def die(msg, rc=2):
    print("build-external-149: ERROR: " + msg, file=sys.stderr, flush=True)
    sys.exit(rc)


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


def fs_type(path):
    try:
        out = subprocess.run(["stat", "-f", "-c", "%T", path],
                             capture_output=True, text=True)
        return out.stdout.strip() or "unknown"
    except OSError:
        return "unknown"


def which(name, toolchain):
    if toolchain:
        p = os.path.join(toolchain, name)
        if os.path.isfile(p) and os.access(p, os.X_OK):
            return p
    return shutil.which(name) or ""


def fs_magic(path):
    try:
        out = subprocess.run(["stat", "-f", "-c", "%t", path],
                             capture_output=True, text=True)
        return (out.stdout.strip() or "").lower()
    except OSError:
        return ""


# Linux statfs magic numbers for filesystems that cannot host a kernel build.
BAD_MAGIC = {"2011bab0", "4d44", "5346544e", "65735546"}


def unsupported_fs(path):
    return fs_type(path) in UNSUPPORTED_FS or fs_magic(path) in BAD_MAGIC


def is_tmpfs(path):
    return fs_type(path) == "tmpfs"


class Builder:
    def __init__(self, args):
        self.args = args
        self.ext_root = os.path.abspath(args.ext_root)
        self.kernel_src = os.path.abspath(args.kernel_src)
        self.kernel_out = os.path.abspath(args.kernel_out)
        self.out = os.path.abspath(args.out)
        self.toolchain = os.path.abspath(args.toolchain_bin) if args.toolchain_bin else ""
        self.ext_work = os.path.abspath(args.ext_work) if args.ext_work else ""
        self.compat = os.path.join(self.out, ".compat")
        self.jobs = args.jobs
        self.dry = args.dry_run
        self.allow_existing = args.allow_existing
        self.rows = []
        self.by_name = {}
        self.results = []
        self.produced = set()
        self.failed_providers = set()
        self.tmpdir = ""
        self.tmpdir_auto = False

    # ------------------------------------------------------------------ setup
    def load_manifest(self):
        path = self.args.manifest
        if not os.path.isfile(path):
            die("manifest not found: %s" % path)
        with open(path, encoding="utf-8", newline="") as f:
            rd = csv.DictReader(f, delimiter="\t")
            missing = [c for c in REQUIRED_COLS if c not in (rd.fieldnames or [])]
            if missing:
                die("manifest missing columns: %s" % ",".join(missing))
            self.rows = [r for r in rd if (r.get("module") or "").strip()]
        if len(self.rows) != 149:
            die("manifest has %d rows, expected 149" % len(self.rows))
        names = [r["module"].strip() for r in self.rows]
        if len(set(names)) != 149:
            die("manifest has duplicate module names")
        for r in self.rows:
            r["module"] = r["module"].strip()
            r["stage"] = r["stage"].strip()
            r["src_subdir"] = r["src_subdir"].strip()
            if r["stage"] not in STAGES:
                die("module %s: unknown stage %r" % (r["module"], r["stage"]))
            sub = r["src_subdir"]
            if not sub or os.path.isabs(sub) or ".." in sub.replace("\\", "/").split("/"):
                die("module %s: src_subdir must be a relative path under external/: %r"
                    % (r["module"], sub))
        for r in self.rows:
            self.by_name[r["module"]] = r
        counts = {s: sum(1 for r in self.rows if r["stage"] == s) for s in STAGES}
        say("MANIFEST=%s rows=149 stages=%s"
            % (path, " ".join("%s=%d" % (k, counts[k]) for k in STAGES)))
        if (counts["pass1"] + counts["retry"] != 143
                or counts["special3"] != 3 or counts["addons3"] != 3):
            die("stage distribution is %r; expected pass1+retry=143 special3=3 addons3=3"
                % counts)

    def resolve_tmpdir(self):
        if self.args.tmpdir:
            p = os.path.abspath(self.args.tmpdir)
            os.makedirs(p, exist_ok=True)
            if unsupported_fs(p):
                base = ""
                for cand in ("/dev/shm", "/run/user/%d" % os.getuid(), "/tmp"):
                    if os.path.isdir(cand) and is_tmpfs(cand):
                        base = cand
                        break
                if base:
                    self.tmpdir = os.path.join(base, "mz21-ext149-%d" % os.getpid())
                    os.makedirs(self.tmpdir, exist_ok=True)
                    self.tmpdir_auto = True
                    say("TMPDIR_RELOCATED=%s (explicit --tmpdir %s is on %s)"
                        % (self.tmpdir, p, fs_type(p)))
                    return
            self.tmpdir = p
            return
        out_fs = fs_type(self.out)
        out_bad = unsupported_fs(self.out)
        env_tmp = os.environ.get("TMPDIR", "")
        candidates = []
        if out_bad:
            for cand in ("/dev/shm", "/run/user/%d" % os.getuid(), "/tmp", env_tmp):
                if cand and os.path.isdir(cand) and is_tmpfs(cand):
                    candidates.append(cand)
            base = candidates[0] if candidates else (env_tmp or tempfile.gettempdir())
            p = os.path.join(base, "mz21-ext149-%d" % os.getpid())
            os.makedirs(p, exist_ok=True)
            self.tmpdir = p
            self.tmpdir_auto = True
            say("TMPDIR_ON_TMPFS=%s out_fs=%s" % (p, out_fs))
        else:
            p = env_tmp or tempfile.gettempdir()
            os.makedirs(p, exist_ok=True)
            self.tmpdir = p
            say("TMPDIR=%s out_fs=%s" % (p, out_fs))

    def child_env(self):
        env = dict(os.environ)
        if self.toolchain:
            env["PATH"] = self.toolchain + ":" + env.get("PATH", "/usr/bin:/bin")
        env["TMPDIR"] = self.tmpdir
        env["LC_ALL"] = "C"
        env["TZ"] = "UTC"
        env["ARCH"] = "arm64"
        env["LLVM"] = "1"
        env["LLVM_IAS"] = "1"
        env.pop("MAKEFLAGS", None)
        env.pop("MFLAGS", None)
        return env

    # ----------------------------------------------------------- ext work tree
    def _restore_links(self, root):
        """Recreate symlinks described by SYMLINK.txt and pure-archive links."""
        restored = 0
        for dirpath, _dirs, files in os.walk(root):
            if "SYMLINK.txt" not in files:
                continue
            txt = os.path.join(dirpath, "SYMLINK.txt")
            try:
                data = open(txt, encoding="utf-8", errors="replace").read()
            except OSError:
                continue
            m = re.search(r"link path\s*:\s*(\S+)", data)
            t = re.search(r"target\s*:\s*(\S+)", data)
            if not m or not t:
                continue
            rel, target = m.group(1), t.group(1)
            link = os.path.join(root, rel)
            if (os.path.isdir(link) and not os.path.islink(link)
                    and os.path.isfile(os.path.join(link, "SYMLINK.txt"))):
                shutil.rmtree(link)
            elif os.path.lexists(link):
                continue
            parent = os.path.dirname(link)
            os.makedirs(parent, exist_ok=True)
            try:
                os.symlink(target, link)
                restored += 1
            except OSError:
                pass
        # pure link archives (layout.tar.gz / overlay.tar.gz)
        dataipa = os.path.join(root, "dataipa")
        if not os.path.lexists(dataipa):
            try:
                os.symlink("src-cand-7239069", dataipa)
                restored += 1
            except OSError:
                pass
        qca_plat = os.path.join(root, "qca", "platform")
        if os.path.isdir(os.path.join(root, "qca")) and not os.path.lexists(qca_plat):
            try:
                os.symlink("../wlan-platform", qca_plat)
                restored += 1
            except OSError:
                pass
        ov = os.path.join(root, "overlay", "inc", "net")
        os.makedirs(ov, exist_ok=True)
        for h in ("cnss2.h", "cnss_utils.h", "icnss2.h", "cnss_nl.h", "cnss_prealloc.h"):
            link = os.path.join(ov, h)
            if not os.path.lexists(link):
                try:
                    os.symlink("../../../wlan-platform/inc/" + h, link)
                    restored += 1
                except OSError:
                    pass
        return restored

    def prepare_ext_work(self):
        """Return the root the builds run against (never --ext-root itself when
        the export still needs link restoration)."""
        need_copy = False
        symlink_files = []
        for dirpath, _dirs, files in os.walk(self.ext_root):
            if "SYMLINK.txt" in files:
                symlink_files.append(dirpath)
        if symlink_files:
            need_copy = True
        dataipa = os.path.join(self.ext_root, "dataipa")
        overlay = os.path.join(self.ext_root, "overlay", "inc", "net")
        if not os.path.lexists(dataipa) or not os.path.isdir(overlay):
            need_copy = True
        if not need_copy:
            self.ext_work = self.ext_root
            say("EXT_WORK=%s (source tree is link-complete)" % self.ext_work)
            return
        if self.ext_work and os.path.abspath(self.ext_work) == self.ext_root:
            die("--ext-work equals --ext-root but %d SYMLINK.txt placeholders need "
                "restoration; pass a writable --ext-work directory" % len(symlink_files))
        if not self.ext_work:
            self.ext_work = os.path.join(self.out, "ext-work")
        if self.dry:
            say("EXT_WORK_DRYRUN=%s symlink_placeholders=%d (copy skipped in --dry-run)"
                % (self.ext_work, len(symlink_files)))
            return
        if (not os.path.isdir(self.ext_work) or self.args.refresh_ext_work
                or not os.path.isfile(os.path.join(self.ext_work, "EXPORT-README.md"))):
            if os.path.isdir(self.ext_work):
                shutil.rmtree(self.ext_work)
            say("EXT_WORK_COPY %s -> %s" % (self.ext_root, self.ext_work))
            os.makedirs(self.ext_work, exist_ok=True)
            rc = subprocess.run(["cp", "-a", self.ext_root + "/.", self.ext_work + "/"],
                                stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
            if rc.returncode != 0:
                die("copy of external/ failed: %s" % rc.stderr.decode("utf-8", "replace")[:300])
        n = self._restore_links(self.ext_work)
        say("EXT_WORK=%s links_restored=%d" % (self.ext_work, n))

    # --------------------------------------------------------------- path rules
    def _under(self, base, path):
        return path == base or path.startswith(base + os.sep)

    def source_dir(self, row):
        sub = row["src_subdir"]
        root0 = self.ext_work if (self.ext_work and os.path.isdir(self.ext_work)) else self.ext_root
        if not os.path.isdir(os.path.join(root0, sub)) and sub in CANONICAL_ALIASES:
            sub = CANONICAL_ALIASES[sub]
        if self.args.alias:
            for item in self.args.alias:
                k, _, v = item.partition("=")
                if sub == k or row["src_subdir"] == k:
                    sub = v
                    break
        root = self.ext_work if (self.ext_work and os.path.isdir(self.ext_work)) else self.ext_root
        p = os.path.abspath(os.path.join(root, sub))
        if not self._under(os.path.abspath(root), p):
            raise ValueError("src escapes external root: %s" % row["src_subdir"])
        return p

    def expand(self, text, row):
        s = text or ""
        ext = self.ext_work if (self.ext_work and os.path.isdir(self.ext_work)) else self.ext_root
        s = (s.replace("@EXT@", ext).replace("@SRC@", ext)
              .replace("@K@", self.kernel_src).replace("@O@", self.kernel_out)
              .replace("@TOOLCHAIN@", self.toolchain).replace("@COMPAT@", self.compat))
        # external/overlay is a pure-link archive member that the export cannot
        # store; redirect that one include root to the generated compat tree.
        ov = os.path.join(ext, "overlay")
        if os.path.join(ov, "inc") in s and not os.path.isdir(os.path.join(ov, "inc")):
            s = s.replace(ov, os.path.join(self.compat, "ext-overlay"))
        return s

    # ------------------------------------------------------------- preparation
    def prepare_compat(self):
        if self.dry:
            return
        os.makedirs(self.compat, exist_ok=True)
        # ubwcp_trace.h walks five directories up from its -I anchor.
        root = os.path.join(self.compat, "ubwcp")
        inc = os.path.join(root, "rel5", "ubwcp", "trace", "root", "inc")
        os.makedirs(inc, exist_ok=True)
        for src_name in ("ubwcp_trace.h",):
            src = os.path.join(self.ext_work or self.ext_root, "modules-src", "ubwcp", src_name)
            if os.path.isfile(src):
                dst_dir = os.path.join(root, "vendor", "qcom", "opensource",
                                       "mm-sys-kernel", "ubwcp")
                os.makedirs(dst_dir, exist_ok=True)
                shutil.copy2(src, os.path.join(dst_dir, src_name))
        # overlay/inc/net forwarding headers
        ov = os.path.join(self.compat, "ext-overlay", "inc", "net")
        os.makedirs(ov, exist_ok=True)
        winc = os.path.join(self.ext_work or self.ext_root, "wlan-platform", "inc")
        for h in ("cnss2.h", "cnss_utils.h", "icnss2.h", "cnss_nl.h", "cnss_prealloc.h"):
            dst = os.path.join(ov, h)
            if not os.path.lexists(dst) and os.path.isfile(os.path.join(winc, h)):
                shutil.copy2(os.path.join(winc, h), dst)
        say("COMPAT=%s" % self.compat)

    def clean(self, d):
        if not os.path.isdir(d):
            return
        subprocess.run(["make", "-C", d, "clean"], env=self.child_env(),
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        subs = [d] + glob.glob(d + "/*/")
        for sub in subs:
            for pat in ("*.o", "*.ko", "*.mod", "*.mod.c", ".*.cmd", "*.usyms",
                        "modules.order", "Module.symvers", "*.mod.o"):
                for f in glob.glob(os.path.join(sub, pat)):
                    try:
                        os.remove(f)
                    except OSError:
                        pass
        for td in glob.glob(d + "/*/.tmp_versions"):
            shutil.rmtree(td, ignore_errors=True)

    def clean_qca(self, d):
        for base in (d, os.path.join(os.path.dirname(d), "qca-wifi-host-cmn")):
            if not os.path.isdir(base):
                continue
            for dirpath, _dirs, files in os.walk(base):
                for f in files:
                    if (f.startswith(".") and f.endswith((".o.cmd", ".o.d", ".ko.cmd",
                                                          ".mod.cmd", ".mod.o.cmd"))
                            or f.endswith((".o", ".ko", ".mod", ".mod.c", ".mod.o"))
                            or f in ("modules.order", "Module.symvers")):
                        try:
                            os.remove(os.path.join(dirpath, f))
                        except OSError:
                            pass

    def provider_paths(self, row):
        out = []
        names = (row.get("provider_symvers") or "").split()
        for dep in (row.get("deps") or "").split():
            cand = dep + ".symvers"
            if cand not in names:
                names.append(cand)
        for name in names:
            p = os.path.join(self.out, "symvers", name)
            if (name[:-len(".symvers")] in self.produced or self.allow_existing) and os.path.isfile(p):
                out.append(p)
            else:
                self.failed_providers.add((row["module"], name))
        return out

    def private_out(self, module):
        return os.path.join(self.out, "private-o", module)

    def prep_private_o(self, module):
        o = self.private_out(module)
        if self.dry:
            say("DRYRUN private-o %s (copy .config/Module.symvers/vmlinux + olddefconfig + modules_prepare)" % o)
            return o
        if os.path.isdir(o):
            shutil.rmtree(o)
        os.makedirs(o)
        for name in (".config", "Module.symvers", "vmlinux"):
            src = os.path.join(self.kernel_out, name)
            if not os.path.isfile(src):
                if name == "vmlinux":
                    continue
                die("private-o prep: missing %s" % src)
            try:
                os.link(src, os.path.join(o, name))
            except OSError:
                shutil.copy2(src, os.path.join(o, name))
        env = self.child_env()
        base = ["make", "-C", self.kernel_src, "O=" + o, "ARCH=arm64",
                "LLVM=1", "LLVM_IAS=1"]
        for target in ("olddefconfig", "modules_prepare"):
            log = os.path.join(self.out, "logs", "%s.prep.log" % module)
            os.makedirs(os.path.dirname(log), exist_ok=True)
            with open(log, "a") as fh:
                p = subprocess.run(base + ["-j%d" % self.jobs, target], env=env,
                                   stdout=fh, stderr=subprocess.STDOUT)
            if p.returncode != 0:
                die("private-o %s: %s failed (log %s)" % (module, target, log))
        return o

    # ------------------------------------------------------------------ command
    def make_cmd(self, row, src, o):
        target = (row.get("target") or row["ko_name"] or row["module"]).strip()
        if target not in ("modules", "modules_install", "clean") and not target.endswith(".ko"):
            target += ".ko"
        cmd = ["make", "-C", self.kernel_src, "O=" + o, "ARCH=arm64",
               "LLVM=1", "LLVM_IAS=1", "-j%d" % self.jobs,
               "M=" + src, target]
        for token in (self.expand(row.get("kbuild_extra_args", ""), row).split(),
                      self.expand(row.get("extra_configs", ""), row).split()):
            cmd.extend(token)
        kc = self.expand(row.get("kcflags", ""), row).strip()
        if kc:
            cmd.append("KCFLAGS=" + kc)
            if not any(t.startswith("module_scmversion=") for t in cmd):
                cmd.append("module_scmversion=")
        prov = self.provider_paths(row)
        if prov:
            cmd.append("KBUILD_EXTRA_SYMBOLS=" + " ".join(prov))
        return cmd, target

    def run_make(self, module, cmd):
        logdir = os.path.join(self.out, "logs")
        os.makedirs(logdir, exist_ok=True)
        log = os.path.join(logdir, module + ".log")
        t0 = time.time()
        with open(log, "w") as fh:
            fh.write("# module=%s kernel=%s out=%s\n$ %s\n"
                     % (module, self.kernel_src, self.kernel_out, " ".join(cmd)))
            fh.flush()
            try:
                p = subprocess.run(cmd, env=self.child_env(), stdout=fh,
                                   stderr=subprocess.STDOUT, timeout=self.args.timeout)
                rc = p.returncode
            except subprocess.TimeoutExpired:
                rc = 124
            fh.write("# elapsed=%.1fs rc=%s\n" % (time.time() - t0, rc))
        return rc, log

    def find_ko(self, src, ko_name):
        direct = os.path.join(src, ko_name)
        if os.path.isfile(direct):
            return direct
        hits = glob.glob(os.path.join(src, "**", ko_name), recursive=True)
        if not hits:
            hits = glob.glob(os.path.join(src, ko_name.replace(".ko", ""), "**", "*.ko"),
                             recursive=True)
        return hits[0] if hits else ""

    def build_row(self, row):
        module = row["module"]
        stage = row["stage"]
        src = self.source_dir(row)
        ko_name = (row.get("ko_name") or module + ".ko").strip()
        mode = (row.get("build_mode") or "inplace").strip()
        rec = dict(stage=stage, module=module, ko_name=ko_name, status="FAIL", rc="",
                   target="", src_subdir=row["src_subdir"], src_dir=src, ko_path="",
                   ko_sha256="", bytes="", vermagic="", provider_symvers_used="",
                   note="", log="")
        if not os.path.isdir(src):
            rec["status"] = "DEFERRED-NO-SOURCE"
            rec["note"] = "missing external source: " + src
            return rec
        if mode == "private-o":
            o = self.prep_private_o(module)
        else:
            o = self.kernel_out
        if mode == "direct":
            self.clean_qca(src)
        else:
            self.clean(src)
        cmd, target = self.make_cmd(row, src, o)
        rec["target"] = target
        rec["provider_symvers_used"] = " ".join(
            os.path.basename(p) for p in self.provider_paths(row))
        if self.dry:
            say("DRYRUN %-22s stage=%-8s M=%s :: %s"
                % (module, stage, src, " ".join(cmd)))
            rec["status"] = "DRYRUN"
            return rec
        rc, log = self.run_make(module, cmd)
        rec["rc"] = str(rc)
        rec["log"] = log
        if mode == "direct":
            attempts = 1
            while rc != 0 and attempts < self.args.direct_retries:
                txt = open(log, errors="replace").read()
                m = re.search(r"(/[^\s:]+\.cmd):\d+: \*\*\*", txt)
                if not m:
                    break
                host = m.group(1)
                d = os.path.dirname(host)
                stem = os.path.basename(host)[:-len(".cmd")]
                for f in (host, os.path.join(d, stem + ".d"),
                          os.path.join(d, stem.lstrip("."))):
                    try:
                        os.remove(f)
                    except OSError:
                        pass
                say("DIRECT_RETRY %s attempts=%d removed=%s" % (module, attempts, host))
                rc, log = self.run_make(module, cmd)
                attempts += 1
        rec["rc"] = str(rc)
        ko = self.find_ko(src, ko_name)
        if rc == 0 and ko:
            self.produced.add(module)
            artdir = os.path.join(self.out, "artifacts")
            os.makedirs(artdir, exist_ok=True)
            dst = os.path.join(artdir, module + ".ko")
            shutil.copy2(ko, dst)
            rec.update(status="PASS", ko_path=dst, ko_sha256=sha256(dst),
                       bytes=str(os.path.getsize(dst)))
            sym = os.path.join(src, "Module.symvers")
            if os.path.isfile(sym):
                os.makedirs(os.path.join(self.out, "symvers"), exist_ok=True)
                shutil.copy2(sym, os.path.join(self.out, "symvers", module + ".symvers"))
            rec["vermagic"] = self.modinfo(dst)
        else:
            txt = open(log, errors="replace").read() if os.path.isfile(log) else ""
            miss = sorted(set(re.findall(r'modpost: "([^"]+)".*undefined', txt)))
            err = re.findall(r"(?:fatal error|error): .*", txt)
            if miss:
                rec["status"] = "FAIL-DEP-GAP"
                rec["note"] = ",".join(miss[:30])
            else:
                rec["note"] = (err[-1] if err else "rc=%s no %s" % (rc, ko_name))[:300]
        return rec

    @staticmethod
    def modinfo(path):
        exe = shutil.which("modinfo")
        if not exe:
            return ""
        try:
            p = subprocess.run([exe, "-F", "vermagic", path], capture_output=True,
                               text=True)
            return p.stdout.strip()
        except OSError:
            return ""

    # -------------------------------------------------------------------- stage
    def order_stage(self, stage):
        rows = [r for r in self.rows if r["stage"] == stage]
        if stage in ("special3", "addons3"):
            return rows
        idx = {r["module"]: i for i, r in enumerate(rows)}
        deps = {r["module"]: [d for d in (r.get("deps") or "").split() if d in idx]
                for r in rows}
        order, seen = [], set()

        def visit(n, stack):
            if n in seen or n in stack:
                return
            for d in deps[n]:
                visit(d, stack | {n})
            if n not in seen:
                seen.add(n)
                order.append(n)

        for r in rows:
            visit(r["module"], set())
        return [next(r for r in rows if r["module"] == n) for n in order]

    def run(self):
        self.load_manifest()
        self.resolve_tmpdir()
        self.prepare_ext_work()
        self.prepare_compat()
        if not self.dry:
            os.makedirs(self.out, exist_ok=True)
            for sub in ("logs", "artifacts", "symvers"):
                os.makedirs(os.path.join(self.out, sub), exist_ok=True)
            if os.path.isdir(self.out) and not self.allow_existing:
                stale = [s for s in ("artifacts", "symvers")
                         if os.path.isdir(os.path.join(self.out, s))
                         and os.listdir(os.path.join(self.out, s))]
                if stale:
                    die("--out has stale %s; use a new directory or --allow-existing"
                        % ",".join(stale))

        selected = [s.strip() for s in (self.args.stages or ",".join(STAGES)).split(",")
                    if s.strip()]
        bad = [s for s in selected if s not in STAGES]
        if bad:
            die("unknown stage(s): %s" % ",".join(bad))
        only = {m for m in (self.args.only or "").split(",") if m}
        unknown = only - set(self.by_name)
        if unknown:
            die("--only names unknown modules: %s" % ",".join(sorted(unknown)))

        try:
            return self._run_stages(selected, only)
        finally:
            if self.tmpdir_auto and self.tmpdir and os.path.isdir(self.tmpdir):
                shutil.rmtree(self.tmpdir, ignore_errors=True)

    def _run_stages(self, selected, only):
        for stage in STAGES:
            if stage not in selected:
                continue
            rows = self.order_stage(stage)
            say("=== STAGE %s modules=%d ===" % (stage, len(rows)))
            for row in rows:
                if only and row["module"] not in only:
                    continue
                if stage == "retry" and not self.dry:
                    prev = next((r for r in self.results
                                 if r["module"] == row["module"]), None)
                    if prev and prev["status"] == "PASS" and not self.args.force_retry:
                        say("SKIP_RETRY %s (pass1 already PASS)" % row["module"])
                        continue
                rec = self.build_row(row)
                self.results.append(rec)
                say("%-24s %-16s %s"
                    % (rec["module"], rec["status"],
                       (rec["note"] or rec["ko_sha256"][:16] or "")[:100]))

        self.write_results()
        return self.summary()

    def write_results(self):
        path = os.path.join(self.out, "BUILD-RESULTS-149.tsv")
        cols = ["stage", "module", "ko_name", "status", "rc", "target", "src_subdir",
                "src_dir", "ko_path", "ko_sha256", "bytes", "vermagic",
                "provider_symvers_used", "note", "log"]
        os.makedirs(self.out, exist_ok=True)
        with open(path, "w", encoding="utf-8", newline="") as f:
            w = csv.DictWriter(f, cols, delimiter="\t", lineterminator="\n")
            w.writeheader()
            w.writerows([{k: r.get(k, "") for k in cols} for r in self.results])
        say("BUILD-RESULTS-149=%s rows=%d" % (path, len(self.results)))

    def summary(self):
        seen = {r["module"]: r for r in self.results}
        counts = {}
        for r in self.results:
            counts[r["status"]] = counts.get(r["status"], 0) + 1
        say("SUMMARY " + " ".join("%s=%d" % (k, counts[k]) for k in sorted(counts)))
        if self.dry:
            deferred = [r["module"] for r in self.results
                        if r["status"] == "DEFERRED-NO-SOURCE"]
            if deferred:
                say("DEFERRED_NO_SOURCE=%d %s" % (len(deferred), ",".join(deferred)))
                if self.args.require_sources:
                    die("--require-sources: %d rows have no source in external/"
                        % len(deferred))
            return 0
        failed = [r["module"] for r in self.results
                  if r["status"] not in ("PASS",)]
        if self.failed_providers:
            for m, n in sorted(self.failed_providers):
                if m in seen:
                    say("PROVIDER_MISSING %s %s" % (m, n))
        if failed:
            say("FAILED=%d %s" % (len(failed), ",".join(sorted(failed))))
            return 1
        say("ALL_PASS=%d" % len(self.results))
        return 0


def main(argv=None):
    ap = argparse.ArgumentParser(
        description="build the 149 external MZ21 modules (pass1->retry->special3->addons3)")
    ap.add_argument("--kernel-src", required=True)
    ap.add_argument("--kernel-out", required=True)
    ap.add_argument("--ext-root", required=True)
    ap.add_argument("--manifest", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--ext-work", default="")
    ap.add_argument("--toolchain-bin", default="")
    ap.add_argument("--jobs", type=int, default=12)
    ap.add_argument("--tmpdir", default="")
    ap.add_argument("--stages", default="")
    ap.add_argument("--only", default="")
    ap.add_argument("--alias", action="append", default=[])
    ap.add_argument("--dry-run", action="store_true")
    ap.add_argument("--require-sources", action="store_true")
    ap.add_argument("--allow-existing", action="store_true")
    ap.add_argument("--refresh-ext-work", action="store_true")
    ap.add_argument("--force-retry", action="store_true")
    ap.add_argument("--direct-retries", type=int, default=400)
    ap.add_argument("--timeout", type=int, default=7200)
    args = ap.parse_args(argv)

    if args.jobs < 1:
        die("--jobs must be >= 1")
    for p in (args.kernel_src, args.kernel_out, args.ext_root):
        if not os.path.isdir(p):
            if args.dry_run and p == args.kernel_out:
                continue
            die("directory not found: %s" % p)
    if not os.path.isfile(os.path.join(args.kernel_src, "Makefile")):
        die("not a kernel source tree (Makefile missing): %s" % args.kernel_src)
    if not os.path.isdir(os.path.join(args.kernel_out, "include")):
        warn("kernel output has no include/: %s (dry-run is fine)" % args.kernel_out)
    if args.toolchain_bin:
        for t in ("clang", "ld.lld"):
            p = which(t, args.toolchain_bin)
            if not p:
                warn("toolchain binary not found: %s" % t)
    b = Builder(args)
    return b.run()


if __name__ == "__main__":
    sys.exit(main())
