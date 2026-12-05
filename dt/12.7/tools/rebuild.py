#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Flyme 12.7 运行时设备树的重建工具（纯 python，不依赖 dtc/fdtoverlay）。

    python3 rebuild.py split   <vendor_boot-dtb>            # 拆成 FDT#1 / FDT#2
    python3 rebuild.py extract <dtbo.img> [--out DIR]       # 提取 M2461 (board-id 0x0) overlay
    python3 rebuild.py merge   <base.dtb> <overlay.dtb>     # fdtoverlay 语义合并
    python3 rebuild.py dts     <merged.dtb> [out.dts] [--provenance]  # 反编译成 DTS（dtc 风格）
    python3 rebuild.py all     <vendor_boot-dtb> <dtbo.img> # 全流程，输出到 dt/12.7/

本目录的模块分工：
    dtlib.py    FDT 二进制解析 + 节点模型 + 值格式化
    merge.py    fdtoverlay/libufdt 语义（__fixups__ / __local_fixups__ / phandle 平移）
    dtsout.py   dtc 1.7.0 `-O dts` 风格渲染
    fdtwrite.py FDT 序列化（用于自检与产物尺寸预估）

为什么合并要自己实现：本机没有 dtc，而 AOSP 的 fdtoverlay 也不在路径上；而且我们
需要**可审计**地复现 libufdt 的每一步（尤其是 __local_fixups__ 的 384 个偏移与
phandle 平移 delta = max(base phandle)），所以才写成 python。

