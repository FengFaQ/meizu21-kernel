#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""MZ21 统一构建收据（build receipt）— create / verify。

目的：把一次统一构建的 VMLINUX、Image、System.map、Module.symvers、.config、
modules.order 与实际模块目录绑定在同一张收据里，使候选评估只能引用同一批次
的产物；历史/预编译模块只能通过 --compare-modules 进入，仅作对照。

schema mz21-build-receipt/2 起，收据同时绑定「树内模块」与「外部模块」：
  * 树内（in-tree）：modules.order 与 modules-dir 下的 .ko 集合逐一哈希；
  * 外部（external）：每个条目记录 ko 绝对路径/sha256/size/vermagic 与
    symvers 绝对路径/sha256，以及 repo/commit/license/batch/build_dir。
同批约束：外部 symvers 的 sha256 必须等于收据内 artifacts.symvers.sha256；
外部 ko 的 vermagic 必须等于树内 kernel_release（取不到则记录 UNKNOWN 并
显式判失败，绝不静默通过）。外部 module 不得与树内 modules.order 重名。

verify 兼容 schema mz21-build-receipt/1（v1 收据无外部绑定，EXTERNAL_COUNT=0）。

只依赖 Python 3 标准库（vermagic 优先用 modinfo，失败则解析 .modinfo 字符串；
kernel release 优先 include/config/kernel.release，其次 vmlinux 的
"Linux version ..." 字符串）。

用法：
  build-receipt.py create --build-dir DIR [--modules-dir DIR] --out receipt.json \\
      --git-commit SHA --toolchain-lock FILE \\
      [--external-manifest FILE] [--generated-by CMD]
  build-receipt.py verify --receipt receipt.json [--modules-dir DIR] \\
      [--compare-modules DIR]
  build-receipt.py paths --receipt receipt.json     # 输出 shell 赋值，供 run_all.sh eval

