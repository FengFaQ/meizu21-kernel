#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""校验 dt/12.7/ 下从原厂镜像提取的二进制产物未被改动。

用法: verify-artifacts.py [目录，默认 dt/12.7]

这些文件（基础树两块 FDT、16 条 M2461 overlay）是从 Flyme 12.7 的 vendor_boot.img
与 dtbo.img 中按偏移切出来的只读切片，属于「不可再生的输入」，因此这里做的是**逐字节**
校验（尺寸 + sha256），与运行时树 DTS 的结构断言（check-runtime-dtb.py）互补：

  - 提取产物  → 逐字节（本脚本）      因为它们是原始字节，任何改动都是错误
  - 重建 DTS  → 结构断言（另一脚本）  因为 dtc 版本会改变编译后的字节布局

MANIFEST.tsv 的列：
  index  file  bytes  sha256  meizu,board-id  qcom,msm-id  fragments  model
`index` 为 `SRC`（vendor_boot 的原始 dtb 段）、`BASE-1`/`BASE-2`（拆出的两块基础树）
或数字（dtbo.img 的 entry 序号）。以 # 开头的行为注释。
"""
import hashlib
import os
import sys


def main(argv):
    root = argv[1] if len(argv) > 1 else "dt/12.7"
    manifest = os.path.join(root, "MANIFEST.tsv")
    if not os.path.isfile(manifest):
        print("::error::找不到 %s" % manifest)
        return 2

    checked = ok = 0
    failures = []
    with open(manifest, encoding="utf-8") as fh:
        for lineno, raw in enumerate(fh, 1):
            line = raw.rstrip("\n")
            if not line.strip() or line.lstrip().startswith("#"):
                continue
            cols = line.split("\t")
            if len(cols) < 4:
                failures.append("MANIFEST.tsv:%d 列数不足" % lineno)
                continue
            _index, name, size_s, sha = cols[0], cols[1], cols[2], cols[3]
            if _index == "index" and name == "file":
                continue  # 表头行
            if not size_s.isdigit():
                failures.append("MANIFEST.tsv:%d bytes 列不是整数: %r"
                                % (lineno, size_s))
                continue
            path = os.path.join(root, name)
            checked += 1
            if not os.path.isfile(path):
                failures.append("%s: 文件缺失" % name)
                continue
            blob = open(path, "rb").read()
            want_size = int(size_s)
            got_sha = hashlib.sha256(blob).hexdigest()
            if len(blob) != want_size:
                failures.append("%s: 尺寸 %d != %d" % (name, len(blob), want_size))
            elif got_sha != sha:
                failures.append("%s: sha256 %s != %s" % (name, got_sha, sha))
            else:
                ok += 1
                print("  OK    %-28s %9d  %s" % (name, len(blob), got_sha[:16] + "…"))

    print()
    print("提取产物校验: %d/%d 通过（清单 %s）" % (ok, checked, manifest))
    if failures:
        for f in failures:
            print("::error::提取产物校验失败: %s" % f)
        return 1
    print("全部提取产物与清单一致")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