重建结果与 dt/12.7/m2461-flyme12.7-v2.dts 的对应关系由 `all` 子命令保证；产物落盘后
用 dt/12.7/check-runtime-dtb.py 做结构断言、dt/12.7/verify-artifacts.py 做字节断言。
"""
import hashlib
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import dtsout
import dtlib
import fdtwrite
import merge

HERE = os.path.dirname(os.path.abspath(__file__))
DT127 = os.path.dirname(HERE)          # dt/12.7

# dtbo.img 最后一条 entry 之后的 padding 不计入 total；这里用 header 的 total 校验。
DTBO_MAGIC = 0xD7B7AB1E

M2461_NAMES = {
    0: "b1-v1", 1: "b1-v2", 2: "b1.1-v1", 3: "b1.1-v2",
    4: "b2-v1", 5: "b2-v2", 6: "b2.1-v1", 7: "b2.1-v2",
    8: "b3-v1", 9: "b3-v2", 10: "b3.1-v1", 11: "b3.1-v2",
    12: "mp-v1", 13: "mp-v2", 14: "npi-v1", 15: "npi-v2",
}


def sha256(blob):
    return hashlib.sha256(blob).hexdigest()


# ---------------------------------------------------------------- split
def cmd_split(path, outdir=DT127):
    blob = open(path, "rb").read()
    pos, parts = 0, []
    while pos < len(blob):
        if blob[pos:pos + 4] != b"\xd0\x0d\xfe\xed":
            raise SystemExit("偏移 %d 处不是 FDT magic" % pos)
        total = struct.unpack_from(">I", blob, pos + 4)[0]
        parts.append((pos, blob[pos:pos + total]))
        pos += total
    if pos != len(blob):
        raise SystemExit("尾部有 %d 字节残留" % (len(blob) - pos))
    names = ["base-fdt1-pineapple.dtb", "base-fdt2-pineapple-v2.dtb"]
    for i, (off, raw) in enumerate(parts):
        fdt = dtlib.Fdt(raw)
        model = fdt.root.prop("model").decode().rstrip("\0")
        dest = os.path.join(outdir, names[i])
        with open(dest, "wb") as fh:
            fh.write(raw)
        print("#%d @%d  %d B  sha256 %s" % (i + 1, off, len(raw), sha256(raw)))
        print("      model = %r" % model)
        print("      -> %s" % dest)
    return parts


# -------------------------------------------------------------- extract
def cmd_extract(dtbo_img, outdir=DT127, keep_all=False):
    blob = open(dtbo_img, "rb").read()
    magic, total, hsz, esz, cnt, entoff, page, ver = struct.unpack_from(">8I", blob, 0)
    if magic != DTBO_MAGIC:
        raise SystemExit("dtbo magic 0x%08x != 0x%08x（不是 dtbo.img？）" % (magic, DTBO_MAGIC))
    print("dtbo header: total %d hsz %d esz %d cnt %d entoff %d page %d ver %d"
          % (total, hsz, esz, cnt, entoff, page, ver))
    rows = []
    for i in range(cnt):
        size, off, _id, _rev = struct.unpack_from(">4I", blob, entoff + i * esz)
        raw = blob[off:off + size]
        fdt = dtlib.Fdt(raw)
        root = fdt.root
        bid = struct.unpack(">%dI" % (len(root.prop("meizu,board-id")) // 4),
                            root.prop("meizu,board-id"))
        msm_raw = root.prop("qcom,msm-id") or b""
        msm = struct.unpack(">%dI" % (len(msm_raw) // 4), msm_raw) if msm_raw else ()
        model = root.prop("model").decode().rstrip("\0")
        frags = sum(1 for c in root.children if c.name.startswith("fragment@"))
        if bid[0] == 0 or keep_all:
            name = "overlay-m2461-%s.dtb" % M2461_NAMES.get(
                i, "idx%02d" % i) if bid[0] == 0 else "overlay-other-idx%02d.dtb" % i
            with open(os.path.join(outdir, name), "wb") as fh:
                fh.write(raw)
        else:
            name = None
        rows.append((i, name, len(raw), sha256(raw), bid, msm, frags, model))
        print("%2d %-28s %8d %s bid=%s msm=%s frag=%d %s"
              % (i, name or "-", len(raw), sha256(raw)[:16],
                 tuple(hex(x) for x in bid), tuple(hex(x) for x in msm), frags, model))
    picked = [r for r in rows if r[1]]
    print("提取 M2461 overlay: %d 条，共 %d B" % (len(picked), sum(r[2] for r in picked)))
    return rows


# ---------------------------------------------------------------- merge
def cmd_merge(base_path, ov_path, out_path=None):
    base = dtlib.Fdt(open(base_path, "rb").read())
    ov = dtlib.Fdt(open(ov_path, "rb").read())
    stats, missing = merge.apply_overlay(base, ov)
    blob = fdtwrite.serialize(base.root)
    if out_path:
        with open(out_path, "wb") as fh:
            fh.write(blob)
    print("merge stats: %s" % stats)
    if missing:
        print("::warning::缺失符号路径 %d 条: %s" % (len(missing), missing[:5]))
    print("merged: %d B  sha256 %s" % (len(blob), sha256(blob)))
    return base, blob


# ------------------------------------------------------------------ dts
def cmd_dts(dtb_path, out_path=None, provenance=False):
    fdt = dtlib.Fdt(open(dtb_path, "rb").read())
    body = dtsout.render_body(fdt.root)
    if provenance:
        from provenance import HEADER, ROOTNOTE, TRAILER
        text = ("/dts-v1/;\n\n" + HEADER + "\n\n" + ROOTNOTE + "\n\n/ {\n"
                + body + "\n};\n\n" + TRAILER + "\n")
    else:
        text = "/dts-v1/;\n\n/ {\n" + body + "\n};\n"
    if out_path:
        with open(out_path, "w", encoding="utf-8", newline="\n") as fh:
            fh.write(text)
        print("-> %s  %d B / %d 行" % (out_path, len(text.encode()), text.count("\n")))
    return text


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2
    cmd = argv[1]
    args = argv[2:]
    if cmd == "split":
        cmd_split(args[0], args[1] if len(args) > 1 else DT127)
    elif cmd == "extract":
        cmd_extract(args[0], args[1] if len(args) > 1 else DT127)
    elif cmd == "merge":
        cmd_merge(args[0], args[1], args[2] if len(args) > 2 else None)
    elif cmd == "dts":
        rest = [a for a in args if not a.startswith("--")]
        cmd_dts(rest[0], rest[1] if len(rest) > 1 else None,
                provenance="--provenance" in args)
    elif cmd == "all":
        vb, dtbo = args[0], args[1]
        outdir = args[2] if len(args) > 2 else DT127
        cmd_split(vb, outdir)
        cmd_extract(dtbo, outdir)
        # 不把合并后的 .dtb 写进仓库：DTB 由 CI 用内核 dtc 编译，这里只报尺寸/哈希。
        cmd_merge(os.path.join(outdir, "base-fdt2-pineapple-v2.dtb"),
                  os.path.join(outdir, "overlay-m2461-mp-v2.dtb"))
        print("下一步：dt/12.7/m2461-flyme12.7-v2.dts 由 `dts` 子命令 + provenance "
              "注释头生成（见 DIFF-12.6-12.7.md §6）")
    else:
        print(__doc__)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