退出码：0 成功；2 任何校验失败/输入缺失。
"""
from __future__ import annotations

import argparse
import csv
import hashlib
import json
import mmap
import os
import platform
import re
import shlex
import subprocess
import sys
import time

SCHEMA_V2 = "mz21-build-receipt/2"
SCHEMA_V1 = "mz21-build-receipt/1"
SCHEMAS = (SCHEMA_V2, SCHEMA_V1)
SCHEMA = SCHEMA_V2

# 收据必须绑定的 6 个构建产物（相对 build-dir）。
ARTIFACTS = [
    ("vmlinux", "vmlinux"),
    ("image", "arch/arm64/boot/Image"),
    ("system_map", "System.map"),
    ("symvers", "Module.symvers"),
    ("config", ".config"),
    ("modules_order", "modules.order"),
]

# --external-manifest 的列（前 4 列必填；其余可选）。
EXTERNAL_COLUMNS = [
    "module", "repo", "commit", "ko_path",
    "symvers_path", "build_dir", "batch", "license",
]
EXTERNAL_REQUIRED = ("module", "repo", "commit", "ko_path")


def die(msg):
    print("build-receipt: ERROR: %s" % msg, file=sys.stderr)
    sys.exit(2)


def warn(msg):
    print("build-receipt: WARN: %s" % msg, file=sys.stderr)


def sha256_file(path, bufsize=1 << 20):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while True:
            b = f.read(bufsize)
            if not b:
                break
            h.update(b)
    return h.hexdigest()


def file_size(path):
    return os.stat(path).st_size


def utcnow():
    return time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())


def module_name_from_entry(entry):
    """modules.order 行 / 相对路径 -> 模块名（去目录、去 .ko）。"""
    base = os.path.basename(entry.strip())
    return base[:-3] if base.endswith(".ko") else base


def vermagic_of(path):
    """优先 modinfo -F vermagic；失败则解析 .modinfo 里的 vermagic= 字符串。"""
    try:
        cp = subprocess.run(["modinfo", "-F", "vermagic", path],
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                            text=True, timeout=30)
        out = cp.stdout.strip()
        if cp.returncode == 0 and out:
            return out
    except (OSError, subprocess.SubprocessError):
        pass
    try:
        with open(path, "rb") as f:
            blob = f.read()
        idx = blob.find(b"vermagic=")
        if idx >= 0:
            end = blob.find(b"\x00", idx)
            if end < 0:
                end = len(blob)
            txt = blob[idx:end].decode("utf-8", "replace")
            if txt.startswith("vermagic="):
                return txt[len("vermagic="):]
    except OSError:
        pass
    return "UNKNOWN"


def scan_marker(path, marker=b"Linux version ", maxlen=256):
    """在二进制里找 marker 后的第一个字段（用 mmap，不整读大文件）。"""
    try:
        with open(path, "rb") as f:
            if os.fstat(f.fileno()).st_size == 0:
                return None
            with mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as mm:
                i = mm.find(marker)
                if i < 0:
                    return None
                j = i + len(marker)
                seg = mm[j:min(len(mm), j + maxlen)]
                for sep in b"\x00 \n\t(":
                    k = seg.find(bytes([sep]))
                    if k == 0:
                        return None
                    if k > 0:
                        seg = seg[:k]
                txt = seg.decode("utf-8", "replace").strip()
                return txt or None
    except (OSError, ValueError):
        return None


def kernel_release_of(build_dir):
    """返回 (release, source, path)。取不到 -> ("UNKNOWN", "unknown", "")。"""
    p = os.path.join(build_dir, "include/config/kernel.release")
    if os.path.isfile(p):
        try:
            txt = open(p, encoding="utf-8", errors="replace").read().strip()
        except OSError:
            txt = ""
        if txt:
            return txt, "include/config/kernel.release", p
    p = os.path.join(build_dir, "include/generated/utsrelease.h")
    if os.path.isfile(p):
        try:
            txt = open(p, encoding="utf-8", errors="replace").read()
        except OSError:
            txt = ""
        m = re.search(r'#define\s+UTS_RELEASE\s+"([^"]+)"', txt)
        if m:
            return m.group(1), "include/generated/utsrelease.h", p
    vmlinux = os.path.join(build_dir, "vmlinux")
    if os.path.isfile(vmlinux):
        rel = scan_marker(vmlinux)
        if rel:
            return rel, "vmlinux:Linux version", vmlinux
    return "UNKNOWN", "unknown", ""


def vermagic_matches(vm, release):
    """模块 vermagic 的首个空格分隔 token 才是内核 release；其余是
    SMP/preempt/mod_unload/modversions/arch 后缀。UNKNOWN 一律不匹配。"""
    if not vm or not release or vm == "UNKNOWN" or release == "UNKNOWN":
        return False
    return vm.split()[0] == release


def scan_modules(dirpath):
    """递归扫描 .ko，返回按相对路径排序的记录（含 sha256/size/vermagic）。"""
    mods = []
    for root, dirs, files in os.walk(dirpath):
        dirs.sort()
        for fn in sorted(files):
            if not fn.endswith(".ko"):
                continue
            p = os.path.join(root, fn)
            rel = os.path.relpath(p, dirpath)
            mods.append({
                "rel": rel,
                "name": module_name_from_entry(rel),
                "path": os.path.abspath(p),
                "sha256": sha256_file(p),
                "size": file_size(p),
                "vermagic": vermagic_of(p),
            })
    mods.sort(key=lambda m: m["rel"])
    return mods


def read_order(path):
    entries = [ln.strip() for ln in
               open(path, encoding="utf-8", errors="replace").read().splitlines()
               if ln.strip()]
    names = sorted({module_name_from_entry(e) for e in entries})
    return entries, names


def write_json(path, obj):
    d = os.path.dirname(os.path.abspath(path))
    if d:
        os.makedirs(d, exist_ok=True)
    with open(path, "w", encoding="utf-8") as f:
        json.dump(obj, f, ensure_ascii=False, indent=2, sort_keys=True)
        f.write("\n")


def load_receipt(path):
    if not os.path.isfile(path):
        die("收据不存在: %s" % path)
    try:
        with open(path, encoding="utf-8") as f:
            r = json.load(f)
    except (OSError, ValueError) as exc:
        die("收据无法解析: %r" % exc)
    if r.get("schema") not in SCHEMAS:
        die("收据 schema 不匹配: %r 不在 %r 中" % (r.get("schema"), list(SCHEMAS)))
    return r


# --------------------------------------------------------------------------
# 外部模块清单（TSV/CSV）
# --------------------------------------------------------------------------

def _manifest_delimiter(path, first_line):
    low = path.lower()
    if low.endswith(".csv"):
        return ","
    if low.endswith(".tsv") or low.endswith(".tab"):
        return "\t"
    # 无扩展名：优先 tab，避免路径里的逗号干扰字段切分。
    return "\t" if "\t" in first_line else ","


def parse_external_manifest(path):
    """解析外部模块清单，返回 (format, header_present, rows[dict])."""
    if not os.path.isfile(path):
        die("external-manifest 不存在: %s" % path)
    try:
        raw = open(path, encoding="utf-8-sig", errors="replace").read()
    except OSError as exc:
        die("external-manifest 无法读取: %r" % exc)
    lines = [ln for ln in raw.splitlines()
             if ln.strip() and not ln.lstrip().startswith("#")]
    if not lines:
        die("external-manifest 为空: %s" % path)

    delim = _manifest_delimiter(path, lines[0])
    rows = list(csv.reader(lines, delimiter=delim))

    header = [c.strip().lower() for c in rows[0]]
    header_present = "module" in header
    if header_present:
        idx = {name: header.index(name) for name in EXTERNAL_COLUMNS if name in header}
        missing = [c for c in EXTERNAL_REQUIRED if c not in idx]
        if missing:
            die("external-manifest 缺少必填列 %s（表头: %s）" % (missing, header))
        data_rows = rows[1:]
    else:
        idx = {name: i for i, name in enumerate(EXTERNAL_COLUMNS)}
        data_rows = rows

    base = os.path.dirname(os.path.abspath(path))
    out = []
    seen = {}
    for lineno, row in enumerate(data_rows, start=1):
        if not any(c.strip() for c in row):
            continue
        rec = {}
        for name in EXTERNAL_COLUMNS:
            i = idx.get(name)
            rec[name] = row[i].strip() if (i is not None and i < len(row)) else ""
        if not rec["module"]:
            die("external-manifest 第 %d 行缺少 module" % lineno)
        name = module_name_from_entry(rec["module"])
        if name in seen:
            die("external-manifest 中 module 重复: %s（第 %d/%d 行）"
                % (name, seen[name], lineno))
        seen[name] = lineno
        rec["module"] = name
        for col in ("ko_path", "symvers_path", "build_dir"):
            if rec[col] and not os.path.isabs(rec[col]):
                rec[col] = os.path.join(base, rec[col])
            rec[col] = os.path.abspath(rec[col]) if rec[col] else ""
        if not re.fullmatch(r"[0-9a-f]{40}", rec["commit"]):
            die("external-manifest 第 %d 行 commit 不是 40 位小写 sha: %r（module=%s）"
                % (lineno, rec["commit"], rec["module"]))
        out.append(rec)
    if not out:
        die("external-manifest 无有效数据行: %s" % path)
    return ("tsv" if delim == "\t" else "csv"), header_present, out


def bind_external(rows, artifacts, tree_names):
    """对每条外部条目做存在性/重名/同批校验，返回收据条目列表。"""
    symvers_sha = artifacts["symvers"]["sha256"]
    entries = []
    for rec in rows:
        name = rec["module"]
        if name in tree_names:
            die("外部 module 与树内 modules.order 重名: %s（拒绝静默覆盖树内模块）"
                % name)
        ko = rec["ko_path"]
        if not ko:
            die("外部 module %s 缺少 ko_path" % name)
        if not os.path.isfile(ko):
            die("外部 module %s 的 ko 不存在: %s" % (name, ko))
        sv = rec["symvers_path"]
        if not sv:
            die("外部 module %s 缺少 symvers_path（无法证明与树内同批）" % name)
        if not os.path.isfile(sv):
            die("外部 module %s 的 symvers 不存在: %s" % (name, sv))
        sv_sha = sha256_file(sv)
        if sv_sha != symvers_sha:
            die("外部 module %s 的 symvers 非同一批次: %s != 收据树内 %s"
                % (name, sv_sha[:16], symvers_sha[:16]))
        entries.append({
            "module": name,
            "repo": rec["repo"],
            "commit": rec["commit"],
            "license": rec["license"] or "UNKNOWN",
            "batch": rec["batch"] or "",
            "build_dir": rec["build_dir"] or "",
            "ko": {
                "path": ko,
                "sha256": sha256_file(ko),
                "size": file_size(ko),
                "vermagic": vermagic_of(ko),
            },
            "symvers": {
                "path": sv,
                "sha256": sv_sha,
                "size": file_size(sv),
            },
        })
    entries.sort(key=lambda e: e["module"])
    return entries


def external_name_problems(tree_names, external_entries):
    """外部模块名与树内重名、或外部自身重复 -> 问题列表。"""
    probs = []
    seen = set()
    for e in external_entries:
        name = e.get("module", "")
        if name in tree_names:
            probs.append("EXT-NAME-COLLISION %s 与树内 modules.order 重名" % name)
        if name in seen:
            probs.append("EXT-DUP 外部 module 重复: %s" % name)
        seen.add(name)
    return probs


# --------------------------------------------------------------------------
# create / verify / paths
# --------------------------------------------------------------------------

def cmd_create(a):
    build_dir = os.path.abspath(a.build_dir)
    if not os.path.isdir(build_dir):
        die("build-dir 不存在: %s" % build_dir)
    modules_dir = os.path.abspath(a.modules_dir or build_dir)
    if not os.path.isdir(modules_dir):
        die("modules-dir 不存在: %s" % modules_dir)
    if not os.path.isfile(a.toolchain_lock):
        die("toolchain-lock 不存在: %s" % a.toolchain_lock)
    if not a.git_commit:
        die("必须提供 --git-commit（不得猜测构建来源）")

    artifacts = {}
    for key, rel in ARTIFACTS:
        p = os.path.join(build_dir, rel)
        if not os.path.isfile(p):
            die("缺少构建产物 %s: %s" % (key, p))
        artifacts[key] = {
            "rel": rel,
            "path": p,
            "sha256": sha256_file(p),
            "size": file_size(p),
        }

    order_entries, order_names = read_order(artifacts["modules_order"]["path"])
    mods = scan_modules(modules_dir)
    actual_names = sorted({m["name"] for m in mods})
    missing_in_dir = sorted(set(order_names) - set(actual_names))
    extra_in_dir = sorted(set(actual_names) - set(order_names))
    set_matches = (not missing_in_dir and not extra_in_dir
                   and len(order_entries) == len(mods))

    release, release_src, release_path = kernel_release_of(build_dir)

    external_entries = []
    manifest_meta = None
    if a.external_manifest:
        fmt, header_present, rows = parse_external_manifest(a.external_manifest)
        external_entries = bind_external(rows, artifacts,
                                         set(order_names) | set(actual_names))
        manifest_meta = {
            "path": os.path.abspath(a.external_manifest),
            "format": fmt,
            "header": header_present,
            "sha256": sha256_file(a.external_manifest),
            "size": file_size(a.external_manifest),
            "rows": len(rows),
        }

    vermagic_check = "OK"
    if external_entries and release == "UNKNOWN":
        vermagic_check = "UNKNOWN"
        warn("取不到树内 kernel_release（include/config/kernel.release 与 vmlinux 均不可用）："
             "外部 ko 的 vermagic 无法证明同批，收据记为 UNKNOWN——本次 create 判失败。")

    receipt = {
        "schema": SCHEMA,
        "generated": {
            "at": utcnow(),
            "command": a.generated_by or " ".join(shlex.quote(x) for x in sys.argv),
            "host": platform.node(),
            "python": platform.python_version(),
            "git_commit": a.git_commit,
            "toolchain_lock": {
                "path": os.path.abspath(a.toolchain_lock),
                "sha256": sha256_file(a.toolchain_lock),
                "size": file_size(a.toolchain_lock),
            },
        },
        "build": {"dir": build_dir},
        "artifacts": artifacts,
        "kernel": {
            "release": release,
            "source": release_src,
            "path": release_path,
            "vermagic_check": vermagic_check,
        },
        "modules": {
            "dir": modules_dir,
            "count": len(mods),
            "order_entries": len(order_entries),
            "order_names": order_names,
            "actual_names": actual_names,
            "missing_in_dir": missing_in_dir,
            "extra_in_dir": extra_in_dir,
            "set_matches_order": set_matches,
            "modules": mods,
        },
        "external": {
            "manifest": manifest_meta,
            "batch_symvers_sha256": artifacts["symvers"]["sha256"],
            "kernel_release": release,
            "vermagic_check": vermagic_check,
            "count": len(external_entries),
            "modules": external_entries,
        },
    }
    write_json(a.out, receipt)
    side = a.out + ".sha256"
    rsha = sha256_file(a.out)
    with open(side, "w", encoding="utf-8") as f:
        f.write("%s  %s\n" % (rsha, os.path.basename(a.out)))

    print("== build-receipt create (%s) ==" % SCHEMA)
    print("build_dir    : %s" % build_dir)
    print("modules_dir  : %s" % modules_dir)
    for key, _ in ARTIFACTS:
        rec = artifacts[key]
        print("  %-14s %12d  %s" % (key, rec["size"], rec["sha256"]))
    print("kernel_release: %s（来源 %s）" % (release, release_src))
    print("modules      : %d；modules.order 条目 %d；集合一致 %s"
          % (len(mods), len(order_entries), "YES" if set_matches else "NO"))
    if missing_in_dir:
        print("  order 有/.ko 缺 (%d): %s" % (len(missing_in_dir), missing_in_dir[:20]))
    if extra_in_dir:
        print("  .ko 有/order 缺 (%d): %s" % (len(extra_in_dir), extra_in_dir[:20]))
    if manifest_meta:
        print("external     : %d 个外部模块（清单 %s，%s，%d 行，sha256 %s）"
              % (len(external_entries), manifest_meta["path"], manifest_meta["format"],
                 manifest_meta["rows"], manifest_meta["sha256"][:16]))
        print("  batch symvers sha256: %s（须与树内 artifacts.symvers 一致）"
              % artifacts["symvers"]["sha256"])
        for e in external_entries:
            print("  EXT %-32s %s  %8d  vermagic=%s  %s@%s batch=%s license=%s"
                  % (e["module"], e["ko"]["sha256"][:16], e["ko"]["size"],
                     e["ko"]["vermagic"], e["repo"], e["commit"][:12],
                     e["batch"] or "-", e["license"]))
    print("receipt      : %s" % os.path.abspath(a.out))
    print("receipt_sha256: %s" % rsha)
    print("sidecar      : %s" % side)
    rc = 0
    if not set_matches:
        print("build-receipt: ERROR: 模块集合与 modules.order 不一致", file=sys.stderr)
        rc = 2
    if external_entries and release == "UNKNOWN":
        print("build-receipt: ERROR: kernel_release UNKNOWN，外部模块同批性无法证明"
              "（收据已写出但判定失败）", file=sys.stderr)
        rc = 2
    return rc


def verify_external(r, fails, tree_names):
    """校验 v2 收据的外部模块绑定；返回外部条目数。"""
    ext = r.get("external") or {}
    entries = ext.get("modules") or []
    kern = r.get("kernel") or {}
    release = kern.get("release") or "UNKNOWN"
    symvers_rec = (r.get("artifacts") or {}).get("symvers") or {}
    tree_symvers_sha = symvers_rec.get("sha256", "")

    if ext.get("count") != len(entries):
        fails.append("EXT-COUNT receipt.external.count=%r != modules=%d"
                     % (ext.get("count"), len(entries)))
    if ext.get("batch_symvers_sha256") != tree_symvers_sha:
        fails.append("EXT-BATCH receipt.external.batch_symvers_sha256=%r != "
                     "artifacts.symvers.sha256=%r"
                     % (ext.get("batch_symvers_sha256"), tree_symvers_sha))
    if entries and release == "UNKNOWN":
        fails.append("KERNEL-RELEASE UNKNOWN：无法证明外部 ko 与树内同批"
                     "（收据未记录 kernel_release）")
    elif entries and kern.get("vermagic_check", "OK") != "OK":
        fails.append("EXT-VERMAGIC 收据自身记录 vermagic_check=%r"
                     % kern.get("vermagic_check"))

    fails.extend(external_name_problems(tree_names, entries))

    ko_checked = 0
    sv_checked = 0
    for e in entries:
        name = e.get("module", "<unknown>")
        ko = e.get("ko") or {}
        p = ko.get("path", "")
        if not p or not os.path.isabs(p):
            fails.append("EXT-PATH %s ko.path 非绝对路径: %r" % (name, p))
        if not os.path.isfile(p):
            fails.append("EXT-MISSING %s 外部 ko 不存在: %s" % (name, p))
        else:
            ko_checked += 1
            h = sha256_file(p)
            s = file_size(p)
            if h != ko.get("sha256"):
                fails.append("EXT-SHA %s: receipt=%s actual=%s"
                             % (name, str(ko.get("sha256"))[:16], h[:16]))
            if s != ko.get("size"):
                fails.append("EXT-SIZE %s: receipt=%r actual=%d"
                             % (name, ko.get("size"), s))
            if release != "UNKNOWN":
                vm = vermagic_of(p)
                if not vermagic_matches(vm, release):
                    fails.append("EXT-VERMAGIC %s: ko=%r 树内kernel_release=%r"
                                 % (name, vm, release))

        sv = e.get("symvers") or {}
        sp = sv.get("path", "")
        if not sp or not os.path.isabs(sp):
            fails.append("EXT-PATH %s symvers.path 非绝对路径: %r" % (name, sp))
        if not os.path.isfile(sp):
            fails.append("EXT-MISSING %s 外部 symvers 不存在: %s" % (name, sp))
        else:
            sv_checked += 1
            sh = sha256_file(sp)
            if sh != sv.get("sha256"):
                fails.append("EXT-SYM-SHA %s: receipt=%s actual=%s"
                             % (name, str(sv.get("sha256"))[:16], sh[:16]))
            if tree_symvers_sha and sh != tree_symvers_sha:
                fails.append("EXT-BATCH %s symvers 与树内 artifacts.symvers 不同批"
                             "（%s != %s）" % (name, sh[:16], tree_symvers_sha[:16]))

    man = ext.get("manifest") or {}
    if man.get("path"):
        if os.path.isfile(man["path"]):
            if sha256_file(man["path"]) != man.get("sha256"):
                fails.append("EXT-MANIFEST-SHA 清单文件已变化: %s" % man["path"])
        else:
            print("external : 清单文件不在场（%s），仅按收据条目校验" % man["path"])

    print("external : %d 个条目；ko 校验 %d；symvers 校验 %d；kernel_release=%s"
          % (len(entries), ko_checked, sv_checked, release))
    return len(entries)


def cmd_verify(a):
    r = load_receipt(a.receipt)
    fails = []
    build_dir = os.path.abspath(r["build"]["dir"])

    for key, _ in ARTIFACTS:
        rec = r["artifacts"].get(key)
        if not rec:
            fails.append("RECEIPT 缺少产物条目: %s" % key)
            continue
        p = rec.get("path", "")
        if not os.path.isfile(p):
            fails.append("MISSING %s: %s" % (key, p))
            continue
        # 批次一致性：产物必须位于收据声明的 build-dir 内。
        ap = os.path.abspath(p)
        if os.path.commonpath([ap, build_dir]) != build_dir:
            fails.append("BATCH %s 不在 build-dir (%s) 内: %s" % (key, build_dir, ap))
        h = sha256_file(p)
        s = file_size(p)
        if h != rec["sha256"]:
            fails.append("SHA256 %s: receipt=%s actual=%s"
                         % (key, rec["sha256"][:16], h[:16]))
        if s != rec["size"]:
            fails.append("SIZE %s: receipt=%d actual=%d" % (key, rec["size"], s))

    tl = r["generated"]["toolchain_lock"]
    if not os.path.isfile(tl["path"]):
        fails.append("MISSING toolchain-lock: %s" % tl["path"])
    elif sha256_file(tl["path"]) != tl["sha256"]:
        fails.append("SHA256 toolchain-lock: %s" % tl["path"])

    mdir = os.path.abspath(a.modules_dir or r["modules"]["dir"])
    if not os.path.isdir(mdir):
        fails.append("MISSING modules-dir: %s" % mdir)
        actual = {}
        mods = []
    else:
        mods = scan_modules(mdir)
        actual = {m["rel"]: m for m in mods}

    rec_by_rel = {m["rel"]: m for m in r["modules"].get("modules", [])}
    missing = sorted(set(rec_by_rel) - set(actual))
    extra = sorted(set(actual) - set(rec_by_rel))
    n_sha = 0
    for rel in sorted(set(rec_by_rel) & set(actual)):
        r0 = rec_by_rel[rel]
        m = actual[rel]
        if m["sha256"] != r0["sha256"]:
            n_sha += 1
            if n_sha <= 10:
                fails.append("MOD-SHA %s: receipt=%s actual=%s"
                             % (rel, r0["sha256"][:16], m["sha256"][:16]))
        if m["size"] != r0["size"]:
            fails.append("MOD-SIZE %s: receipt=%d actual=%d"
                         % (rel, r0["size"], m["size"]))
    if n_sha > 10:
        fails.append("MOD-SHA 还有 %d 个不一致（仅列前 10）" % (n_sha - 10))
    if missing:
        fails.append("MOD-MISSING %d: %s" % (len(missing), missing[:10]))
    if extra:
        fails.append("MOD-EXTRA %d: %s" % (len(extra), extra[:10]))

    # modules.order（收据内已校验哈希）与实际 .ko 集合必须一致。
    order_path = r["artifacts"]["modules_order"]["path"]
    tree_names = set(r["modules"].get("order_names") or [])
    if os.path.isfile(order_path):
        _, order_names = read_order(order_path)
        tree_names |= set(order_names)
        actual_names = sorted({m["name"] for m in mods})
        if order_names != actual_names:
            only_order = sorted(set(order_names) - set(actual_names))
            only_actual = sorted(set(actual_names) - set(order_names))
            fails.append("ORDER-SET 不一致: order-only=%s actual-only=%s"
                         % (only_order[:10], only_actual[:10]))
    if r["modules"].get("set_matches_order") is not True:
        fails.append("RECEIPT 自身 set_matches_order != true")

    # kernel_release 自洽（v2）：收据有值时可从 build-dir 复算，二者必须一致。
    if r.get("schema") == SCHEMA_V2:
        krec = r.get("kernel") or {}
        krel = krec.get("release") or "UNKNOWN"
        if krel != "UNKNOWN":
            actual_rel, _, _ = kernel_release_of(build_dir)
            if actual_rel != "UNKNOWN" and actual_rel != krel:
                fails.append("KERNEL-RELEASE 收据=%r 实测=%r" % (krel, actual_rel))

    ext_count = 0
    if r.get("schema") == SCHEMA_V2:
        ext_count = verify_external(r, fails, tree_names)
    else:
        print("external : 无（schema %s，向后兼容：v1 不绑定外部模块）"
              % r.get("schema"))

    hist = []
    if a.compare_modules:
        cdir = os.path.abspath(a.compare_modules)
        if not os.path.isdir(cdir):
            fails.append("MISSING compare-modules: %s" % cdir)
        else:
            hist = scan_modules(cdir)
            overlap = sorted({m["name"] for m in hist} & {m["name"] for m in mods})
            print("== 历史模块对照（HISTORICAL-ONLY，不计入候选集合）==")
            print("compare_modules: %s；%d 个 .ko" % (cdir, len(hist)))
            print("与候选同名的历史模块 %d: %s" % (len(overlap), overlap[:20]))
            for m in hist[:200]:
                print("  HISTORICAL-ONLY %s %s" % (m["rel"], m["sha256"][:16]))
            if len(hist) > 200:
                print("  ...（其余 %d 个省略）" % (len(hist) - 200))
            print("说明：上述记录只用于对照；候选集合仍仅来自收据绑定的模块目录。")

    print("== build-receipt verify (%s) ==" % r.get("schema"))
    print("receipt : %s" % os.path.abspath(a.receipt))
    print("build   : %s" % build_dir)
    print("modules : %s（%d 个 .ko）" % (mdir, len(mods)))
    print("artifacts checked: %d；module hashes checked: %d；external: %d"
          % (len(ARTIFACTS), len(set(rec_by_rel) & set(actual)), ext_count))
    if fails:
        for f in fails:
            print("FAIL %s" % f, file=sys.stderr)
        print("VERIFY FAILED: %d 项" % len(fails), file=sys.stderr)
        return 2
    print("VERIFY OK")
    return 0


def cmd_paths(a):
    r = load_receipt(a.receipt)
    ext_entries = []
    krel = "UNKNOWN"
    if r.get("schema") == SCHEMA_V2:
        ext_entries = (r.get("external") or {}).get("modules") or []
        krel = (r.get("kernel") or {}).get("release") or "UNKNOWN"
    out = {
        "BUILD_DIR": r["build"]["dir"],
        "VMLINUX": r["artifacts"]["vmlinux"]["path"],
        "IMAGE": r["artifacts"]["image"]["path"],
        "SYSTEM_MAP": r["artifacts"]["system_map"]["path"],
        "SYMVERS": r["artifacts"]["symvers"]["path"],
        "CONFIG": r["artifacts"]["config"]["path"],
        "MODULES_ORDER": r["artifacts"]["modules_order"]["path"],
        "MODULES_DIR": r["modules"]["dir"],
        "KERNEL_RELEASE": krel,
        "EXTERNAL_COUNT": str(len(ext_entries)),
        "EXTERNAL_KO_PATHS": " ".join(e.get("ko", {}).get("path", "")
                                      for e in ext_entries),
    }
    for k, v in out.items():
        print("%s=%s" % (k, shlex.quote(v)))
    return 0


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)

    c = sub.add_parser("create", help="从一次构建生成收据")
    c.add_argument("--build-dir", required=True)
    c.add_argument("--modules-dir", default=None,
                   help="实际候选模块目录（默认同 build-dir）")
    c.add_argument("--out", required=True)
    c.add_argument("--git-commit", required=True)
    c.add_argument("--toolchain-lock", required=True)
    c.add_argument("--external-manifest", default=None,
                   help="外部模块清单（TSV/CSV；列 module,repo,commit,ko_path,"
                        "symvers_path?,build_dir?,batch?,license?）")
    c.add_argument("--generated-by", default=None)
    c.set_defaults(func=cmd_create)

    v = sub.add_parser("verify", help="校验收据与目录内容")
    v.add_argument("--receipt", required=True)
    v.add_argument("--modules-dir", default=None)
    v.add_argument("--compare-modules", default=None,
                   help="历史模块目录：只输出 HISTORICAL-ONLY 对照，不进入候选集合")
    v.set_defaults(func=cmd_verify)

    p = sub.add_parser("paths", help="打印 shell 赋值（供 eval）")
    p.add_argument("--receipt", required=True)
    p.set_defaults(func=cmd_paths)

    a = ap.parse_args(argv)
    return a.func(a)


if __name__ == "__main__":
    sys.exit(main())
