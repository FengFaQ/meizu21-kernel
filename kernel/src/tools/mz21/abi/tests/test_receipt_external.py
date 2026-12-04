#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""test_receipt_external.py — 收据 v2 外部模块绑定的正/负例测试（全合成、离线）。

只使用标准库，不接触任何真实构建、历史 .ko 或设备。默认把证据写到
/work/p10/out/receipt-ext-tests/run-<UTC>/（可用 TEST_ROOT 覆盖）。

用例（断言退出码）：
  P1 正控制：合成树内构建 + 同批 symvers 的合成外部 ko       create=0 verify=0
  P2 树内-only 收据（无 --external-manifest）                create=0 verify=0
  P3 paths 输出 EXTERNAL_COUNT / KERNEL_RELEASE             字段正确
  N1 外部 ko 改 1 字节                                        verify!=0
  N2 外部 symvers 换成另一批次（收据已生成后替换文件）         verify!=0
  N3 清单指向另一批次 symvers                                  create!=0
  N4 外部 module 与树内 modules.order 重名                     create!=0
  N5 清单指向不存在的 ko                                       create!=0
  N6 清单条目缺少 symvers_path                                 create!=0
  N7 树内 kernel_release 不可得 + 有外部条目                   create!=0 且收据记录 UNKNOWN
  C1 v1 收据向后兼容                                           verify=0

