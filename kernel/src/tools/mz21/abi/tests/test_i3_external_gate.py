#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""P10-I3 offline tests: receipt-bound external set + strict negatives.

1. KMI: in-tree 545 -> merged 58, and kmi-missing-modprovided.csv contains the
   external-only providers with no internal exception.
2. Wrong batch: a receipt whose external symvers sha is altered is rejected by
   build-receipt verify and by run_all/recompute (exit 2).
3. Wrong CRC: a tampered ko is bound by a *matching* receipt (sha updated), so
   the loadcheck must catch it and turn red.
4. Duplicate provider: a second identity exporting the same symbols, bound by a
   matching receipt, must turn the duplicate-provider gate red.
5. Relocation: an extra .ko under --external-modules is rejected.
"""
from __future__ import annotations

import argparse
import copy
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


def sha256(p):
    import hashlib
    h = hashlib.sha256()
    with open(p, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


def vermagic(p):
    import re
    blob = open(p, "rb").read()
    m = re.search(rb"vermagic=([^\x00]+)", blob)
    return m.group(1).decode() if m else ""


def base_cmd(recompute, out, intree, receipt, external=None, symvers=None):
    cmd = [sys.executable, "-I", recompute, "kmi", "--outdir", out,
           "--vmlinux", os.path.join(intree, "vmlinux"),
           "--system-map", os.path.join(intree, "System.map"),
           "--symvers", symvers or os.path.join(intree, "Module.symvers"),
           "--modules", intree,
           "--external-receipt", receipt,
           "--stock-exports", "/work/rom_exports.tsv",
           "--kmi-list", "/work/kmi_symbol_list_full.raw"]
    if external:
        cmd += ["--external-modules", external]
    return cmd


def modules_cmd(recompute, out, intree, receipt, external=None, symvers=None):
    cmd = [sys.executable, "-I", recompute, "modules", "--outdir", out,
           "--modules", intree,
           "--symvers", symvers or os.path.join(intree, "Module.symvers"),
           "--intree-build", intree,
           "--external-receipt", receipt]
    if external:
        cmd += ["--external-modules", external]
    return cmd


def bind(receipt, path, module, ko):
    """Deep-copy receipt and append one well-formed external entry."""
    r = copy.deepcopy(receipt)
    r["external"]["modules"].append(dict(
        module=module, repo="test/copy", commit="0" * 40, batch="test",
        license="GPL-2.0-only", build_dir="/tmp",
        ko=dict(path=ko, sha256=sha256(ko), size=os.path.getsize(ko),
                vermagic=vermagic(ko)),
        symvers=dict(path=receipt["artifacts"]["symvers"]["path"],
                     sha256=receipt["artifacts"]["symvers"]["sha256"],
                     size=receipt["artifacts"]["symvers"].get("size", 0))))
    return r


def patch_versions_crc(path, symbol):
    with open(path, "r+b") as f:
        elf = ELFFile(f)
        sec = elf.get_section_by_name("__versions")
        if sec is None:
            raise SystemExit("no __versions")
        off, size = sec["sh_offset"], sec["sh_size"]
        f.seek(off)
        blob = bytearray(f.read(size))
        idx = blob.find(symbol.encode() + b"\x00")
        if idx < 8:
            raise SystemExit("symbol not found: " + symbol)
        e = idx - 8
        old = int.from_bytes(blob[e:e + 4], "little")
        blob[e:e + 4] = (old ^ 0xFFFFFFFF).to_bytes(4, "little")
        f.seek(off)
        f.write(blob)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--intree", required=True)
    ap.add_argument("--external", required=True)
    ap.add_argument("--receipt", required=True)
    ap.add_argument("--recompute", required=True)
    ap.add_argument("--receipt-tool", required=True)
    ap.add_argument("--tmp", default=None)
    ap.add_argument("--expect-merged", type=int, default=5)
    ap.add_argument("--expect-csv", type=int, default=540)
    a = ap.parse_args()
    tmp = a.tmp or tempfile.mkdtemp(prefix="i3-gate-")
    os.makedirs(tmp, exist_ok=True)
    found = []

    def check(name, cond, detail=""):
        found.append((name, bool(cond), detail))
        print("%-58s %s %s" % (name, "PASS" if cond else "FAIL", detail))

    rec = json.load(open(a.receipt, encoding="utf-8"))

    # 1. merged gap + csv detail, no internal exception
    out = os.path.join(tmp, "kmi")
    rc, log = run(base_cmd(a.recompute, out, a.intree, a.receipt, a.external))
    check("kmi 运行无内部异常", rc == 0 and "[kmi] ERROR" not in log,
          "rc=%s" % rc)
    d = json.load(open(os.path.join(out, "kmi.json"), encoding="utf-8"))
    check("KMI 树内子项 == 545", d["kmi_missing_true_intree"] == 545,
          str(d["kmi_missing_true_intree"]))
    check("KMI 合并缺口 == %d" % a.expect_merged,
          d["kmi_missing_true"] == a.expect_merged,
          str(d["kmi_missing_true"]))
    csvp = os.path.join(out, "kmi-missing-modprovided.csv")
    rows = [l.rstrip("\n").split("\t") for l in open(csvp, encoding="utf-8") if l.strip()]
    check("modprovided.csv 写出明细（%d 行）" % a.expect_csv,
          len(rows) == a.expect_csv, str(len(rows)))
    check("明细包含外部独有 provider __devm_regmap_init_swr",
          any(r[0] == "__devm_regmap_init_swr" and r[1] == "swr_dlkm" for r in rows))

    # 2. wrong batch
    bad = copy.deepcopy(rec)
    bad["external"]["modules"][0]["symvers"]["sha256"] = "0" * 64
    badp = os.path.join(tmp, "receipt-badbatch.json")
    json.dump(bad, open(badp, "w", encoding="utf-8"))
    rc, _ = run([sys.executable, "-I", a.receipt_tool, "verify", "--receipt", badp])
    check("错误批次收据被拒（exit 2）", rc == 2, "rc=%d" % rc)
    rc, log = run(base_cmd(a.recompute, os.path.join(tmp, "kmi-bad"), a.intree, badp))
    check("门禁复算拒绝错误批次（非零）", rc != 0, "rc=%d" % rc)

    # 3. wrong CRC, bound by a matching receipt
    crcdir = os.path.join(tmp, "ext-crc")
    shutil.copytree(a.external, crcdir)
    victim = path = None
    for fn in sorted(os.listdir(crcdir)):
        p = os.path.join(crcdir, fn)
        try:
            with open(p, "rb") as f:
                e = ELFFile(f)
                sec = e.get_section_by_name("__versions")
                if sec is not None and sec["sh_size"] >= 64:
                    blob = sec.data()
                    sym = blob[8:64].split(b"\x00")[0].decode()
                    if sym:
                        victim, path = sym, p
                        break
        except Exception:
            continue
    if not victim:
        raise SystemExit("no external ko with __versions")
    patch_versions_crc(path, victim)
    mod = os.path.basename(path)[:-3]
    r = copy.deepcopy(rec)
    for e in r["external"]["modules"]:
        if e["module"] == mod:
            e["ko"]["sha256"] = sha256(path)
            e["ko"]["size"] = os.path.getsize(path)
    recp = os.path.join(tmp, "receipt-crc.json")
    json.dump(r, open(recp, "w", encoding="utf-8"))
    out = os.path.join(tmp, "mod-crc")
    rc, log = run(modules_cmd(a.recompute, out, a.intree, recp, crcdir))
    md = json.load(open(os.path.join(out, "modules.json"), encoding="utf-8"))
    check("错误 CRC -> loadcheck 红", md["loadcheck_combined"]["crc_mismatch"] > 0,
          "crc_mismatch=%d (%s)" % (md["loadcheck_combined"]["crc_mismatch"], victim))

    # 4. duplicate provider under a second identity, bound by receipt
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
    shutil.copy(os.path.join(dupdir, src), os.path.join(dupdir, "zz_dup_provider.ko"))
    r = bind(rec, dupdir, "zz_dup_provider", os.path.join(dupdir, "zz_dup_provider.ko"))
    recp = os.path.join(tmp, "receipt-dup.json")
    json.dump(r, open(recp, "w", encoding="utf-8"))
    out = os.path.join(tmp, "mod-dup")
    rc, log = run(modules_cmd(a.recompute, out, a.intree, recp, dupdir))
    md = json.load(open(os.path.join(out, "modules.json"), encoding="utf-8"))
    check("重复 provider -> 门禁红", len(md["duplicate_providers"]) > 0,
          "dupsym=%d" % len(md["duplicate_providers"]))

    # 5. relocation root with an extra ko is rejected
    extradir = os.path.join(tmp, "ext-extra")
    shutil.copytree(a.external, extradir)
    shutil.copy(os.path.join(extradir, src), os.path.join(extradir, "zz_extra.ko"))
    rc, log = run(base_cmd(a.recompute, os.path.join(tmp, "kmi-extra"),
                           a.intree, a.receipt, extradir))
    check("重定位根多出 ko 被拒", rc != 0 and "收据之外" in log, "rc=%d" % rc)

    badn = sum(1 for _n, c, _d in found if not c)
    print("-" * 72)
    print("total: %d checks, %d FAIL  tmp=%s" % (len(found), badn, tmp))
    return 1 if badn else 0


if __name__ == "__main__":
    sys.exit(main())
