#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Flyme 12.7 运行时设备树的结构断言（不做逐字节比对）。

用法: check-runtime-dtb.py <runtime.dtb> [--expect-bytes N] [--quiet]

断言项（任一失败即退出码 1）:
  a) FDT magic = 0xd00dfeed
  b) 根节点 model 含 "Pineapple"
  c) 根节点 compatible 含 "qcom,pineapple"
  d) 根节点 qcom,msm-id 第二元素 = 0x20000（SoC stepping v2）
  e) 根节点 meizu,board-id 存在且第一元素 = 0x0
  f) 无重复 phandle 值，且 phandle 引用的目标节点存在（对已知的原厂基线豁免）
  g) 魅族板级专属节点存在（M2461 显示/调试/编解码）

另外打印节点数、属性数、__symbols__ 标签数、phandle 范围与 DTB 字节数/sha256，
供人工比对（这些数值随 dtc 版本与注释无关，只随 DTS 内容变化）。

为什么不再逐字节比对：12.7 的运行时树由「基础树 + 板级 overlay」在 CI 用内核 dtc 重编，
dtc 版本差异会改变字符串表布局（12.6 基线 899,323 B 就是特定 dtc 的产物）。结构断言
不依赖字节布局，跨 dtc 版本稳定。12.6 的逐字节 job 仍然保留，是回归项，不是本脚本职责。
"""
import hashlib
import os
import struct
import sys

MAGIC = b"\xd0\x0d\xfe\xed"

# FDT token
FDT_BEGIN_NODE = 1
FDT_END_NODE = 2
FDT_PROP = 3
FDT_NOP = 4
FDT_END = 9

# 12.6/12.7 原厂树自带的 152 处「悬空」引用基线。这些是启发式扫描的假阳性
# （thermal-sensors 第二 cell 是传感器 id、pinctrl-names 被当作 phandle 列表等）。
# 实测 12.6 DTS 与 12.7 重建树都是 152 处，且集合逐条相同 —— 数量不增加即认为
# 没有引入新的坏引用。详见 dt/12.7/DIFF-12.6-12.7.md 3.3 节。
KNOWN_DANGLING_BASELINE = 152


class Node:
    __slots__ = ("name", "props", "children", "parent")

    def __init__(self, name, parent=None):
        self.name = name
        self.props = []          # [(name, bytes)]
        self.children = []
        self.parent = parent

    def prop(self, name):
        for k, v in self.props:
            if k == name:
                return v
        return None

    def child(self, name):
        for c in self.children:
            if c.name == name:
                return c
        return None

    def path(self):
        if self.parent is None:
            return "/"
        chain, n = [], self
        while n.parent is not None:
            chain.append(n.name)
            n = n.parent
        return "/" + "/".join(reversed(chain))

    def walk(self):
        yield self
        for c in self.children:
            for x in c.walk():
                yield x


class Fdt:
    def __init__(self, blob):
        if blob[:4] != MAGIC:
            raise ValueError("bad FDT magic %r" % blob[:4])
        (self.totalsize, off_struct, off_strings, off_rsvmap, self.version,
         self.last_comp, self.boot_cpu, size_strings, size_struct) = \
            struct.unpack_from(">9I", blob, 4)
        if self.totalsize != len(blob):
            raise ValueError("header totalsize %d != file size %d"
                             % (self.totalsize, len(blob)))
        strings = blob[off_strings:off_strings + size_strings]
        struct_blk = blob[off_struct:off_struct + size_struct]
        self.root = self._parse(struct_blk, strings)

    @staticmethod
    def _name(strings, off):
        end = strings.find(b"\0", off)
        return strings[off:end].decode("utf-8", "replace")

    def _parse(self, buf, strings):
        pos = 0
        root = None
        stack = []
        while pos < len(buf):
            tok = struct.unpack_from(">I", buf, pos)[0]
            pos += 4
            if tok == FDT_BEGIN_NODE:
                end = buf.find(b"\0", pos)
                name = buf[pos:end].decode("utf-8", "replace")
                pos = (end + 4) & ~3
                node = Node(name, stack[-1] if stack else None)
                if stack:
                    stack[-1].children.append(node)
                else:
                    root = node
                stack.append(node)
            elif tok == FDT_END_NODE:
                stack.pop()
            elif tok == FDT_PROP:
                plen, nameoff = struct.unpack_from(">II", buf, pos)
                pos += 8
                val = buf[pos:pos + plen]
                pos = (pos + plen + 3) & ~3
                stack[-1].props.append((self._name(strings, nameoff), val))
            elif tok == FDT_NOP:
                continue
            elif tok == FDT_END:
                break
            else:
                raise ValueError("unknown FDT token %d at %d" % (tok, pos - 4))
        if root is None:
            raise ValueError("no root node")
        return root


def cells(val):
    if not val or len(val) % 4:
        return []
    return list(struct.unpack(">%dI" % (len(val) // 4), val))


class Checker:
    COLOR = sys.stdout.isatty() and not os.environ.get("NO_COLOR")

    @classmethod
    def _c(cls, code, text):
        return "\033[%sm%s\033[0m" % (code, text) if cls.COLOR else text

    def __init__(self):
        self.failures = []

    def check(self, ok, label, detail=""):
        suffix = (" — " + detail) if detail else ""
        if ok:
            print("  " + self._c("32", "PASS") + "  " + label + suffix)
        else:
            print("  " + self._c("31", "FAIL") + "  " + label + suffix)
            self.failures.append(label)
        return ok

    def info(self, label, detail=""):
        print("  ----  " + label + ((" — " + detail) if detail else ""))


# 引用型属性：值是 phandle 列表（可能夹带额外 cell，故只做宽松校验）
PHANDLE_PROPS = (
    "phandle", "linux,phandle", "interrupt-parent", "interrupts-extended",
    "clocks", "assigned-clocks", "resets", "power-domains", "interconnects",
    "io-channels", "mboxes", "iommus", "dmas", "memory-region", "asoc-codec",
    "thermal-sensors", "nvmem-cells", "sound-dai", "gpio", "gpios",
)
PHANDLE_PREFIX = ("pinctrl-",)
PHANDLE_SUFFIX = ("-supply", "-handle", "-gpio", "-gpios")


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2
    path = argv[1]
    expect_bytes = None
    quiet = "--quiet" in argv
    if "--expect-bytes" in argv:
        expect_bytes = int(argv[argv.index("--expect-bytes") + 1])

    blob = open(path, "rb").read()
    sha = hashlib.sha256(blob).hexdigest()
    print("检查: %s" % path)
    print("  字节: %d   sha256: %s" % (len(blob), sha))

    c = Checker()

    # (a) magic
    if not c.check(blob[:4] == MAGIC, "FDT magic = d00dfeed",
                   blob[:4].hex() if blob[:4] != MAGIC else ""):
        return 1

    fdt = Fdt(blob)
    root = fdt.root
    c.check(fdt.version in (16, 17), "FDT version %d (16/17)" % fdt.version)

    # (b) model
    model = (root.prop("model") or b"").decode("utf-8", "replace").rstrip("\0")
    c.check("Pineapple" in model, "根 model 含 Pineapple", model)

    # (c) compatible
    compat = [s.decode("utf-8", "replace")
              for s in (root.prop("compatible") or b"\0").split(b"\0") if s]
    c.check("qcom,pineapple" in compat, "根 compatible 含 qcom,pineapple",
            " ".join(compat))

    # (d) qcom,msm-id 第二元素
    msm = cells(root.prop("qcom,msm-id") or b"")
    c.check(len(msm) >= 2 and msm[1] == 0x20000,
            "qcom,msm-id 第二元素 = 0x20000 (stepping v2)",
            " ".join("0x%x" % x for x in msm))

    # (e) meizu,board-id
    bid = cells(root.prop("meizu,board-id") or b"")
    c.check(bool(bid) and bid[0] == 0x0,
            "meizu,board-id 存在且首元素 = 0x0",
            " ".join("0x%x" % x for x in bid))

    # (g) 魅族板级节点
    soc = root.child("soc")
    mdss = soc.child("qcom,mdss_mdp@ae00000") if soc is not None else None
    for label, ok in (
        ("/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_meizu_amoled_m2461_cmd",
         mdss is not None and mdss.child("qcom,mdss_dsi_meizu_amoled_m2461_cmd") is not None),
        ("/soc/meizu,debug-vendor-hooks",
         soc is not None and soc.child("meizu,debug-vendor-hooks") is not None),
        ("/soc/qcom,meizu-stub-codec",
         soc is not None and soc.child("qcom,meizu-stub-codec") is not None),
    ):
        c.check(ok, "节点存在 " + label)

    # (f) phandle 唯一性与引用可解析性
    phmap = {}
    dup = []
    for n in root.walk():
        pv = n.prop("phandle")
        if pv is None:
            continue
        if len(pv) != 4:
            dup.append((n.path(), "phandle 长度 %d" % len(pv)))
            continue
        v = struct.unpack(">I", pv)[0]
        if v in phmap:
            dup.append((n.path(), "与 %s 重复 (0x%x)" % (phmap[v], v)))
        phmap[v] = n.path()
    c.check(not dup, "无重复 phandle 值", "%d 个 phandle" % len(phmap) if not dup
            else "; ".join("%s: %s" % d for d in dup[:5]))

    valid = set(phmap)
    dangling = []
    for n in root.walk():
        for pname, pval in n.props:
            if pname in ("phandle", "linux,phandle"):
                continue
            if not (pname in PHANDLE_PROPS
                    or pname.startswith(PHANDLE_PREFIX)
                    or pname.endswith(PHANDLE_SUFFIX)):
                continue
            for v in cells(pval):
                if v and v not in valid:
                    dangling.append((n.path(), pname, v))
    # 原厂基线允许存在的假阳性
    if len(dangling) <= KNOWN_DANGLING_BASELINE:
        c.info("phandle 引用悬空 %d 处（原厂基线 %d，未增加）"
               % (len(dangling), KNOWN_DANGLING_BASELINE))
    else:
        c.check(False, "phandle 引用悬空不超过原厂基线",
                "%d > %d，样例 %s" % (len(dangling), KNOWN_DANGLING_BASELINE,
                                      dangling[:5]))

    # 结构性统计（人工比对用）
    nodes = list(root.walk())
    props = sum(len(n.props) for n in nodes)
    syms = root.child("__symbols__")
    n_sym = len(syms.props) if syms is not None else 0
    c.info("节点数", str(len(nodes)))
    c.info("属性数", str(props))
    c.info("__symbols__ 标签数", str(n_sym))
    c.info("phandle 范围",
           "0x%x..0x%x" % (min(phmap), max(phmap)) if phmap else "无")
    c.info("根子节点", " ".join(ch.name for ch in root.children))

    if expect_bytes is not None:
        # 仅作为提示，不作为失败条件（dtc 版本会改变字节数）
        c.info("期望字节（提示）", "%d，实际 %d，差 %+d"
               % (expect_bytes, len(blob), len(blob) - expect_bytes))

    print()
    if c.failures:
        print(Checker._c("31", "结构断言失败 %d 项" % len(c.failures)))
        for f in c.failures:
            print("::error::12.7 运行时设备树断言失败: %s" % f)
        return 1
    print(Checker._c("32", "全部结构断言通过"))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
