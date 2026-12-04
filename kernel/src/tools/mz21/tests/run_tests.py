#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""run_tests.py — 一键、离线、只读的 boot/AVB 正负样品 + 原子发布回归（R1）。

覆盖：
  1) 合成正样品（spec / vendor 布局 / hashtree）→ 结构 PASS + avbtool PASS；
  2) 合成负样品 → 按预期 REJECT(exit 2) 或 FAIL(exit 1)，命中具体结论码；
  3) 打包器门禁（ramdisk/签名段/footer/重叠/版本/布局/分区/内核/容量）→ 逐项 REJECT；
  4) 原子发布语义：
       - 成功路径（结构 PASS + avbtool PASS + TRUST=trusted，显式 --trusted-key）
         原子发布，两次生成 byte-identical；
       - guard：avbtool 内嵌公钥自洽 PASS 但未给 --trusted-key → exit 6，
         --out 不存在/原字节不变、无临时残留；
       - 预置哨兵正式输出 + 强制失败（AVB FAIL / TRUST untrusted / avbtool 缺失 /
         内核越界）→ 正式输出 sha256 不变、目标目录无残留临时文件、退出码符合预期；
       - 别名保护：--report-json 与 --out / 输入同路径或硬链接 → REJECT(exit 2) 且不写文件；
       - 隔离诊断模式：只写 *.untrusted.img/.json，绝不触碰正式输出，始终 exit 3；
  5) 真实镜像（若存在）：原厂 PASS、已发布候选明示 FAIL（A_HASH_MISMATCH + A_COVERAGE_GAP，
     覆盖 207,360 B 内核载荷 + 1,536 B 页填充 = 208,896 B）；--trusted-key 显式受信核验；
     无受信公钥时原厂内核重打包被 guard 拒绝，显式受信公钥下结果与原厂镜像 byte-identical；
     诊断模式复现候选 sha256。

AVB 裁决者为官方 AOSP avbtool（不在本仓库内，按绝对路径以子进程调用，python3 -I，cwd 隔离）。
avbtool 缺失时整套 AVB 断言标 NOT-RUN 并以退出码 2 结束（不伪装 PASS）。

