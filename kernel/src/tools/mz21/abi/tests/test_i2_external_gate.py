#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""P10-I2 offline negative tests for the merged (in-tree + external) ABI gate.

Asserts, on the real same-batch set:
  1. the external providers reduce the KMI gap (545 -> 58), i.e. they are
     actually consumed by the formal gate;
  2. a wrong-batch receipt is rejected by build-receipt/assemble-set;
  3. a single wrong __versions CRC in the external set turns loadcheck red;
  4. a duplicate provider turns the duplicate-provider gate red.

No device, no network.  Usage:
  test_i2_external_gate.py --intree DIR --external DIR --symvers FILE \
      --receipt FILE --recompute FILE --receipt-tool FILE --assemble FILE
"""
from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile

from elftools.elf.elffile import ELFFile

ENV = dict(os.environ)
ENV["PATH"] = "/work/toolchain/bin:" + ENV.get("PATH", "/usr/bin:/bin")


def run(cmd, **kw):
    p = subprocess.run(cmd, capture_output=True, text=True, env=ENV, **kw)
    return p.returncode, p.stdout + p.stderr


def recompute_numbers(recompute, out, modules, symvers, intree, external=None):
    cmd = [sys.executable, "-I", recompute, "modules", "--outdir", out,
           "--modules", modules, "--symvers", symvers, "--intree-build", intree]
    if external:
        cmd += ["--external-modules", external]
    rc, log = run(cmd)
    if rc != 0:
        raise SystemExit("recompute modules failed:\n" + log[-2000:])
    return json.load(open(os.path.join(out, "modules.json"), encoding="utf-8"))


def recompute_kmi(recompute, out, modules, intree, external=None):
    cmd = [sys.executable, "-I", recompute, "kmi", "--outdir", out,
           "--vmlinux", os.path.join(intree, "vmlinux"),
           "--system-map", os.path.join(intree, "System.map"),
           "--symvers", os.path.join(intree, "Module.symvers"),
           "--modules", modules,
           "--stock-exports", "/work/rom_exports.tsv",
           "--kmi-list", "/work/kmi_symbol_list_full.raw"]
    if external:
        cmd += ["--external-modules", external]
    rc, log = run(cmd)
    if rc != 0:
        raise SystemExit("recompute kmi failed:\n" + log[-2000:])
    return json.load(open(os.path.join(out, "kmi.json"), encoding="utf-8"))


def patch_versions_crc(path, symbol):
    """Flip one __versions entry CRC in a copy of a .ko. Returns old/new crc."""
    with open(path, "r+b") as f:
        elf = ELFFile(f)
        sec = elf.get_section_by_name("__versions")
        if sec is None:
            raise SystemExit("no __versions in %s" % path)
        off = sec["sh_offset"]
        size = sec["sh_size"]
        f.seek(off)
        blob = bytearray(f.read(size))
        needle = symbol.encode() + b"\x00"
        idx = blob.find(needle)
        if idx < 8:
            raise SystemExit("symbol %s not in __versions" % symbol)
        # entry: [crc:8][name:56]; name starts at idx
        e = idx - 8
        old = int.from_bytes(blob[e:e + 4], "little")
        new = old ^ 0xFFFFFFFF
        blob[e:e + 4] = new.to_bytes(4, "little")
        f.seek(off)
        f.write(blob)
    return old, new


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--intree", required=True)
    ap.add_argument("--external", required=True)
    ap.add_argument("--symvers", required=True)
    ap.add_argument("--receipt", required=True)
    ap.add_argument("--recompute", required=True)
    ap.add_argument("--receipt-tool", required=True)
    ap.add_argument("--assemble", required=True)
    ap.add_argument("--tmp", default=None)
    a = ap.parse_args()
    tmp = a.tmp or tempfile.mkdtemp(prefix="i2-gate-")
    os.makedirs(tmp, exist_ok=True)
    ok = []

    def check(name, cond, detail=""):
        ok.append((name, bool(cond), detail))
        print("%-56s %s %s" % (name, "PASS" if cond else "FAIL", detail))

    # 1. provider effect on the formal KMI gap
    ki = recompute_kmi(a.recompute, os.path.join(tmp, "kmi-in"), a.intree, a.intree)
    kc = recompute_kmi(a.recompute, os.path.join(tmp, "kmi-comb"), a.intree,
                       a.intree, a.external)
    check("KMI 树内子项 == 545", ki["kmi_missing_true"] == 545,
          str(ki["kmi_missing_true"]))
    check("KMI 合并后缺口 == 58", kc["kmi_missing_true"] == 58,
          str(kc["kmi_missing_true"]))
    check("外部 provider 实际降低缺口",
          kc["kmi_missing_true"] < ki["kmi_missing_true"],
          "%d -> %d" % (ki["kmi_missing_true"], kc["kmi_missing_true"]))

    # 2. wrong batch: tamper the external symvers sha in a receipt copy
    rec = json.load(open(a.receipt, encoding="utf-8"))
    rec["external"]["modules"][0]["symvers"]["sha256"] = "0" * 64
    bad = os.path.join(tmp, "receipt-badbatch.json")
    json.dump(rec, open(bad, "w", encoding="utf-8"))
    rc, log = run([sys.executable, "-I", a.receipt_tool, "verify", "--receipt", bad])
    check("错误批次收据被拒（exit 2）", rc == 2, "rc=%d" % rc)
    rc2, _ = run([sys.executable, "-I", a.assemble, "--receipt", bad,
                  "--out", os.path.join(tmp, "set-bad")])
    check("assemble-set 拒绝错误批次（exit 2）", rc2 == 2, "rc=%d" % rc2)

    # 3. wrong CRC: patch one external consumer's __versions entry
    crcdir = os.path.join(tmp, "ext-crc")
    shutil.copytree(a.external, crcdir)
    victim = None
    for fn in sorted(os.listdir(crcdir)):
        p = os.path.join(crcdir, fn)
        try:
            with open(p, "rb") as f:
                e = ELFFile(f)
                if e.get_section_by_name("__versions") is not None and \
                        e.get_section_by_name("__versions")["sh_size"] > 64:
                    victim = p
                    break
        except Exception:
            continue
    if not victim:
        raise SystemExit("no external ko with __versions")
    sym = None
    with open(victim, "rb") as f:
        e = ELFFile(f)
        blob = e.get_section_by_name("__versions").data()
    sym = blob[8:64].split(b"\x00")[0].decode()
    patch_versions_crc(victim, sym)
    mc = recompute_numbers(a.recompute, os.path.join(tmp, "mod-crc"),
                           a.intree, a.symvers, a.intree, crcdir)
    check("错误 CRC -> loadcheck 红", mc["loadcheck_combined"]["crc_mismatch"] > 0,
          "crc_mismatch=%d (%s)" % (mc["loadcheck_combined"]["crc_mismatch"], sym))

    # 4. duplicate provider: copy a provider under a second name
    dupdir = os.path.join(tmp, "ext-dup")
    shutil.copytree(a.external, dupdir)
    src = None
    for fn in sorted(os.listdir(dupdir)):
        try:
            with open(os.path.join(dupdir, fn), "rb") as f:
                e = ELFFile(f)
                ks = e.get_section_by_name("__ksymtab")
                if ks is not None and ks["sh_size"] > 0:
                    src = fn
                    break
        except Exception:
            continue
    if not src:
        raise SystemExit("no external provider with __ksymtab")
    shutil.copy(os.path.join(dupdir, src), os.path.join(dupdir, "zz_dup_provider.ko"))
    md = recompute_numbers(a.recompute, os.path.join(tmp, "mod-dup"),
                           a.intree, a.symvers, a.intree, dupdir)
    check("重复 provider -> 门禁红", len(md["duplicate_providers"]) > 0,
          "dupsym=%d" % len(md["duplicate_providers"]))

    bad_n = sum(1 for _n, c, _d in ok if not c)
    print("-" * 70)
    print("total: %d checks, %d FAIL  tmp=%s" % (len(ok), bad_n, tmp))
    return 1 if bad_n else 0


if __name__ == "__main__":
    sys.exit(main())
