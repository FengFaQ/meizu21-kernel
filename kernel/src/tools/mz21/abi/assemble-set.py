#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""P10-I2: materialize one same-batch module set from a v2 build receipt.

The set contains exactly:
  * every in-tree .ko bound by the receipt (modules.order + receipt hashes),
  * every external .ko bound by the receipt (sha256 re-verified).

It never accepts a loose directory: the receipt is the only entry point.  The
external sub-directory is what `run_all.sh --external-modules` consumes, so the
KMI gate can report the in-tree sub-item and the merged gap separately.

Checks (all fatal):
  * schema v2, batch symvers sha == receipt artifacts.symvers.sha256;
  * every external ko sha256/size and vermagic first token == kernel release;
  * no duplicate module names between the two sets;
  * the in-tree set equals receipt modules.actual_names.

Outputs SET-MANIFEST.tsv and SET-SUMMARY.json in --out.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import sys

ARTIFACT_SYMVERS = "artifacts.symvers"


def die(msg):
    print("assemble-set: ERROR: %s" % msg, file=sys.stderr)
    sys.exit(2)


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


def vermagic_of(path):
    import re
    with open(path, "rb") as f:
        blob = f.read()
    m = re.search(rb"vermagic=([^\x00]+)", blob)
    return m.group(1).decode("ascii", "replace") if m else ""


def link(src, dst):
    if os.path.lexists(dst):
        os.remove(dst)
    os.symlink(os.path.abspath(src), dst)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--receipt", required=True)
    ap.add_argument("--out", required=True)
    args = ap.parse_args()

    rec = json.load(open(args.receipt, encoding="utf-8"))
    if rec.get("schema") != "mz21-build-receipt/2":
        die("只接受 mz21-build-receipt/2，收到 %r" % rec.get("schema"))
    arts = rec.get("artifacts", {})
    batch_sha = arts.get("symvers", {}).get("sha256", "")
    if not batch_sha:
        die("收据缺少 artifacts.symvers.sha256")
    sv_path = arts["symvers"]["path"]
    if not os.path.isfile(sv_path) or sha256_file(sv_path) != batch_sha:
        die("批次 Module.symvers 缺失或哈希不符: %s" % sv_path)

    release = (rec.get("kernel", {}).get("release")
               or rec.get("external", {}).get("kernel_release", ""))
    mdir = rec.get("modules", {}).get("dir", "")
    names = rec.get("modules", {}).get("actual_names", [])
    if not mdir or not os.path.isdir(mdir):
        die("收据 modules.dir 不存在: %r" % mdir)

    ext = rec.get("external", {}).get("modules", [])
    if rec.get("external", {}).get("batch_symvers_sha256", batch_sha) != batch_sha:
        die("收据内外部批次的 symvers sha 与 artifacts 不一致")

    out = os.path.abspath(args.out)
    intree_dir = os.path.join(out, "intree")
    ext_dir = os.path.join(out, "external")
    for d in (intree_dir, ext_dir):
        os.makedirs(d, exist_ok=True)

    rows = []
    seen = {}
    # in-tree: modules.order is authoritative; resolve each ko under module dir.
    found = {}
    for root, _dirs, files in os.walk(mdir):
        for fn in files:
            if fn.endswith(".ko"):
                found.setdefault(fn[:-3], os.path.join(root, fn))
    missing = [n for n in names if n not in found]
    if missing:
        die("树内 .ko 缺失 %d: %s" % (len(missing), missing[:10]))
    for n in names:
        src = found[n]
        link(src, os.path.join(intree_dir, n + ".ko"))
        seen[n] = "intree"
        rows.append((n, "intree", sha256_file(src), "", "", "", ""))

    for e in ext:
        n = e.get("module")
        ko = e.get("ko", {})
        p = ko.get("path", "")
        if not n:
            die("外部条目缺 module")
        if n in seen:
            die("模块名重复: %s (%s / external)" % (n, seen[n]))
        if not os.path.isfile(p):
            die("外部 .ko 缺失: %s (%s)" % (n, p))
        sha = sha256_file(p)
        if sha != ko.get("sha256"):
            die("外部 .ko sha256 不符: %s" % n)
        if ko.get("size") and os.path.getsize(p) != ko["size"]:
            die("外部 .ko size 不符: %s" % n)
        vm = vermagic_of(p)
        if not vm or vm.split()[0] != release:
            die("外部 .ko vermagic 与批次 release 不符: %s (%r != %r)"
                % (n, vm, release))
        if e.get("symvers", {}).get("sha256") != batch_sha:
            die("外部条目 symvers 非本批次: %s" % n)
        link(p, os.path.join(ext_dir, n + ".ko"))
        seen[n] = "external"
        rows.append((n, "external", sha, batch_sha,
                     e.get("batch", ""), e.get("repo", ""), e.get("license", "")))

    sweep = sorted(set(found) - set(names))
    if sweep:
        die("模块目录含 modules.order 之外的 .ko: %s" % sweep[:10])

    with open(os.path.join(out, "SET-MANIFEST.tsv"), "w", encoding="utf-8") as f:
        f.write("module\tset\tko_sha256\tsymvers_sha256\tbatch\trepo\tlicense\n")
        for r in rows:
            f.write("\t".join(r) + "\n")
    summary = dict(receipt=os.path.abspath(args.receipt),
                   kernel_release=release,
                   batch_symvers_sha256=batch_sha,
                   intree=len(names), external=len(ext), total=len(rows),
                   intree_dir=intree_dir, external_dir=ext_dir)
    with open(os.path.join(out, "SET-SUMMARY.json"), "w", encoding="utf-8") as f:
        json.dump(summary, f, indent=1, ensure_ascii=False)
        f.write("\n")
    print("SET OK: intree=%d external=%d total=%d release=%s"
          % (len(names), len(ext), len(rows), release))
    return 0


if __name__ == "__main__":
    sys.exit(main())