不访问网络、不调用 adb/fastboot、不修改任何输入文件。
用法：python3 run_tests.py [--workdir DIR] [--keep] [--skip-real] [--avbtool PATH]
"""

import argparse
import hashlib
import importlib.util
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
TOOL_DIR = os.path.dirname(HERE)
VERIFIER = os.path.join(TOOL_DIR, "avb_verify.py")
PACKER = os.path.join(TOOL_DIR, "make-boot-img.py")

AVBTOOL_CANDIDATES = [
    "/work/p10-inputs-untrusted/avbtool/avbtool.py",
    "/work/p10/p10-tools/avbtool.py",
    "/work/tools/avbtool/avbtool.py",
]

RESULTS = []
TEMP_PREFIX = ".mz21-boot-img."


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def record(name, ok, detail):
    RESULTS.append((name, ok, detail))
    print("[%s] %s%s" % ("PASS" if ok else "FAIL", name,
                        "" if ok else "\n      " + detail.replace("\n", "\n      ")))
    return ok


def run(cmd, timeout=900):
    return subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                          text=True, timeout=timeout)


def check_exit_and_text(name, proc, expected_exit, must_contain):
    ok = proc.returncode == expected_exit
    missing = [s for s in must_contain if s not in proc.stdout]
    if missing:
        ok = False
    detail = "exit=%d (want %d)" % (proc.returncode, expected_exit)
    if missing:
        detail += "; missing in output: %r" % missing
    if not ok:
        detail += "\n--- output (tail) ---\n" + "\n".join(proc.stdout.splitlines()[-40:])
    return record(name, ok, detail)


def find_avbtool(explicit=None):
    candidates = []
    if explicit:
        candidates.append(explicit)
    if os.environ.get("MZ21_AVBTOOL"):
        candidates.append(os.environ["MZ21_AVBTOOL"])
    candidates.extend(AVBTOOL_CANDIDATES)
    for c in candidates:
        if c and os.path.isfile(c):
            return os.path.abspath(c)
    return None


def load_make_samples():
    spec = importlib.util.spec_from_file_location(
        "mz21_make_samples", os.path.join(HERE, "make_samples.py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def dir_snapshot(path):
    return sorted(os.listdir(path))


def temp_files_in(path):
    return [n for n in os.listdir(path) if n.startswith(TEMP_PREFIX)]


def avb_pubkey_blob_to_pem(blob):
    """把镜像内嵌的 AVB 公钥 blob 转成 PEM 公钥（仅公钥；用于 --trusted-key 实测）。"""
    ms = load_make_samples()
    num_bits = struct.unpack_from(">I", blob, 0)[0]
    n_bytes = num_bits // 8
    modulus = int.from_bytes(blob[8:8 + n_bytes], "big")
    return ms.rsa_public_key_pem(modulus)


def extract_embedded_pubkey(image_path):
    with open(image_path, "rb") as f:
        data = f.read()
    footer = data[-64:]
    vbmeta_offset = struct.unpack_from(">Q", footer, 20)[0]
    vbmeta_size = struct.unpack_from(">Q", footer, 28)[0]
    vbmeta = data[vbmeta_offset:vbmeta_offset + vbmeta_size]
    auth_size = struct.unpack_from(">Q", vbmeta, 12)[0]
    aux_size = struct.unpack_from(">Q", vbmeta, 20)[0]
    pubkey_offset = struct.unpack_from(">Q", vbmeta, 64)[0]
    pubkey_size = struct.unpack_from(">Q", vbmeta, 72)[0]
    aux = vbmeta[256 + auth_size:256 + auth_size + aux_size]
    return aux[pubkey_offset:pubkey_offset + pubkey_size]


# --------------------------------------------------------------------------
# 附加边界（--trusted-key / 结构拒绝 / 打包器门禁）
# --------------------------------------------------------------------------

def extra_tests(workdir, manifest):
    print("\n== 附加边界测试（--trusted-key / 结构 / 门禁） ==")
    pos = os.path.join(workdir, "pos_spec_boot.img")
    tpl = os.path.join(workdir, "tpl_ok.img")
    kernel = os.path.join(workdir, "kernel_ok.bin")
    pem_ok = os.path.join(workdir, manifest["trusted_key_pem"])
    pem_wrong = os.path.join(workdir, manifest["trusted_key_pem_wrong"])

    # 1) --trusted-key 匹配 → exit 0 且 TRUST: trusted
    proc = run([sys.executable, VERIFIER, "--image", pos, "--partition", "boot",
                "--trusted-key", pem_ok])
    check_exit_and_text("extra:trusted-key-match", proc, 0,
                        ["AVB_PAYLOAD: PASS", "TRUST      : trusted"])

    # 2) --trusted-key 不匹配 → exit 1 V_KEY_MISMATCH 且 untrusted
    proc = run([sys.executable, VERIFIER, "--image", pos, "--partition", "boot",
                "--trusted-key", pem_wrong])
    check_exit_and_text("extra:trusted-key-mismatch", proc, 1,
                        ["V_KEY_MISMATCH", "TRUST      : untrusted"])

    # 3) 不给 --trusted-key → 仍固定 untrusted（嵌入公钥自洽 != 设备信任链）
    proc = run([sys.executable, VERIFIER, "--image", pos, "--partition", "boot"])
    check_exit_and_text("extra:default-untrusted", proc, 0,
                        ["TRUST      : untrusted", "设备信任链"])

    # 4) 错误分区名 → A_PARTITION_MISMATCH
    proc = run([sys.executable, VERIFIER, "--image", pos, "--partition", "system"])
    check_exit_and_text("extra:wrong-partition", proc, 1, ["A_PARTITION_MISMATCH"])

    # 5) 截断文件 → REJECT E_TRUNCATED（输入拒绝，未调用 avbtool）
    truncated = os.path.join(workdir, "rej_truncated.img")
    with open(pos, "rb") as f:
        head = f.read(1000)
    with open(truncated, "wb") as f:
        f.write(head)
    proc = run([sys.executable, VERIFIER, "--image", truncated])
    check_exit_and_text("extra:truncated", proc, 2, ["REJECT [E_TRUNCATED]"])

    # 6) 空文件 → REJECT
    empty = os.path.join(workdir, "rej_empty.img")
    open(empty, "wb").close()
    proc = run([sys.executable, VERIFIER, "--image", empty])
    check_exit_and_text("extra:empty", proc, 2, ["REJECT [E_NOT_BOOT_IMAGE]"])

    # 7) 不存在的文件 → REJECT E_NOT_FOUND
    proc = run([sys.executable, VERIFIER, "--image",
                os.path.join(workdir, "no-such-file.img")])
    check_exit_and_text("extra:not-found", proc, 2, ["REJECT [E_NOT_FOUND]"])

    # 8) avbtool 显式缺失 → NOT-RUN（exit 2），不得伪装 PASS
    proc = run([sys.executable, VERIFIER, "--image", pos, "--partition", "boot",
                "--avbtool", os.path.join(workdir, "no-avbtool.py")])
    check_exit_and_text("extra:avbtool-missing-not-run", proc, 2,
                        ["A_ARBITER_MISSING", "AVB_PAYLOAD: NOT-RUN"])

    # 9) 打包器：cmdline 过长 → E_CMDLINE_TOO_LONG
    proc = run([sys.executable, PACKER, "--stock-boot", tpl, "--kernel", kernel,
                "--out", os.path.join(workdir, "out-cmdline.img"),
                "--cmdline", "x" * 1600])
    check_exit_and_text("extra:cmdline-too-long", proc, 2,
                        ["REJECT [E_CMDLINE_TOO_LONG]"])

    # 10) 打包器：--out 覆盖模板 → E_ALIAS（别名保护，早于任何写操作）
    proc = run([sys.executable, PACKER, "--stock-boot", tpl, "--kernel", kernel,
                "--out", tpl])
    check_exit_and_text("extra:out-is-input", proc, 2, ["REJECT [E_ALIAS]"])


# --------------------------------------------------------------------------
# 原子发布 / 别名保护 / 诊断隔离
# --------------------------------------------------------------------------

def atomic_tests(workdir, manifest):
    print("\n== 原子发布 / 别名保护 / 诊断隔离 ==")
    adir = os.path.join(workdir, "atomic")
    os.makedirs(adir, exist_ok=True)
    tpl = os.path.join(workdir, "tpl_ok.img")
    same = os.path.join(workdir, "kernel_same.bin")
    other = os.path.join(workdir, "kernel_ok.bin")
    big = os.path.join(workdir, "kernel_big.bin")
    bad = os.path.join(workdir, "kernel_bad.bin")
    tpl_sha = sha256_file(tpl)
    pem_ok = os.path.join(workdir, manifest["trusted_key_pem"])

    def pack(args):
        return run([sys.executable, PACKER] + args)

    # ---------- A. 成功路径：显式受信公钥 + 原子发布 + 两次 byte-identical ----------
    # 正式发布要求 TRUST=trusted；合成正样品由 make_samples 的测试密钥签名，
    # 这里把对应 PEM 公钥显式交给 --trusted-key（仅证明机制，不声称设备信任链）。
    ok1 = os.path.join(adir, "ok1.img")
    ok2 = os.path.join(adir, "ok2.img")
    p1 = pack(["--stock-boot", tpl, "--kernel", same, "--out", ok1,
               "--report-json", os.path.join(adir, "ok1.json"),
               "--trusted-key", pem_ok])
    check_exit_and_text("atomic:publish-ok", p1, 0,
                        ["已原子发布", "AVB_PAYLOAD: PASS", "TRUST      : trusted"])
    p2 = pack(["--stock-boot", tpl, "--kernel", same, "--out", ok2,
               "--trusted-key", pem_ok])
    check_exit_and_text("atomic:publish-ok-second", p2, 0, ["已原子发布"])
    identical = (os.path.isfile(ok1) and os.path.isfile(ok2)
                 and sha256_file(ok1) == sha256_file(ok2) == tpl_sha)
    record("atomic:publish-byte-identical", identical,
           "ok1=%s ok2=%s tpl=%s" % (
               sha256_file(ok1) if os.path.isfile(ok1) else None,
               sha256_file(ok2) if os.path.isfile(ok2) else None, tpl_sha))
    left = temp_files_in(adir)
    record("atomic:publish-no-temp-residue", not left, "残留临时文件：%r" % left)
    with open(os.path.join(adir, "ok1.json")) as f:
        rep = json.load(f)
    record("atomic:publish-report-json",
           rep.get("published") is True and rep.get("avb_status") == "PASS"
           and rep.get("trust_status") == "trusted"
           and rep.get("out_sha256") == tpl_sha
           and rep.get("facts", {}).get("trusted_key_sha256"),
           "report=%r" % {k: rep.get(k) for k in
                          ("published", "avb_status", "trust_status", "out_sha256")})

    # ---------- A2. guard：avbtool 内嵌公钥自洽 PASS 但无显式受信公钥 ----------
    # 必须拒绝正式发布（exit=6），--out 不存在 / 原字节不变，无临时残留。
    untrusted_out = os.path.join(adir, "untrusted-blocked.img")
    proc = pack(["--stock-boot", tpl, "--kernel", same, "--out", untrusted_out])
    record("guard:untrusted-blocks-publish",
           proc.returncode == 6
           and not os.path.exists(untrusted_out)
           and not temp_files_in(adir)
           and all(s in proc.stdout for s in
                   ("RELEASE BLOCKED", "TRUST=untrusted", "--trusted-key",
                    "TRUST      : untrusted", "已删除")),
           "exit=%d exists=%s temp=%r\n--- output (tail) ---\n%s" % (
               proc.returncode, os.path.exists(untrusted_out),
               temp_files_in(adir), "\n".join(proc.stdout.splitlines()[-30:])))

    # ---------- B. 哨兵正式输出 + 强制失败 ----------
    sentinel = (b"SENTINEL-FORMAL-OUTPUT-DO-NOT-TOUCH\n" * 16)
    sentinel_sha = hashlib.sha256(sentinel).hexdigest()

    def sentinel_case(name, out_name, extra_args, expect_exit, expect_text):
        out = os.path.join(adir, out_name)
        with open(out, "wb") as f:
            f.write(sentinel)
        before = dir_snapshot(adir)
        proc = pack(["--stock-boot", tpl, "--out", out] + extra_args)
        after_sha = sha256_file(out)
        ok = (proc.returncode == expect_exit
              and after_sha == sentinel_sha
              and all(s in proc.stdout for s in expect_text)
              and not temp_files_in(adir)
              and dir_snapshot(adir) == before)
        detail = ("exit=%d(want %d) sha_ok=%s temp=%r dir_ok=%s"
                  % (proc.returncode, expect_exit, after_sha == sentinel_sha,
                     temp_files_in(adir), dir_snapshot(adir) == before))
        if not ok:
            detail += "\n--- output (tail) ---\n" + "\n".join(proc.stdout.splitlines()[-25:])
        return record(name, ok, detail)

    sentinel_case("atomic:fail-avb-keeps-sentinel", "fail-avb.img",
                  ["--kernel", other], 3, ["RELEASE BLOCKED", "未发布"])
    sentinel_case("guard:untrusted-keeps-sentinel", "untrusted-sentinel.img",
                  ["--kernel", same], 6,
                  ["RELEASE BLOCKED", "TRUST=untrusted", "未发布"])
    sentinel_case("atomic:fail-avbtool-missing-keeps-sentinel", "fail-norun.img",
                  ["--kernel", same, "--avbtool",
                   os.path.join(workdir, "no-avbtool.py")], 5,
                  ["avbtool 不可用", "未发布"])
    sentinel_case("atomic:fail-kernel-too-big-keeps-sentinel", "fail-big.img",
                  ["--kernel", big], 2, ["REJECT [E_KERNEL_TOO_BIG]"])
    sentinel_case("atomic:fail-kernel-not-image-keeps-sentinel", "fail-bad.img",
                  ["--kernel", bad], 2, ["REJECT [E_KERNEL_NOT_IMAGE]"])

    # ---------- C. 别名保护（exit 2，且不写任何文件） ----------
    alias_out = os.path.join(adir, "alias-same.img")
    proc = pack(["--stock-boot", tpl, "--kernel", same, "--out", alias_out,
                 "--report-json", alias_out])
    record("alias:report-equals-out",
           proc.returncode == 2 and "REJECT [E_ALIAS]" in proc.stdout
           and not os.path.exists(alias_out),
           "exit=%d exists=%s" % (proc.returncode, os.path.exists(alias_out)))

    hl_out = os.path.join(adir, "alias-hl.img")
    hl_json = os.path.join(adir, "alias-hl.json")
    with open(hl_out, "wb") as f:
        f.write(b"HL-SENTINEL")
    if os.path.exists(hl_json):
        os.unlink(hl_json)
    os.link(hl_out, hl_json)
    before_sha = sha256_file(hl_out)
    proc = pack(["--stock-boot", tpl, "--kernel", same, "--out", hl_out,
                 "--report-json", hl_json])
    record("alias:report-hardlink-of-out",
           proc.returncode == 2 and "REJECT [E_ALIAS]" in proc.stdout
           and sha256_file(hl_out) == before_sha,
           "exit=%d sha_same=%s" % (proc.returncode, sha256_file(hl_out) == before_sha))

    kernel_sha = sha256_file(same)
    proc = pack(["--stock-boot", tpl, "--kernel", same, "--out",
                 os.path.join(adir, "alias-kernel-out.img"),
                 "--report-json", same])
    record("alias:report-equals-kernel-input",
           proc.returncode == 2 and "REJECT [E_ALIAS]" in proc.stdout
           and sha256_file(same) == kernel_sha
           and not os.path.exists(os.path.join(adir, "alias-kernel-out.img")),
           "exit=%d" % proc.returncode)

    tpl_before = sha256_file(tpl)
    proc = pack(["--stock-boot", tpl, "--kernel", same, "--out", tpl])
    record("alias:out-equals-template-input",
           proc.returncode == 2 and "REJECT [E_ALIAS]" in proc.stdout
           and sha256_file(tpl) == tpl_before,
           "exit=%d" % proc.returncode)

    # ---------- D. 诊断模式严格隔离 ----------
    formal = os.path.join(adir, "formal.img")
    with open(formal, "wb") as f:
        f.write(sentinel)
    diag = os.path.join(adir, "diag")
    proc = pack(["--stock-boot", tpl, "--kernel", other, "--diagnostic-dir", diag,
                 "--allow-untrusted-diagnostic"])
    diag_entries = dir_snapshot(diag) if os.path.isdir(diag) else []
    json_path = os.path.join(diag, "boot.untrusted.json")
    dj = {}
    if os.path.isfile(json_path):
        with open(json_path) as f:
            dj = json.load(f)
    record("diag:isolated-artifacts",
           proc.returncode == 3
           and diag_entries == ["boot.untrusted.img", "boot.untrusted.json"]
           and sha256_file(formal) == sentinel_sha
           and dj.get("untrusted") is True and dj.get("diagnostic") is True
           and dj.get("publish") is False and dj.get("release_blocked") is True
           and dj.get("avb_status") == "FAIL" and dj.get("trust_status") == "untrusted"
           and "UNTRUSTED DIAGNOSTIC" in proc.stdout,
           "exit=%d entries=%r formal_sha_ok=%s json=%r" % (
               proc.returncode, diag_entries, sha256_file(formal) == sentinel_sha,
               {k: dj.get(k) for k in ("untrusted", "avb_status", "trust_status")}))

    diag_img = os.path.join(diag, "boot.untrusted.img")
    record("diag:image-sha-matches-json",
           os.path.isfile(diag_img)
           and dj.get("image", {}).get("sha256") == sha256_file(diag_img),
           "sha=%s" % (sha256_file(diag_img) if os.path.isfile(diag_img) else None))

    # 诊断模式即使 avbtool 会 PASS 也必须非零退出（不伪装发布成功）
    diag2 = os.path.join(adir, "diag2")
    proc = pack(["--stock-boot", tpl, "--kernel", same, "--diagnostic-dir", diag2,
                 "--allow-untrusted-diagnostic"])
    with open(os.path.join(diag2, "boot.untrusted.json")) as f:
        dj2 = json.load(f)
    record("diag:never-exit-zero",
           proc.returncode == 3 and dj2.get("untrusted") is True
           and dj2.get("publish") is False,
           "exit=%d untrusted=%r publish=%r"
           % (proc.returncode, dj2.get("untrusted"), dj2.get("publish")))

    # 同输入（avbtool 自洽 PASS）在诊断模式下：只写隔离目录、exit 非零、
    # 工件标 untrusted / publish=false / release_blocked=true，绝不产生正式输出。
    diag2_entries = dir_snapshot(diag2) if os.path.isdir(diag2) else []
    record("diag:avb-pass-untrusted-marked",
           proc.returncode == 3
           and diag2_entries == ["boot.untrusted.img", "boot.untrusted.json"]
           and dj2.get("avb_status") == "PASS"
           and dj2.get("trust_status") == "untrusted"
           and dj2.get("untrusted") is True
           and dj2.get("publish") is False
           and dj2.get("release_blocked") is True
           and not any(n.endswith(".img") and not n.endswith(".untrusted.img")
                       for n in diag2_entries),
           "exit=%d entries=%r json=%r" % (
               proc.returncode, diag2_entries,
               {k: dj2.get(k) for k in
                ("avb_status", "trust_status", "untrusted", "publish", "release_blocked")}))

    # 诊断模式禁止 --out / --report-json；缺 --allow-untrusted-diagnostic 拒绝
    proc = pack(["--stock-boot", tpl, "--kernel", same, "--diagnostic-dir",
                 os.path.join(adir, "diag3"), "--allow-untrusted-diagnostic",
                 "--out", os.path.join(adir, "nope.img")])
    record("diag:forbids-out",
           proc.returncode == 2 and "REJECT [E_DIAGNOSTIC_ISOLATED]" in proc.stdout
           and not os.path.exists(os.path.join(adir, "nope.img")),
           "exit=%d" % proc.returncode)
    proc = pack(["--stock-boot", tpl, "--kernel", same, "--diagnostic-dir",
                 os.path.join(adir, "diag4")])
    record("diag:requires-explicit-flag",
           proc.returncode == 2
           and "REJECT [E_DIAGNOSTIC_FLAG_REQUIRED]" in proc.stdout,
           "exit=%d" % proc.returncode)


# --------------------------------------------------------------------------
# 真实镜像（只读；缺失则 SKIP）
# --------------------------------------------------------------------------

def real_tests(workdir, avbtool):
    print("\n== 真实镜像测试（只读，缺失则 SKIP） ==")
    real_stock = os.environ.get("MZ21_REAL_STOCK", "/work/boot-stock-official.img")
    real_cand = os.environ.get(
        "MZ21_REAL_CANDIDATE",
        "/work/p10/inputs/release-assets/boot-m2461-6.1.25-v1.0.img")
    real_image = os.environ.get(
        "MZ21_REAL_IMAGE",
        "/work/p10/inputs/release-assets/Image-m2461-6.1.25-v1.0")

    if not os.path.isfile(real_stock):
        record("real:stock", True, "SKIP（缺 %s）" % real_stock)
        return

    stock_sha = sha256_file(real_stock)

    # 1) 原厂：结构 PASS + avbtool PASS；只读
    proc = run([sys.executable, VERIFIER, "--image", real_stock, "--partition", "boot",
                "--avbtool", avbtool])
    check_exit_and_text("real:stock", proc, 0,
                        ["AVB_PAYLOAD: PASS", "A_AVBTOOL_PASS", "TRUST      : untrusted"])
    record("real:stock:read-only", sha256_file(real_stock) == stock_sha,
           "校验过程修改了输入文件")

    # 2) 原厂 + 显式受信公钥（由内嵌公钥 blob 转 PEM）→ TRUST: trusted
    pem = os.path.join(workdir, "stock_avb_pub.pem")
    with open(pem, "w") as f:
        f.write(avb_pubkey_blob_to_pem(extract_embedded_pubkey(real_stock)))
    proc = run([sys.executable, VERIFIER, "--image", real_stock, "--partition", "boot",
                "--trusted-key", pem, "--avbtool", avbtool])
    check_exit_and_text("real:stock:trusted-key", proc, 0,
                        ["TRUST      : trusted", "A_TRUSTED_KEY", "AVB_PAYLOAD: PASS"])

    # 3) 原厂内核 + 原厂模板：无受信公钥 -> 正式发布被 guard 拒绝（exit=6）
    with open(real_stock, "rb") as f:
        f.seek(4096)
        kernel = f.read(33892864)
    kernel_path = os.path.join(workdir, "Image-from-stock")
    with open(kernel_path, "wb") as f:
        f.write(kernel)
    blocked_stock_out = os.path.join(workdir, "real-publish", "boot-no-key.img")
    os.makedirs(os.path.dirname(blocked_stock_out), exist_ok=True)
    proc = run([sys.executable, PACKER, "--stock-boot", real_stock,
                "--kernel", kernel_path, "--out", blocked_stock_out,
                "--avbtool", avbtool])
    record("real:publish-stock-no-key-blocked",
           proc.returncode == 6 and not os.path.exists(blocked_stock_out)
           and not temp_files_in(os.path.dirname(blocked_stock_out))
           and all(s in proc.stdout for s in
                   ("RELEASE BLOCKED", "TRUST=untrusted", "--trusted-key")),
           "exit=%d exists=%s temp=%r" % (
               proc.returncode, os.path.exists(blocked_stock_out),
               temp_files_in(os.path.dirname(blocked_stock_out))))

    # 4) 原厂内核 + 原厂模板 + 显式受信公钥 -> 原子发布，byte-identical 于原厂镜像。
    #    PEM 来自镜像内嵌公钥 blob（步骤 2 已提取）：只用于验证 "显式 --trusted-key
    #    且 avbtool --key 通过" 的机制，不声称这是一条独立的设备信任链。
    real_out = os.path.join(workdir, "real-publish", "boot-repacked.img")
    proc = run([sys.executable, PACKER, "--stock-boot", real_stock,
                "--kernel", kernel_path, "--out", real_out,
                "--trusted-key", pem, "--avbtool", avbtool])
    record("real:publish-stock-kernel-byte-identical",
           proc.returncode == 0 and os.path.isfile(real_out)
           and sha256_file(real_out) == stock_sha
           and "TRUST      : trusted" in proc.stdout,
           "exit=%d out=%s want=%s" % (
               proc.returncode,
               sha256_file(real_out) if os.path.isfile(real_out) else None,
               stock_sha))
    os.unlink(kernel_path)

    if not os.path.isfile(real_cand):
        record("real:candidate", True, "SKIP（缺 %s）" % real_cand)
        return

    cand_sha = sha256_file(real_cand)

    # 5) 候选：结构 PASS，AVB FAIL；A_HASH_MISMATCH + A_COVERAGE_GAP
    proc = run([sys.executable, VERIFIER, "--image", real_cand, "--partition", "boot",
                "--avbtool", avbtool])
    check_exit_and_text(
        "real:candidate", proc, 1,
        ["AVB_PAYLOAD: FAIL", "A_HASH_MISMATCH", "A_COVERAGE_GAP",
         "e055cf1678776334c2aa5abc23886ca1633ee6252d89e234e4ea5380e6b846cb",
         "208896", "207360", "1536", "STRUCTURE  : PASS"])
    record("real:candidate:read-only", sha256_file(real_cand) == cand_sha,
           "校验过程修改了输入文件")

    # 6) 候选 JSON：覆盖范围算术精确值
    proc = run([sys.executable, VERIFIER, "--image", real_cand, "--partition", "boot",
                "--json", "--avbtool", avbtool])
    try:
        data = json.loads(proc.stdout)
    except ValueError:
        data = {}
    facts = data.get("facts", {})
    record("real:candidate:coverage-arithmetic",
           facts.get("coverage_uncovered_bytes") == 208896
           and facts.get("coverage_kernel_payload_bytes") == 207360
           and facts.get("coverage_page_padding_bytes") == 1536
           and data.get("avb_status") == "FAIL",
           "facts=%r" % {k: facts.get(k) for k in
                         ("coverage_uncovered_bytes", "coverage_kernel_payload_bytes",
                          "coverage_page_padding_bytes", "avb_status")})

    # 7) 候选 + 显式受信公钥 → 签名链本身没问题，但载荷 FAIL，故仍 untrusted
    proc = run([sys.executable, VERIFIER, "--image", real_cand, "--partition", "boot",
                "--trusted-key", pem, "--avbtool", avbtool])
    check_exit_and_text("real:candidate:trusted-key-still-fail", proc, 1,
                        ["A_HASH_MISMATCH", "TRUST      : untrusted"])

    # 8) 打包器发布路径被阻断（哨兵不被覆盖）
    blocked_out = os.path.join(workdir, "real-blocked", "boot.img")
    os.makedirs(os.path.dirname(blocked_out), exist_ok=True)
    with open(blocked_out, "wb") as f:
        f.write(b"REAL-SENTINEL")
    blocked_sha = sha256_file(blocked_out)
    proc = run([sys.executable, PACKER, "--stock-boot", real_stock,
                "--kernel", real_image, "--out", blocked_out, "--avbtool", avbtool])
    record("real:publish-blocked-keeps-sentinel",
           proc.returncode == 3 and sha256_file(blocked_out) == blocked_sha
           and not temp_files_in(os.path.dirname(blocked_out)),
           "exit=%d sha_same=%s" % (proc.returncode,
                                    sha256_file(blocked_out) == blocked_sha))

    # 9) 诊断模式复现已发布候选的 sha256（证明装配字节级一致）
    diag = os.path.join(workdir, "real-diag")
    proc = run([sys.executable, PACKER, "--stock-boot", real_stock,
                "--kernel", real_image, "--diagnostic-dir", diag,
                "--allow-untrusted-diagnostic", "--avbtool", avbtool])
    diag_img = os.path.join(diag, "boot.untrusted.img")
    record("real:diag-reproduces-candidate",
           proc.returncode == 3 and os.path.isfile(diag_img)
           and sha256_file(diag_img) == cand_sha,
           "exit=%d diag=%s candidate=%s" % (
               proc.returncode,
               sha256_file(diag_img) if os.path.isfile(diag_img) else None,
               cand_sha))


# --------------------------------------------------------------------------

def main(argv=None):
    ap = argparse.ArgumentParser()
    ap.add_argument("--workdir", default=None, help="样本输出目录（默认临时目录）")
    ap.add_argument("--keep", action="store_true", help="保留临时目录")
    ap.add_argument("--verbose", action="store_true")
    ap.add_argument("--skip-real", action="store_true", help="跳过真实镜像测试")
    ap.add_argument("--avbtool", default=None, help="官方 avbtool.py 绝对路径")
    args = ap.parse_args(argv)

    for path in (VERIFIER, PACKER):
        if not os.path.isfile(path):
            print("缺少必需文件：%s" % path)
            return 2

    avbtool = find_avbtool(args.avbtool)
    if not avbtool:
        print("NOT-RUN: 未找到官方 AOSP avbtool（%s）" % ", ".join(AVBTOOL_CANDIDATES))
        print("         AVB 裁决只能由 avbtool 做出；拒绝在缺失裁决者时伪装 PASS。")
        return 2
    print("AVB arbiter : %s (sha256=%s)" % (avbtool, sha256_file(avbtool)))

    if args.workdir:
        workdir = os.path.abspath(args.workdir)
        os.makedirs(workdir, exist_ok=True)
        keep = True
    else:
        workdir = tempfile.mkdtemp(prefix="mz21-bootavb-tests-")
        keep = args.keep

    try:
        proc = run([sys.executable, os.path.join(HERE, "make_samples.py"),
                    "--outdir", workdir])
        if proc.returncode != 0:
            print(proc.stdout)
            print("make_samples.py 生成失败")
            return 2
        with open(os.path.join(workdir, "manifest.json")) as f:
            manifest = json.load(f)

        print("\n== 合成样品测试（%d 项）==" % len(manifest["samples"]))
        for entry in manifest["samples"]:
            tool = entry["tool"]
            path = os.path.join(workdir, entry["file"])
            if tool == "none":
                continue
            if tool == "verify":
                cmd = [sys.executable, VERIFIER, "--image", path,
                       "--avbtool", avbtool] + entry.get("args", [])
                proc = run(cmd)
                name = "verify:%s" % entry["file"]
            elif tool == "pack":
                template = os.path.join(workdir, entry.get("template", entry["file"]))
                kernel = os.path.join(workdir, entry["kernel"])
                out = os.path.join(workdir, "out-" + entry["file"] + ".img")
                if os.path.exists(out):
                    os.remove(out)
                cmd = [sys.executable, PACKER, "--stock-boot", template,
                       "--kernel", kernel, "--out", out, "--avbtool", avbtool]
                if entry.get("trusted_key"):
                    cmd += ["--trusted-key",
                            os.path.join(workdir, entry["trusted_key"])]
                proc = run(cmd)
                name = "pack:%s" % entry["file"]
            else:
                record("unknown-tool:%s" % tool, False, "manifest tool=%r" % tool)
                continue
            check_exit_and_text(name, proc, entry["exit"], entry.get("must_contain", []))

        extra_tests(workdir, manifest)
        atomic_tests(workdir, manifest)

        if not args.skip_real:
            real_tests(workdir, avbtool)
        else:
            print("\n== 真实镜像测试：SKIP（--skip-real） ==")

        print("\n== 汇总 ==")
        failed = [r for r in RESULTS if not r[1]]
        print("AVB arbiter : %s" % avbtool)
        print("总计 %d 项，PASS %d，FAIL %d"
              % (len(RESULTS), len(RESULTS) - len(failed), len(failed)))
        if failed:
            for name, _, detail in failed:
                print("  - %s" % name)
            print("RESULT: FAIL")
            return 1
        print("RESULT: PASS")
        return 0
    finally:
        if not keep:
            shutil.rmtree(workdir, ignore_errors=True)
        else:
            print("\n样本目录保留在：%s" % workdir)


if __name__ == "__main__":
    sys.exit(main())