用法：python3 -I tools/mz21/abi/tests/test_receipt_external.py
退出码：0 全部符合预期；1 有用例不符合预期；2 环境/输入错误。
"""
from __future__ import annotations

import hashlib
import json
import os
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
TOOL = os.path.abspath(os.path.join(HERE, "..", "..", "build-receipt.py"))
TEST_ROOT = os.environ.get("TEST_ROOT", "/work/p10/out/receipt-ext-tests")
RELEASE = "6.1.25-synthetic-g0123456789ab"
COMMIT = "0123456789abcdef0123456789abcdef01234567"

results = []


def utcstamp():
    return time.strftime("%Y%m%dT%H%M%SZ", time.gmtime())


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


def write(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    mode = "wb" if isinstance(data, bytes) else "w"
    with open(path, mode) as f:
        f.write(data)


def make_ko(path, vermagic, tag=b"ko"):
    """合成 .ko：非合法 ELF（modinfo 失败）但含 .modinfo 的 vermagic= 字符串。"""
    write(path, b"\x7fELF\x02\x01\x01\x00FAKE-" + tag +
          b"\x00vermagic=" + vermagic.encode() + b"\x00MZ21-SYNTHETIC\x00")


def make_tree(root, release=RELEASE):
    """合成一次树内统一构建（6 产物 + 1 个树内模块）。"""
    write(os.path.join(root, "vmlinux"),
          b"\x7fELF fake vmlinux\nLinux version %s (p10@host) #1 SMP\n" %
          release.encode())
    write(os.path.join(root, "arch/arm64/boot/Image"), b"fake-image\n")
    write(os.path.join(root, "System.map"), b"ffffffff81000000 T _text\n")
    write(os.path.join(root, "Module.symvers"),
          b"0x11223344\tsym_one\tvmlinux\tEXPORT_SYMBOL\tvmlinux\n"
          b"0x55667788\tsym_two\tdrivers/misc/tree_mod\tEXPORT_SYMBOL\t\n")
    write(os.path.join(root, ".config"), b"CONFIG_SYNTHETIC=y\n")
    write(os.path.join(root, "modules.order"), b"drivers/misc/tree_mod.ko\n")
    write(os.path.join(root, "include/config/kernel.release"), release + "\n")
    make_ko(os.path.join(root, "drivers/misc/tree_mod.ko"), release, b"tree")
    write(os.path.join(root, "toolchain.lock.synthetic"),
          b"synthetic toolchain lock for receipt tests\n")
    return root


def make_external(root, symvers_src, modules, release=RELEASE):
    """合成外部模块目录：每个 module 一个 ko + 同批 symvers 副本。"""
    out = []
    for name in modules:
        ko = os.path.join(root, name + ".ko")
        sv = os.path.join(root, name + ".symvers")
        make_ko(ko, release, name.encode())
        write(sv, open(symvers_src, "rb").read())
        out.append((name, ko, sv))
    return out


def write_manifest(path, rows, header=True, delim="\t"):
    cols = ["module", "repo", "commit", "ko_path", "symvers_path",
            "build_dir", "batch", "license"]
    lines = []
    if header:
        lines.append(delim.join(cols))
    for r in rows:
        lines.append(delim.join(r.get(c, "") for c in cols))
    write(path, "\n".join(lines) + "\n")
    return path


def run(args):
    cp = subprocess.run([sys.executable, "-I", TOOL] + args,
                        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    return cp.returncode, cp.stdout, cp.stderr


def record(name, expect, rc, detail="", ok=None):
    if ok is None:
        ok = (rc == 0) if expect == "zero" else (rc != 0)
    results.append((name, expect, rc, ok))
    print("CASE %-30s expect=%-7s rc=%-3d %s" %
          (name, expect, rc, "PASS" if ok else "FAIL"))
    if detail:
        for ln in detail.strip().splitlines()[:6]:
            print("  | " + ln[:220])
    return ok


def create_args(tree, out, manifest=None, lock=None):
    a = ["create", "--build-dir", tree, "--modules-dir", tree, "--out", out,
         "--git-commit", COMMIT,
         "--toolchain-lock", lock or os.path.join(tree, "toolchain.lock.synthetic")]
    if manifest:
        a += ["--external-manifest", manifest]
    return a


def main():
    if not os.path.isfile(TOOL):
        print("找不到 %s" % TOOL, file=sys.stderr)
        return 2
    run_dir = os.path.join(TEST_ROOT, "run-" + utcstamp())
    os.makedirs(run_dir, exist_ok=True)
    print("== 收据 v2 外部模块绑定测试 ==")
    print("tool     = %s" % TOOL)
    print("evidence = %s" % run_dir)
    print("release  = %s" % RELEASE)
    print()

    # ---- 合成样本 -----------------------------------------------------
    tree = make_tree(os.path.join(run_dir, "tree"))
    tree_symvers = os.path.join(tree, "Module.symvers")
    ext_dir = os.path.join(run_dir, "external")
    ext = make_external(ext_dir, tree_symvers, ["ext_alpha", "ext_beta"])
    other_symvers = os.path.join(ext_dir, "other-batch.symvers")
    write(other_symvers, b"0xdeadbeef\tother_sym\tother_mod\tEXPORT_SYMBOL\t\n")

    def rows_for(entries, batch="b1", symvers_of=None):
        rows = []
        for name, ko, sv in entries:
            rows.append({
                "module": name,
                "repo": "https://example.invalid/%s.git" % name,
                "commit": COMMIT,
                "ko_path": os.path.relpath(ko, run_dir),
                "symvers_path": os.path.relpath(symvers_of.get(name, sv)
                                                if symvers_of else sv, run_dir),
                "build_dir": os.path.relpath(ext_dir, run_dir),
                "batch": batch,
                "license": "GPL-2.0-only",
            })
        return rows

    good_manifest = write_manifest(
        os.path.join(run_dir, "external-good.tsv"), rows_for(ext))
    print("-- 样本 --")
    print("tree    : %s" % tree)
    print("manifest: %s" % good_manifest)
    print()

    # ---- P1 正控制 ----------------------------------------------------
    r1 = os.path.join(run_dir, "receipt-v2.json")
    rc, out, err = run(create_args(tree, r1, good_manifest))
    record("P1_create_ok", "zero", rc, out + err)

    rc, out, err = run(["verify", "--receipt", r1])
    record("P1_verify_ok", "zero", rc, out + err)

    rc, out, err = run(["paths", "--receipt", r1])
    fields = {}
    for ln in out.splitlines():
        if "=" in ln:
            k, v = ln.split("=", 1)
            fields[k] = v.strip("'")
    ok = rc == 0 and fields.get("EXTERNAL_COUNT") == "2" and \
        fields.get("KERNEL_RELEASE") == RELEASE and \
        len(fields.get("EXTERNAL_KO_PATHS", "").split()) == 2
    record("P3_paths_fields", "zero", rc,
           "EXTERNAL_COUNT=%s KERNEL_RELEASE=%s EXTERNAL_KO_PATHS=%s"
           % (fields.get("EXTERNAL_COUNT"), fields.get("KERNEL_RELEASE"),
              fields.get("EXTERNAL_KO_PATHS")), ok=ok)

    rec = json.load(open(r1, encoding="utf-8"))
    ok = (rec.get("schema") == "mz21-build-receipt/2"
          and rec.get("external", {}).get("count") == 2
          and rec.get("external", {}).get("batch_symvers_sha256")
          == sha256_file(tree_symvers)
          and rec.get("kernel", {}).get("release") == RELEASE)
    record("P1_receipt_shape", "zero", rc,
           "schema=%s external.count=%s kernel.release=%s"
           % (rec.get("schema"), rec.get("external", {}).get("count"),
              rec.get("kernel", {}).get("release")), ok=ok)

    # ---- P2 树内-only --------------------------------------------------
    r2 = os.path.join(run_dir, "receipt-intree-only.json")
    rc, out, err = run(create_args(tree, r2))
    prefix = "" if rc == 0 else (out + err)
    record("P2_create_intree_only", "zero", rc, prefix)
    rc, out, err = run(["verify", "--receipt", r2])
    record("P2_verify_intree_only", "zero", rc, out + err)

    # ---- P4 CSV 清单（表头 + 绝对路径）---------------------------------
    csv_rows = []
    for name, ko, sv in ext:
        csv_rows.append({
            "module": name,
            "repo": "https://example.invalid/%s.git" % name,
            "commit": COMMIT,
            "ko_path": ko,
            "symvers_path": sv,
            "build_dir": ext_dir,
            "batch": "b1",
            "license": "GPL-2.0-only",
        })
    m_csv = write_manifest(os.path.join(run_dir, "external-good.csv"),
                           csv_rows, delim=",")
    r_csv = os.path.join(run_dir, "receipt-csv.json")
    rc, out, err = run(create_args(tree, r_csv, m_csv))
    record("P4_create_csv_manifest", "zero", rc, out + err)
    fmt = None
    if os.path.isfile(r_csv):
        fmt = (json.load(open(r_csv, encoding="utf-8")).get("external") or {}) \
            .get("manifest", {}).get("format")
    rc2, out2, err2 = run(["verify", "--receipt", r_csv])
    record("P4_verify_csv_manifest", "zero", rc2,
           "manifest.format=%r %s" % (fmt, err2), ok=(rc == 0 and rc2 == 0
                                                      and fmt == "csv"))

    # ---- N1 外部 ko 改 1 字节 ------------------------------------------
    alpha = ext[0][1]
    with open(alpha, "ab") as f:
        f.write(b"\x00")
    rc, out, err = run(["verify", "--receipt", r1])
    record("N1_verify_tampered_ko", "nonzero", rc, err)
    # 还原（重写为原样）
    make_ko(alpha, RELEASE, b"ext_alpha")

    # ---- N2 外部 symvers 换成另一批次（生成后替换）--------------------
    beta_sv = ext[1][2]
    original = open(beta_sv, "rb").read()
    write(beta_sv, open(other_symvers, "rb").read())
    rc, out, err = run(["verify", "--receipt", r1])
    record("N2_verify_cross_batch_symvers", "nonzero", rc, err)
    write(beta_sv, original)

    # ---- N3 清单指向另一批次 symvers -----------------------------------
    m3 = write_manifest(
        os.path.join(run_dir, "external-otherbatch.tsv"),
        rows_for(ext, symvers_of={"ext_alpha": other_symvers}))
    rc, out, err = run(create_args(tree, os.path.join(run_dir, "r3.json"), m3))
    record("N3_create_cross_batch_symvers", "nonzero", rc, err)

    # ---- N4 与树内 modules.order 重名 ----------------------------------
    coll = [("tree_mod", *ext[0][1:])]
    m4 = write_manifest(os.path.join(run_dir, "external-collision.tsv"),
                        rows_for(coll))
    rc, out, err = run(create_args(tree, os.path.join(run_dir, "r4.json"), m4))
    record("N4_create_name_collision", "nonzero", rc, err)

    # ---- N5 清单指向不存在的 ko ----------------------------------------
    missing_ko = os.path.join(ext_dir, "does_not_exist.ko")
    m5_rows = rows_for([("ext_missing", missing_ko, ext[0][2])])
    m5 = write_manifest(os.path.join(run_dir, "external-missing-ko.tsv"), m5_rows)
    rc, out, err = run(create_args(tree, os.path.join(run_dir, "r5.json"), m5))
    record("N5_create_missing_ko", "nonzero", rc, err)

    # ---- N6 缺少 symvers_path ------------------------------------------
    row6 = rows_for([ext[0]])[0]
    row6["symvers_path"] = ""
    m6 = write_manifest(os.path.join(run_dir, "external-no-symvers.tsv"), [row6])
    rc, out, err = run(create_args(tree, os.path.join(run_dir, "r6.json"), m6))
    record("N6_create_no_symvers_path", "nonzero", rc, err)

    # ---- N7 kernel_release 不可得 --------------------------------------
    tree7 = make_tree(os.path.join(run_dir, "tree-norelease"))
    os.unlink(os.path.join(tree7, "include/config/kernel.release"))
    write(os.path.join(tree7, "vmlinux"), b"\x7fELF no version marker\n")
    ext7 = make_external(os.path.join(run_dir, "external-norelease"),
                         os.path.join(tree7, "Module.symvers"), ["ext_gamma"])
    m7 = write_manifest(os.path.join(run_dir, "external-norelease.tsv"),
                        rows_for(ext7))
    r7 = os.path.join(run_dir, "receipt-unknown-release.json")
    rc, out, err = run(create_args(tree7, r7, m7))
    recorded = None
    if os.path.isfile(r7):
        recorded = json.load(open(r7, encoding="utf-8")).get("kernel", {}).get("release")
    ok = rc != 0 and recorded == "UNKNOWN"
    record("N7_unknown_release_fails", "nonzero", rc,
           "rc=%d recorded_release=%r stderr=%s" % (rc, recorded, err.strip()[:200]),
           ok=ok)

    # ---- C1 v1 收据兼容 ------------------------------------------------
    v1 = json.load(open(r1, encoding="utf-8"))
    v1["schema"] = "mz21-build-receipt/1"
    v1.pop("kernel", None)
    v1.pop("external", None)
    rv1 = os.path.join(run_dir, "receipt-v1.json")
    write(rv1, json.dumps(v1, ensure_ascii=False, indent=2, sort_keys=True) + "\n")
    rc, out, err = run(["verify", "--receipt", rv1])
    detail = out + err
    rc2, out2, err2 = run(["paths", "--receipt", rv1])
    v1_count = None
    for ln in out2.splitlines():
        if ln.startswith("EXTERNAL_COUNT="):
            v1_count = ln.split("=", 1)[1].strip("'")
    ok = rc == 0 and rc2 == 0 and v1_count == "0"
    record("C1_v1_backward_compat", "zero", rc,
           detail + "paths EXTERNAL_COUNT=%r rc=%d" % (v1_count, rc2), ok=ok)

    # ---- 汇总 ----------------------------------------------------------
    failed = [r for r in results if not r[3]]
    summary = os.path.join(run_dir, "SUMMARY.txt")
    with open(summary, "w", encoding="utf-8") as f:
        for name, expect, rc, ok in results:
            f.write("case=%-32s expect=%-7s rc=%-3d verdict=%s\n"
                    % (name, expect, rc, "PASS" if ok else "FAIL"))
        f.write("TOTAL=%d FAILED=%d\n" % (len(results), len(failed)))
    print()
    print("SUMMARY: %d 例，%d 例不符合预期" % (len(results), len(failed)))
    print("evidence: %s" % summary)
    if failed:
        print("RESULT: FAIL")
        return 1
    print("RESULT: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
