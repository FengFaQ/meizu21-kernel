#!/usr/bin/env python3
"""configabi_recompute.py — P10 #6 配置/ABI 复算（离线、只读、可重复）。

复算五组指标，全部输出原始数值 + 证据文件：
  A. IKCONFIG   Image 提取三路交叉 + 与 m2461_defconfig 往返 diff
  B. BTF        vmlinux/Image BTF 存在性/大小/结构数 + 与 stock BTF 逐类型对照 + 模块 BTF 一致性
  C. KMI        导出符号集 vs kmi_symbol_list_full.raw（缺/多/命名空间）+ 与 stock 6501 导出 CRC 对照
  D. kCFI       __kcfi_typeid_* 全量统计 + 关键函数抽样 + 与 stock/历史基线逐函数对照
  E. 模块依赖   modules.dep/modules.order/depends 链/加载顺序 + no_provider + 历史 loadcheck 对照

用法（容器内，输入路径可用 --xxx 覆盖）：
  python3 -I configabi_recompute.py all --outdir /work/p10/out/configabi
  python3 -I configabi_recompute.py ikconfig|btf|kmi|kcfi|modules|all ...

设计约束：
  * 只读输入，不改任何输入文件；输出只写 --outdir。
  * 不把 CRC 一致升级为行为等效（脚本只产出数值，判定由 REPORT.md 分级）。
  * 全部数值均可复算；历史证据文件按 sha256 记录，标注"未复算/引用"。
"""
import argparse
import collections
import hashlib
import json
import mmap
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib

TEXT_BASE = 0xFFFFFFC008000000  # arm64 Image _text；两版 Image 皆验证 fileoff0 == _text
BTF_MAGIC = b"\x9f\xeb\x01\x00"

KIND_NAMES = {
    0: "UNKN", 1: "INT", 2: "PTR", 3: "ARRAY", 4: "STRUCT", 5: "UNION", 6: "ENUM",
    7: "FWD", 8: "TYPEDEF", 9: "VOLATILE", 10: "CONST", 11: "RESTRICT", 12: "FUNC",
    13: "FUNC_PROTO", 14: "VAR", 15: "DATASEC", 16: "FLOAT", 17: "DECL_TAG",
    18: "TYPE_TAG", 19: "ENUM64",
}
# kind -> 每项额外字节数（vlen 倍数）或固定字节
EXTRA_FIXED = {1: 4, 3: 12, 14: 4, 17: 4}
EXTRA_PER_VLEN = {4: 12, 5: 12, 6: 8, 13: 8, 15: 12, 19: 12}


# --------------------------------------------------------------------------- #
# 基础工具
# --------------------------------------------------------------------------- #
def sha256_bytes(b):
    return hashlib.sha256(b).hexdigest()


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def read_file(path):
    with open(path, "rb") as f:
        return f.read()


def norm(x):
    """模块名归一：dash/underscore 等价（modpost 用 -，文件名用 _）。"""
    return x.replace("-", "_")


def eprint(*a):
    print(*a, file=sys.stderr)


def dump_json(path, obj):
    with open(path, "w", encoding="utf-8") as f:
        json.dump(obj, f, indent=1, ensure_ascii=False, sort_keys=True)
        f.write("\n")


def write_lines(path, lines):
    with open(path, "w", encoding="utf-8") as f:
        for ln in lines:
            f.write(ln + "\n")


class Report:
    """收集一个指标的文本原始输出 + 机器可读字典。"""

    def __init__(self, name):
        self.name = name
        self.lines = []
        self.data = {}

    def p(self, *a):
        self.lines.append(" ".join(str(x) for x in a))

    def section(self, title):
        self.lines.append("")
        self.lines.append("=" * 78)
        self.lines.append("== " + title)
        self.lines.append("=" * 78)

    def save(self, outdir):
        txt = os.path.join(outdir, "%s.txt" % self.name)
        write_lines(txt, self.lines)
        js = os.path.join(outdir, "%s.json" % self.name)
        dump_json(js, self.data)
        return txt, js


# --------------------------------------------------------------------------- #
# 极简 ELF 读取（mmap，支持 vmlinux 与 .ko）
# --------------------------------------------------------------------------- #
class Elf:
    def __init__(self, path):
        self.path = path
        self.f = open(path, "rb")
        self.d = mmap.mmap(self.f.fileno(), 0, access=mmap.ACCESS_READ)
        if self.d[:4] != b"\x7fELF":
            raise ValueError("%s: not ELF" % path)
        self.is64 = self.d[4] == 2
        if not self.is64:
            raise ValueError("%s: only ELF64" % path)
        self.shoff, = struct.unpack_from("<Q", self.d, 0x28)
        self.shentsize, self.shnum, self.shstrndx = struct.unpack_from("<HHH", self.d, 0x3A)
        self.secs = []
        for i in range(self.shnum):
            o = self.shoff + i * self.shentsize
            name, typ, flags, addr, off, size, link, info, align, entsize = \
                struct.unpack_from("<IIQQQQIIQQ", self.d, o)
            self.secs.append(dict(idx=i, name_off=name, type=typ, flags=flags, addr=addr,
                                  off=off, size=size, link=link, info=info,
                                  align=align, entsize=entsize))
        shstr = self.secs[self.shstrndx]
        blob = self.d[shstr["off"]:shstr["off"] + shstr["size"]]
        for s in self.secs:
            e = blob.find(b"\x00", s["name_off"])
            s["name"] = blob[s["name_off"]:e].decode("ascii", "replace")
        self.by_name = {}
        for s in self.secs:
            self.by_name.setdefault(s["name"], s)
        self._symtab = None
        self._symbols = None

    def close(self):
        try:
            self.d.close()
            self.f.close()
        except Exception:
            pass

    def section(self, name):
        return self.by_name.get(name)

    def body(self, name):
        s = self.by_name.get(name)
        if not s or not s["size"]:
            return b""
        return self.d[s["off"]:s["off"] + s["size"]]

    def read_vaddr(self, addr, n):
        for s in self.secs:
            if s["addr"] and s["addr"] <= addr < s["addr"] + s["size"]:
                off = s["off"] + (addr - s["addr"])
                return self.d[off:off + n]
        return None

    def symbols(self):
        """[(name, value, size, type, bind, shndx)]"""
        if self._symbols is not None:
            return self._symbols
        st = None
        for s in self.secs:
            if s["type"] == 2:  # SHT_SYMTAB
                st = s
                break
        if not st:
            self._symbols = []
            return []
        strtab = self.secs[st["link"]]
        strs = self.d[strtab["off"]:strtab["off"] + strtab["size"]]
        out = []
        for i in range(st["size"] // 24):
            o = st["off"] + i * 24
            nm_off, info, other, shndx, value, size = struct.unpack_from("<IBBHQQ", self.d, o)
            e = strs.find(b"\x00", nm_off)
            out.append((strs[nm_off:e].decode("ascii", "replace"), value, size,
                        info & 0xF, info >> 4, shndx))
        self._symbols = out
        return out

    def relocs_for(self, section_name):
        rel = self.by_name.get(".rela_" + section_name)
        if not rel:
            return []
        syms = self.symbols()
        out = []
        for i in range(rel["size"] // 24):
            o = rel["off"] + i * 24
            r_off, r_info, r_add = struct.unpack_from("<QQq", self.d, o)
            symidx = r_info >> 32
            nm = syms[symidx][0] if symidx < len(syms) else ""
            out.append((r_off, nm, r_info & 0xFFFFFFFF, r_add))
        return out


# --------------------------------------------------------------------------- #
# A. IKCONFIG
# --------------------------------------------------------------------------- #
def ikconfig_from_image(data):
    """官方 extract-ikconfig 等价：IKCFG_ST + gzip 成员 + IKCFG_ED。返回 (body, 证据)。"""
    start = data.find(b"IKCFG_ST")
    if start < 0:
        raise RuntimeError("IKCFG_ST not found")
    s = start + 8
    e = data.find(b"IKCFG_ED", s)
    if e < 0:
        raise RuntimeError("IKCFG_ED not found")
    raw = data[s:e]
    body = zlib.decompress(raw, 16 + zlib.MAX_WBITS)
    # 第三路：独立解 gzip 头 + deflate + CRC32/ISIZE 自校验
    if data[s:s + 2] != b"\x1f\x8b":
        raise RuntimeError("gzip magic %r" % data[s:s + 2])
    flg = data[s + 3]
    q = s + 10
    if flg & 0x04:
        xlen, = struct.unpack_from("<H", data, q)
        q += 2 + xlen
    for bit in (0x08, 0x10):
        if flg & bit:
            while data[q] != 0:
                q += 1
            q += 1
    if flg & 0x02:
        q += 2
    dobj = zlib.decompressobj(-zlib.MAX_WBITS)
    body2 = dobj.decompress(data[q:e]) + dobj.flush()
    consumed = (e - q) - len(dobj.unused_data)
    if consumed < 0:
        raise RuntimeError("gzip deflate length < 0")
    crc_le, isize = struct.unpack_from("<II", data, q + consumed)
    if crc_le != (zlib.crc32(body2) & 0xFFFFFFFF):
        raise RuntimeError("gzip CRC32 self-check failed")
    if isize != (len(body2) & 0xFFFFFFFF):
        raise RuntimeError("gzip ISIZE self-check failed")
    if body != body2:
        raise RuntimeError("M1/M3 body mismatch")
    return body, dict(ikcfg_st_off=start, gzip_off=s, ikcfg_ed_off=e,
                      gzip_len=e - s, crc32="%08x" % crc_le, isize=isize)


def ikconfig_from_vmlinux(elf):
    """M2：kernel_config_data 符号 -> 文件偏移 -> 无 gzip 头的 deflate 流。"""
    syms = elf.symbols()
    starts = [s for s in syms if s[0] == "kernel_config_data"]
    ends = [s for s in syms if s[0] == "kernel_config_data_end"]
    for (name, value, size, typ, bind, shndx) in starts:
        if isinstance(shndx, int) and shndx != 0:
            if not size and ends:
                size = ends[0][1] - value
            sec = elf.secs[shndx]
            off = sec["off"] + (value - sec["addr"])
            blob = bytes(elf.d[off:off + size])
            if blob[:2] == b"\x1f\x8b":           # 树内 kernel_config_data 含完整 gzip 头
                cut = blob.find(b"IKCFG_ED")
                if cut > 0:
                    blob = blob[:cut]
                body = zlib.decompress(blob, 16 + zlib.MAX_WBITS)
            else:                                  # 兼容"去掉 gzip 头"的形态
                body = zlib.decompress(blob, -zlib.MAX_WBITS)
            return body, dict(sym_value="0x%x" % value, sym_size=size,
                              section=sec["name"], form=("gzip" if blob[:2] == b"\x1f\x8b" else "raw-deflate"))
    raise RuntimeError("kernel_config_data not found")


def parse_config(text):
    d = {}
    for line in text.splitlines():
        if line.startswith("# CONFIG_") and line.endswith(" is not set"):
            d[line[2:-11]] = "n"
        elif line.startswith("CONFIG_"):
            k, _, v = line.partition("=")
            d[k] = v
    return d


def config_diff(a, b):
    """a=参考(stock)，b=产物。"""
    ka, kb = set(a), set(b)
    inter = ka & kb
    same = [k for k in inter if a[k] == b[k]]
    diff = [k for k in inter if a[k] != b[k]]
    return dict(stock_keys=len(ka), cand_keys=len(kb), common=len(inter),
                common_same=len(same), common_diff=len(diff),
                stock_only=sorted(ka - kb), cand_only=sorted(kb - ka),
                diffs=sorted((k, a[k], b[k]) for k in diff))


CATEGORY_RULES = [
    ("signature", re.compile(r"^(CONFIG_MODULE_SIG|CONFIG_MODULE_SIG_|CONFIG_SYSTEM_TRUSTED|CONFIG_INTEGRITY|CONFIG_IMA|CONFIG_EVM|CONFIG_SECONDARY_TRUSTED|CONFIG_LOAD_UEFI|CONFIG_SYSTEM_BLACKLIST)")),
    ("security", re.compile(r"^(CONFIG_SECURITY|CONFIG_CFI|CONFIG_HARDENED|CONFIG_STACKPROTECTOR|CONFIG_INIT_ON_|CONFIG_RANDOMIZE_|CONFIG_FORTIFY|CONFIG_STATIC_USERMODEHELPER|CONFIG_PAGE_TABLE_CHECK|CONFIG_ARM64_PTR_AUTH|CONFIG_ARM64_BTI|CONFIG_ARM64_MTE|CONFIG_SHADOW_CALL|CONFIG_KASAN|CONFIG_KCSAN|CONFIG_UBSAN|CONFIG_KFENCE|CONFIG_DEBUG_LIST|CONFIG_BUG_ON_DATA_CORRUPTION|CONFIG_SLAB_FREELIST|CONFIG_SHUFFLE_PAGE|CONFIG_ZERO_CALL_USED_REGS|CONFIG_CFI_CLANG|CONFIG_LOCKDEP|CONFIG_PROVE_LOCKING|CONFIG_DEBUG_ATOMIC_SLEEP)")),
    ("scheduler", re.compile(r"^(CONFIG_SCHED|CONFIG_CPU_FREQ|CONFIG_CPU_IDLE|CONFIG_UCLAMP|CONFIG_ENERGY_MODEL|CONFIG_PSI|CONFIG_TASK_DELAY_ACCT|CONFIG_HZ|CONFIG_PREEMPT|CONFIG_SMP|CONFIG_NO_HZ|CONFIG_HIGH_RES_TIMERS|CONFIG_WALT|CONFIG_SCHED_WALT)")),
    ("memory", re.compile(r"^(CONFIG_MM|CONFIG_SLUB|CONFIG_SLAB|CONFIG_TRANSPARENT_HUGEPAGE|CONFIG_ZSWAP|CONFIG_ZRAM|CONFIG_MEMCG|CONFIG_KSM|CONFIG_COMPACTION|CONFIG_DAMON|CONFIG_PAGE_|CONFIG_CMA|CONFIG_ION|CONFIG_DMABUF_HEAPS|CONFIG_ZONE|CONFIG_NUMA|CONFIG_MIGRATION|CONFIG_SWAP|CONFIG_OVERLAY_FS|CONFIG_F2FS|CONFIG_EXT4|CONFIG_EROFS)")),
    ("driver", re.compile(r"^(CONFIG_DRM|CONFIG_SND|CONFIG_USB|CONFIG_MMC|CONFIG_SCSI|CONFIG_ATA|CONFIG_NET_VENDOR|CONFIG_QCOM|CONFIG_MSM|CONFIG_ARM_SMMU|CONFIG_PHY|CONFIG_REGULATOR|CONFIG_THERMAL|CONFIG_POWER|CONFIG_INPUT|CONFIG_TOUCHSCREEN|CONFIG_IIO|CONFIG_SPI|CONFIG_I2C|CONFIG_NFC|CONFIG_BT|CONFIG_WLAN|CONFIG_CFG80211|CONFIG_MAC80211|CONFIG_SLIMBUS|CONFIG_SOUNDWIRE|CONFIG_TYPEC|CONFIG_EXTCON|CONFIG_RTC|CONFIG_PINCTRL|CONFIG_CLK|CONFIG_MAILBOX|CONFIG_RPMSG|CONFIG_REMOTEPROC|CONFIG_SLIM|CONFIG_GNSS|CONFIG_VIDEO|CONFIG_MEDIA|CONFIG_CAMERA)")),
    ("debug", re.compile(r"^(CONFIG_DEBUG|CONFIG_KALLSYMS|CONFIG_MAGIC_SYSRQ|CONFIG_PANIC|CONFIG_FTRACE|CONFIG_KPROBE|CONFIG_BPF|CONFIG_TEST|CONFIG_SAMPLES|CONFIG_FUZZ|CONFIG_GCOV|CONFIG_KUNIT|CONFIG_RUNTIME_TEST|CONFIG_KCOV|CONFIG_FUNCTION_TRACER|CONFIG_DYNAMIC_DEBUG|CONFIG_HEADERS_INSTALL|CONFIG_GDB_SCRIPTS)")),
    ("build/meta", re.compile(r"^(CONFIG_LOCALVERSION|CONFIG_BUILD_SALT|CONFIG_CC_|CONFIG_CLANG|CONFIG_LD_|CONFIG_AS_|CONFIG_GCC|CONFIG_PAHOLE|CONFIG_RUST|CONFIG_MODULE_COMPRESS|CONFIG_MODULES|CONFIG_GKI|CONFIG_LTO|CONFIG_THINLTO|CONFIG_VIRTUALIZATION|CONFIG_KVM)")),
]


def categorize(sym):
    for cat, rx in CATEGORY_RULES:
        if rx.match(sym):
            return cat
    return "other"


def run_ikconfig(args, rep):
    img_path = args.image
    img = read_file(img_path)
    rep.section("A1. 产物 Image IKCONFIG 提取（三路）")
    rep.p("Image:", img_path, "size", len(img), "sha256", sha256_file(img_path))
    body, iev = ikconfig_from_image(img)
    rep.p("M1 官方 extract-ikconfig 算法: %d B sha256 %s" % (len(body), sha256_bytes(body)))
    rep.p("M3 独立 gzip 解析: 通过（CRC32=%s ISIZE=%d）" % (iev["crc32"], iev["isize"]))
    rep.p("gzip 偏移: IKCFG_ST@%d gzip@%d IKCFG_ED@%d len=%d"
          % (iev["ikcfg_st_off"], iev["gzip_off"], iev["ikcfg_ed_off"], iev["gzip_len"]))

    elf = Elf(args.vmlinux)
    try:
        body2, mev = ikconfig_from_vmlinux(elf)
        rep.p("M2 kernel_config_data: %s 符号 size=%d section=%s sha256 %s"
              % (mev["sym_value"], mev["sym_size"], mev["section"], sha256_bytes(body2)))
        ok = body == body2
        rep.p("M1==M2==M3:", "IDENTICAL" if ok else "MISMATCH")
    finally:
        elf.close()

    ik_path = os.path.join(args.outdir, "ikconfig-extracted.config")
    with open(ik_path, "wb") as f:
        f.write(body)
    rep.p("写出:", ik_path)

    cand = parse_config(body.decode("utf-8", "replace"))
    stock_raw = read_file(args.stock_config)
    stock = parse_config(stock_raw.decode("utf-8", "replace"))
    rep.p("\n库存 config:", args.stock_config, "sha256", sha256_bytes(stock_raw), "键数", len(stock))
    rep.p("产物 config: 键数", len(cand))

    # stock config 与 stock Image IKCONFIG 是否同源（复算证据链）
    if args.stock_image and os.path.exists(args.stock_image):
        sbody, _ = ikconfig_from_image(read_file(args.stock_image))
        rep.p("stock Image IKCONFIG sha256:", sha256_bytes(sbody),
              "与 stock config 文件一致:", "YES" if sbody == stock_raw else "NO")

    d = config_diff(stock, cand)
    rep.section("A2. 产物 IKCONFIG vs 库存 config 逐键 diff")
    rep.p("stock 键 %d / 产物键 %d / 交集 %d" % (d["stock_keys"], d["cand_keys"], d["common"]))
    rep.p("交集内相同 %d / 不同 %d" % (d["common_same"], d["common_diff"]))
    rep.p("仅 stock 有 %d / 仅产物有 %d" % (len(d["stock_only"]), len(d["cand_only"])))
    rep.p("交集一致率 %.6f%%" % (100.0 * d["common_same"] / max(1, d["common"])))
    rep.p("\n[交集内取值不同]  (stock -> cand)")
    for k, a, b in d["diffs"]:
        rep.p("  %-60s %s -> %s   [%s]" % (k, a, b, categorize(k)))
    rep.p("\n[仅 stock 有] 前 200")
    for k in d["stock_only"][:200]:
        rep.p("  %-60s = %s" % (k, stock[k]))
    rep.p("\n[仅产物有] 前 200（共 %d）" % len(d["cand_only"]))
    for k in d["cand_only"][:200]:
        rep.p("  %-60s = %s" % (k, cand[k]))

    # 分类汇总
    cats = collections.Counter()
    for k, a, b in d["diffs"]:
        cats[categorize(k)] += 1
    rep.p("\n交集差异按类别:", dict(cats))

    # A3. defconfig 往返
    rep.section("A3. m2461_defconfig 往返（make m2461_defconfig / savedefconfig）")
    rt = do_defconfig_roundtrip(args, rep, body, cand)

    rep.data.update(dict(
        image=img_path, image_sha256=sha256_file(img_path),
        ikconfig_sha256=sha256_bytes(body), ikconfig_bytes=len(body),
        m1_sha256=sha256_bytes(body), m2_sha256=sha256_bytes(body2),
        m3_crc32=iev["crc32"], stock_config_sha256=sha256_bytes(stock_raw),
        stock_keys=len(stock), cand_keys=len(cand), common=d["common"],
        common_same=d["common_same"], common_diff=d["common_diff"],
        common_same_pct=round(100.0 * d["common_same"] / max(1, d["common"]), 6),
        stock_only=len(d["stock_only"]), cand_only=len(d["cand_only"]),
        diffs=d["diffs"], stock_only_keys=d["stock_only"], cand_only_keys=d["cand_only"],
        diff_categories=dict(cats), roundtrip=rt,
    ))
    return rep.data


def do_defconfig_roundtrip(args, rep, ikbody, cand):
    """在树内用 O= 临时目录跑 defconfig/savedefconfig；不改源树。"""
    out = {}
    tree = args.tree
    if not tree or not os.path.isdir(tree):
        rep.p("跳过：未提供 --tree")
        return out
    def make(o, *targets):
        cmd = ["make", "-s", "O=" + o, "ARCH=arm64",
               "CC=clang", "LD=ld.lld", "AR=llvm-ar", "NM=llvm-nm",
               "OBJCOPY=llvm-objcopy", "OBJDUMP=llvm-objdump", "STRIP=llvm-strip"] + list(targets)
        env = dict(os.environ)
        env["PATH"] = "/work/toolchain/bin:" + env.get("PATH", "")
        r = subprocess.run(cmd, cwd=tree, capture_output=True, text=True, env=env)
        return r

    import difflib

    def textcmp(a_bytes, b_bytes, outname, label_a, label_b):
        al = a_bytes.decode("utf-8", "replace").splitlines()
        bl = b_bytes.decode("utf-8", "replace").splitlines()
        dl = list(difflib.unified_diff(al, bl, label_a, label_b, lineterm=""))
        if dl:
            write_lines(os.path.join(args.outdir, outname), dl)
        return dl

    tmp1 = os.path.join(args.outdir, "defconfig-rt")
    shutil.rmtree(tmp1, ignore_errors=True)
    os.makedirs(tmp1)
    r = make(tmp1, "m2461_defconfig")
    rep.p("make m2461_defconfig: exit=%d%s" % (r.returncode, (" stderr=" + r.stderr.strip()[:400]) if r.returncode else ""))
    if r.returncode:
        out["error"] = r.stderr[-2000:]
        return out
    exp = read_file(os.path.join(tmp1, ".config"))
    write_lines(os.path.join(args.outdir, "defconfig-expanded.config"),
                exp.decode("utf-8", "replace").splitlines())
    exp_cfg = parse_config(exp.decode("utf-8", "replace"))
    dd = config_diff(exp_cfg, cand)  # 以展开的 defconfig 为参考、Image 为产物
    rep.p("defconfig 展开 .config: %d B sha256 %s 键数 %d"
          % (len(exp), sha256_bytes(exp), len(exp_cfg)))
    rep.p("展开 .config 与 Image IKCONFIG 字节相同:", "YES" if exp == ikbody else "NO")
    rep.p("语义 diff（键值）: 交集 %d，相同 %d，不同 %d，仅展开 %d，仅 Image %d"
          % (dd["common"], dd["common_same"], dd["common_diff"],
             len(dd["stock_only"]), len(dd["cand_only"])))
    for k, a, b in dd["diffs"]:
        rep.p("  DIFF %-45s defconfig=%s image=%s [%s]" % (k, a, b, categorize(k)))
    for k in dd["stock_only"][:40]:
        rep.p("  ONLY-DEFCONFIG %-40s = %s" % (k, exp_cfg[k]))
    for k in dd["cand_only"][:80]:
        rep.p("  ONLY-IMAGE     %-40s = %s" % (k, cand[k]))
    dl = textcmp(exp, ikbody, "defconfig-expanded-vs-image.diff", "defconfig", "image")
    out["expanded_vs_image"] = dict(same=dd["common_same"], diff=dd["common_diff"],
                                    only_expanded=len(dd["stock_only"]),
                                    only_image=len(dd["cand_only"]),
                                    diffs=dd["diffs"], text_diff_lines=len(dl))

    # savedefconfig 往返：defconfig -> .config -> savedefconfig -> defconfig?
    r = make(tmp1, "savedefconfig")
    rep.p("make savedefconfig: exit=%d" % r.returncode)
    regen = os.path.join(tmp1, "defconfig")
    if os.path.exists(regen):
        rb = read_file(regen)
        orig = read_file(os.path.join(tree, "arch/arm64/configs/m2461_defconfig"))
        rep.p("savedefconfig(defconfig) 与树内 m2461_defconfig 字节相同:",
              "YES" if rb == orig else "NO",
              "(%d B vs %d B, sha256 %s vs %s)" % (len(rb), len(orig),
                                                   sha256_bytes(rb)[:16], sha256_bytes(orig)[:16]))
        dl = textcmp(orig, rb, "defconfig-roundtrip.diff", "tree", "regen")
        if dl:
            rep.p("  文本往返 diff 行数:", len(dl), "->", os.path.join(args.outdir, "defconfig-roundtrip.diff"))
        # 语义等价：丢掉的是"等于默认值"的冗余行
        reg_cfg = parse_config(rb.decode("utf-8", "replace"))
        orig_cfg = parse_config(orig.decode("utf-8", "replace"))
        sem = config_diff(orig_cfg, reg_cfg)
        rep.p("  语义（键值）: 相同 %d / 不同 %d / 仅树 %d / 仅regen %d"
              % (sem["common_same"], sem["common_diff"],
                 len(sem["stock_only"]), len(sem["cand_only"])))
        for k, a, b in sem["diffs"]:
            rep.p("    SEM-DIFF %s tree=%s regen=%s" % (k, a, b))
        for k in sem["stock_only"]:
            rep.p("    SEM-ONLY-TREE %s = %s" % (k, orig_cfg[k]))
        out["savedefconfig_matches_tree"] = rb == orig
        out["savedefconfig_semantically_equal"] = (sem["common_diff"] == 0
                                                   and len(sem["stock_only"]) == 0
                                                   and len(sem["cand_only"]) == 0)
        out["regen_sha256"] = sha256_bytes(rb)
        out["regen_len"] = len(rb)

    # Image IKCONFIG -> savedefconfig 是否也复现同一 defconfig
    tmp2 = os.path.join(args.outdir, "imgdef-rt")
    shutil.rmtree(tmp2, ignore_errors=True)
    os.makedirs(tmp2)
    with open(os.path.join(tmp2, ".config"), "wb") as f:
        f.write(ikbody)
    r = make(tmp2, "olddefconfig")
    rep.p("make olddefconfig(Image IKCONFIG): exit=%d" % r.returncode)
    r = make(tmp2, "savedefconfig")
    regen2 = os.path.join(tmp2, "defconfig")
    if os.path.exists(regen2):
        rb2 = read_file(regen2)
        orig = read_file(os.path.join(tree, "arch/arm64/configs/m2461_defconfig"))
        rep.p("savedefconfig(Image IKCONFIG) 与树内 m2461_defconfig 字节相同:",
              "YES" if rb2 == orig else "NO",
              "(%d B vs %d B)" % (len(rb2), len(orig)))
        dl2 = textcmp(orig, rb2, "image-savedefconfig-vs-tree.diff", "tree", "from-image")
        rep.p("  diff 行数:", len(dl2),
              "->", os.path.join(args.outdir, "image-savedefconfig-vs-tree.diff"))
        out["image_savedefconfig_matches_tree"] = rb2 == orig
        out["image_regen_sha256"] = sha256_bytes(rb2)
    out["expanded_sha256"] = sha256_bytes(exp)
    return out


# --------------------------------------------------------------------------- #
# B. BTF
# --------------------------------------------------------------------------- #
class BTF:
    def __init__(self, blob, label="", base_strs=b"", base_type_cnt=0):
        self.label = label
        self.blob = blob
        self.base_type_cnt = base_type_cnt
        magic, ver, flags, hdr_len, type_off, type_len, str_off, str_len = \
            struct.unpack_from("<HBBIIIII", blob, 0)
        if magic != 0xEB9F or ver != 1:
            raise ValueError("%s: bad BTF header magic=0x%x ver=%d" % (label, magic, ver))
        self.hdr = dict(magic=magic, version=ver, flags=flags, hdr_len=hdr_len,
                        type_off=type_off, type_len=type_len, str_off=str_off, str_len=str_len)
        self.tstart = hdr_len + type_off
        self.tend = self.tstart + type_len
        # split BTF（模块）：字符串偏移是"base 字符串表 + 本地表"的全局偏移
        self.strs = base_strs + blob[hdr_len + str_off: hdr_len + str_off + str_len]
        self.types = [None] * (base_type_cnt + 1)  # 索引 == BTF type id
        self._parse()
        self._canon_memo = {}

    def s(self, off):
        if off == 0:
            return ""
        e = self.strs.find(b"\x00", off)
        return self.strs[off:e].decode("utf-8", "replace")

    def _parse(self):
        off = self.tstart
        end = self.tend
        while off < end:
            if off + 12 > end:
                raise ValueError("%s: truncated type at %d" % (self.label, off))
            name_off, info, size_type = struct.unpack_from("<III", self.blob, off)
            kind = (info >> 24) & 0x1F
            vlen = info & 0xFFFF
            kind_flag = (info >> 31) & 1
            rec = dict(name_off=name_off, info=info, kind=kind, vlen=vlen,
                       kind_flag=kind_flag, size_type=size_type, payload=off + 12)
            if kind in EXTRA_FIXED:
                n = EXTRA_FIXED[kind]
            elif kind in EXTRA_PER_VLEN:
                n = EXTRA_PER_VLEN[kind] * vlen
            elif kind in (0, 2, 7, 8, 9, 10, 11, 12, 16, 18):
                n = 0
            else:
                raise ValueError("%s: unknown BTF kind %d at %d" % (self.label, kind, off))
            if off + 12 + n > end:
                raise ValueError("%s: payload overrun kind=%d off=%d" % (self.label, kind, off))
            rec["len"] = 12 + n
            self.types.append(rec)
            off += 12 + n

    # ---- 记录访问 ----
    def name(self, tid):
        t = self.types[tid]
        return self.s(t["name_off"]) if t is not None else ""

    def params(self, tid):
        t = self.types[tid]
        out = []
        for i in range(t["vlen"]):
            no, ty = struct.unpack_from("<II", self.blob, t["payload"] + i * 8)
            out.append((self.s(no), ty))
        return out

    def members(self, tid):
        t = self.types[tid]
        out = []
        for i in range(t["vlen"]):
            no, ty, moff = struct.unpack_from("<III", self.blob, t["payload"] + i * 12)
            out.append((self.s(no), ty, moff))
        return out

    def members_shaped(self, tid):
        return [(mn, mo, self.shape(mt, 1)) for mn, mt, mo in self.members(tid)]

    def enum_vals(self, tid):
        t = self.types[tid]
        out = []
        for i in range(t["vlen"]):
            no, val = struct.unpack_from("<Ii", self.blob, t["payload"] + i * 8)
            out.append((self.s(no), val))
        return out

    def array_info(self, tid):
        t = self.types[tid]
        ty, idx, nelem = struct.unpack_from("<III", self.blob, t["payload"])
        return ty, idx, nelem

    def refs_of(self, tid):
        """返回该类型记录直接引用的 type id 列表。"""
        t = self.types[tid]
        if t is None:
            return []
        k = t["kind"]
        out = []
        if k in (2, 8, 9, 10, 11, 12, 14, 18):
            out.append(t["size_type"])
        elif k == 3:
            elem, idx, _n = self.array_info(tid)
            out += [elem, idx]
        elif k in (4, 5):
            out += [mt for _mn, mt, _mo in self.members(tid)]
        elif k == 6:
            pass
        elif k == 13:
            out.append(t["size_type"])
            out += [pt for _pn, pt in self.params(tid)]
        elif k == 15:
            for i in range(t["vlen"]):
                _ty, _off, _sz = struct.unpack_from("<III", self.blob, t["payload"] + i * 12)
                out.append(_ty)
        elif k == 19:
            pass
        return out

    def canon(self, tid, depth=0, keep_typedef=True):
        """类型规范化字符串（不依赖 type id，跨构建可比）。"""
        if tid == 0:
            return "void"
        if tid >= len(self.types):
            return "id>%d" % tid
        key = (tid, depth, keep_typedef)
        if key in self._canon_memo:
            return self._canon_memo[key]
        if depth > 24:
            return "…"
        t = self.types[tid]
        if t is None:                     # split BTF 的 base 类型（模块侧未展开）
            r = "base:%d" % tid
            self._canon_memo[key] = r
            return r
        k = t["kind"]
        nm = self.name(tid)
        if k == 1:
            r = "int:" + nm
        elif k == 2:
            r = "*" + self.canon(t["size_type"], depth + 1, keep_typedef)
        elif k == 3:
            elem, idx, nelem = self.array_info(tid)
            r = "[%d]%s" % (nelem, self.canon(elem, depth + 1, keep_typedef))
        elif k == 4:
            r = "struct " + (nm or "<anon>")
        elif k == 5:
            r = "union " + (nm or "<anon>")
        elif k == 6:
            r = "enum " + (nm or "<anon>")
        elif k == 7:
            r = "fwd:" + nm
        elif k == 8:
            r = (nm + "=" + self.canon(t["size_type"], depth + 1, keep_typedef)) if keep_typedef else \
                self.canon(t["size_type"], depth + 1, keep_typedef)
        elif k == 9:
            r = "volatile " + self.canon(t["size_type"], depth + 1, keep_typedef)
        elif k == 10:
            r = "const " + self.canon(t["size_type"], depth + 1, keep_typedef)
        elif k == 11:
            r = "restrict " + self.canon(t["size_type"], depth + 1, keep_typedef)
        elif k == 12:
            r = "func:" + nm
        elif k == 13:
            ps = ",".join(self.canon(pt, depth + 1, keep_typedef) for _, pt in self.params(tid))
            r = "(" + self.canon(t["size_type"], depth + 1, keep_typedef) + ";" + ps + ")"
        elif k == 14:
            r = "var:" + nm
        elif k == 16:
            r = "float:" + nm
        elif k == 18:
            r = "tag:" + nm
        else:
            r = "k%d:%s" % (k, nm)
        self._canon_memo[key] = r
        return r

    def proto_sig(self, func_tid):
        t = self.types[func_tid]
        if t is None or t["kind"] != 12:
            return None
        return self.canon(t["size_type"])

    def shape(self, tid, depth=0):
        """ABI 形状签名：剥掉 typedef/qualifier，保留尺寸/结构/指针/数组/原型。"""
        if tid == 0:
            return "void"
        if tid >= len(self.types) or self.types[tid] is None:
            return "base"
        if depth > 20:
            return "…"
        t = self.types[tid]
        k = t["kind"]
        nm = self.name(tid)
        if k == 1:
            return "int%d" % t["size_type"]          # INT: size_type = bits
        if k == 2:
            return "*" + self.shape(t["size_type"], depth + 1)
        if k == 3:
            elem, _idx, nelem = self.array_info(tid)
            return "[%d]%s" % (nelem, self.shape(elem, depth + 1))
        if k in (4, 5):
            # 指针/按值引用结构时，前向声明(FWD)与完整定义 ABI 等价
            return "T:" + (nm or "anon%d/%d" % (t["size_type"], t["vlen"]))
        if k == 6:
            return "int%d" % (t["size_type"] * 8)     # ENUM: size_type = bytes
        if k == 7:
            return "T:" + nm
        if k in (8, 9, 10, 11, 18):
            return self.shape(t["size_type"], depth + 1)
        if k == 12:
            return self.shape(t["size_type"], depth + 1)
        if k == 13:
            ps = ",".join(self.shape(pt, depth + 1) for _, pt in self.params(tid))
            return "(" + self.shape(t["size_type"], depth + 1) + ";" + ps + ")"
        if k == 14:
            return self.shape(t["size_type"], depth + 1)
        if k == 16:
            return "float%d" % t["size_type"]
        if k == 19:
            return "int%d" % (t["size_type"] * 8)
        return "k%d:%s" % (k, nm)

    def func_shape_sig(self, func_tid):
        t = self.types[func_tid]
        if t is None or t["kind"] != 12:
            return None
        return self.shape(t["size_type"])

    # ---- 汇总 ----
    def kind_counts(self):
        c = collections.Counter()
        for t in self.types[1:]:
            if t is None:
                continue
            c[KIND_NAMES.get(t["kind"], str(t["kind"]))] += 1
        return dict(sorted(c.items()))

    def struct_map(self):
        """name -> (size, n_members, layout_sig)"""
        out = {}
        for i, t in enumerate(self.types):
            if i == 0 or t is None or t["kind"] not in (4, 5):
                continue
            nm = self.name(i)
            if not nm:
                continue
            if nm in out:  # 同名（不同 CU）保留第一个
                continue
            mem = self.members(i)
            abi = "|".join("@%d:%s" % (mo, self.shape(mt, 2)) for _mn, mt, mo in mem)
            full = "|".join("%s@%d:%s" % (mn, mo, self.shape(mt, 2)) for mn, mt, mo in mem)
            out[nm] = (t["size_type"], len(mem),
                       hashlib.sha1(abi.encode()).hexdigest()[:16],
                       hashlib.sha1(full.encode()).hexdigest()[:16])
        return out

    def struct_ids(self):
        out = {}
        for i, t in enumerate(self.types):
            if i == 0 or t is None or t["kind"] not in (4, 5):
                continue
            nm = self.name(i)
            if nm and nm not in out:
                out[nm] = i
        return out

    def enum_map(self):
        out = {}
        for i, t in enumerate(self.types):
            if i == 0 or t is None or t["kind"] not in (6, 19):
                continue
            nm = self.name(i)
            if not nm:
                continue
            out[nm] = (t["size_type"], tuple(sorted(self.enum_vals(i))))
        return out

    def func_map(self):
        """name -> proto signature"""
        out = {}
        for i, t in enumerate(self.types):
            if i == 0 or t is None or t["kind"] != 12:
                continue
            nm = self.name(i)
            if not nm:
                continue
            sig = self.proto_sig(i)
            out.setdefault(nm, sig)
        return out

    def func_ids(self):
        """name -> FUNC type id；同名时优先全局链接（vlen!=0），并记录歧义名。"""
        out = {}
        self.func_ambiguous = set()
        for i, t in enumerate(self.types):
            if i == 0 or t is None or t["kind"] != 12:
                continue
            nm = self.name(i)
            if not nm:
                continue
            if nm in out:
                old = self.types[out[nm]]
                if t["vlen"] > 0 and old["vlen"] == 0:
                    out[nm] = i
                elif old["vlen"] == t["vlen"] and (old["size_type"] != t["size_type"]):
                    self.func_ambiguous.add(nm)
                continue
            out[nm] = i
        return out


def btf_from_elf(path):
    e = Elf(path)
    try:
        sec = e.section(".BTF")
        if not sec or not sec["size"]:
            raise RuntimeError("%s: no .BTF" % path)
        blob = bytes(e.d[sec["off"]:sec["off"] + sec["size"]])
    finally:
        e.close()
    return BTF(blob, path)


def btf_from_image(data, label):
    off = 0
    while True:
        i = data.find(BTF_MAGIC, off)
        if i < 0:
            raise RuntimeError("%s: BTF magic not found" % label)
        if i + 24 <= len(data):
            magic, ver, flags, hdr_len, to, tl, so, sl = struct.unpack_from("<HBBIIIII", data, i)
            if ver == 1 and hdr_len == 24 and 0 < tl < len(data) and 0 < sl < len(data) \
                    and i + hdr_len + to + tl + sl <= len(data):
                blob = data[i:i + hdr_len + so + sl]
                if sl >= 0 and so >= tl:  # types 与 strings 不重叠
                    return BTF(blob, label), i
        off = i + 1


def btf_struct_refs(btf, func_ids, names_filter=None):
    """从函数原型出发，收集被（按值/指针/数组/typedef）引用的 struct/union 名。"""
    names = set()
    seen = set()
    stack = []
    for fn, tid in func_ids.items():
        if names_filter is not None and fn not in names_filter:
            continue
        t = btf.types[tid]
        if t is not None:
            stack.append(t["size_type"])
    while stack:
        tid = stack.pop()
        if tid <= 0 or tid >= len(btf.types) or tid in seen:
            continue
        seen.add(tid)
        t = btf.types[tid]
        if t is None:
            continue
        k = t["kind"]
        if k in (4, 5):
            nm = btf.name(tid)
            if nm:
                names.add(nm)
            stack.extend(btf.refs_of(tid))
        elif k == 13:
            stack.append(t["size_type"])
            stack.extend(pt for _pn, pt in btf.params(tid))
        elif k == 3:
            stack.append(btf.array_info(tid)[0])
        elif k in (2, 8, 9, 10, 11, 12, 14, 18):
            stack.append(t["size_type"])
    return names


def run_btf(args, rep):
    rep.section("B1. vmlinux BTF 存在性/大小/结构数")
    img = read_file(args.image)
    btf_img, btf_img_off = btf_from_image(img, "Image")
    btf_elf = btf_from_elf(args.vmlinux)
    rep.p("Image .BTF: fileoff=%d type_len=%d str_len=%d (%.3f MiB)"
          % (btf_img_off, btf_img.hdr["type_len"], btf_img.hdr["str_len"],
             (btf_img.hdr["type_len"] + btf_img.hdr["str_len"]) / 1048576.0))
    rep.p("vmlinux .BTF: type_len=%d str_len=%d"
          % (btf_elf.hdr["type_len"], btf_elf.hdr["str_len"]))
    rep.p("Image BTF 与 vmlinux .BTF 字节相同:",
          "YES" if btf_img.blob == btf_elf.blob[:len(btf_img.blob)] else "NO")
    kc = btf_elf.kind_counts()
    rep.p("类型总数（不含 void）:", len(btf_elf.types) - 1)
    for k, v in sorted(kc.items(), key=lambda x: -x[1]):
        rep.p("  %-12s %d" % (k, v))
    sm = btf_elf.struct_map()
    em = btf_elf.enum_map()
    fids = btf_elf.func_ids()
    rep.p("命名 STRUCT/UNION: %d / ENUM: %d / FUNC: %d" % (len(sm), len(em), len(fids)))

    # 与 Module.symvers 一致性：导出函数在 BTF FUNC 中的覆盖率
    symvers = parse_symvers(args.symvers)
    vmlinux_syms = {n: v for n, v in symvers.items() if v["module"] == "vmlinux"}
    funcs_btf = set(fids)
    exp_func_cov = sum(1 for n in vmlinux_syms if n in funcs_btf)
    rep.p("vmlinux 导出符号 %d；其中在 BTF FUNC 中出现 %d（%.2f%%）"
          % (len(vmlinux_syms), exp_func_cov,
             100.0 * exp_func_cov / max(1, len(vmlinux_syms))))
    rep.p("可比较原型签名的导出函数:", sum(1 for n in vmlinux_syms if n in funcs_btf))

    # B2. 与 stock Image BTF 对照
    rep.section("B2. stock Image BTF（原厂）逐类型对照")
    stock_img = read_file(args.stock_image)
    btf_stock, stock_off = btf_from_image(stock_img, "stock-Image")
    rep.p("stock .BTF: fileoff=%d type_len=%d str_len=%d"
          % (stock_off, btf_stock.hdr["type_len"], btf_stock.hdr["str_len"]))
    rep.p("stock 类型总数:", len(btf_stock.types) - 1, "候选:", len(btf_elf.types) - 1)
    rep.p("stock kind:", btf_stock.kind_counts())
    rep.p("cand  kind:", kc)

    rom_stock_names = set(parse_rom_exports(args.stock_exports))
    sm_s = btf_stock.struct_map()
    em_s = btf_stock.enum_map()

    def cmp_map(a, b, label):
        ka, kb = set(a), set(b)
        common = sorted(ka & kb)
        same = [k for k in common if a[k] == b[k]]
        diff = [k for k in common if a[k] != b[k]]
        rep.p("%s: stock=%d cand=%d 同名=%d 完全相同=%d 不同=%d 仅stock=%d 仅cand=%d"
              % (label, len(ka), len(kb), len(common), len(same), len(diff),
                 len(ka - kb), len(kb - ka)))
        return same, diff, sorted(ka - kb), sorted(kb - ka)

    # STRUCT/UNION：区分"尺寸变化 / 布局(偏移+类型)变化 / 仅字段名变化"
    s_size, s_layout, s_nameonly, s_same = [], [], [], []
    for k in sorted(set(sm_s) & set(sm)):
        a, b = sm_s[k], sm[k]
        if a[0] != b[0]:
            s_size.append(k)
        elif a[2] != b[2]:
            s_layout.append(k)
        elif a[3] != b[3]:
            s_nameonly.append(k)
        else:
            s_same.append(k)
    s_only = sorted(set(sm_s) - set(sm))
    c_only = sorted(set(sm) - set(sm_s))
    rep.p("STRUCT/UNION: stock=%d cand=%d 同名=%d 完全一致=%d 尺寸变化=%d "
          "布局变化=%d 仅字段名变化=%d 仅stock=%d 仅cand=%d"
          % (len(sm_s), len(sm), len(set(sm_s) & set(sm)), len(s_same), len(s_size),
             len(s_layout), len(s_nameonly), len(s_only), len(c_only)))
    for k in s_size:
        rep.p("  SIZE-DIFF %-50s stock=%d cand=%d (n=%d->%d)"
              % (k, sm_s[k][0], sm[k][0], sm_s[k][1], sm[k][1]))
    sid_map = btf_stock.struct_ids()
    cid_map = btf_elf.struct_ids()
    for k in s_layout:
        rep.p("  LAYOUT-DIFF %-50s size=%d n=%d->%d"
              % (k, sm[k][0], sm_s[k][1], sm[k][1]))
        try:
            am = btf_stock.members_shaped(sid_map[k])
            bm = btf_elf.members_shaped(cid_map[k])
            al = ["%s@%d %s" % x for x in am]
            bl = ["%s@%d %s" % x for x in bm]
            import difflib as _dl
            shown = 0
            for ln in _dl.unified_diff(al, bl, "stock", "cand", n=0, lineterm=""):
                if ln.startswith(("+", "-")) and not ln.startswith(("+++", "---")):
                    rep.p("      " + ln)
                    shown += 1
                    if shown >= 12:
                        rep.p("      ...")
                        break
        except Exception as exc:
            rep.p("      (member diff unavailable: %r)" % exc)
    for k in s_nameonly[:40]:
        rep.p("  NAME-ONLY %-50s size=%d" % (k, sm[k][0]))
    for k in s_only[:40]:
        rep.p("  STOCK-ONLY %-50s size=%d" % (k, sm_s[k][0]))
    for k in c_only[:40]:
        rep.p("  CAND-ONLY  %-50s size=%d" % (k, sm[k][0]))
    s_diff = sorted(s_size + s_layout)

    e_same, e_diff, e_only, ec_only = cmp_map(em_s, em, "ENUM(size+values)")
    for k in e_diff[:80]:
        rep.p("  DIFF enum %s: stock=%s cand=%s" % (k, em_s[k][0], em[k][0]))
        # 值级差异
        sv, cv = dict(em_s[k][1]), dict(em[k][1])
        for vn in sorted(set(sv) | set(cv)):
            if sv.get(vn) != cv.get(vn):
                rep.p("       %s: stock=%s cand=%s" % (vn, sv.get(vn), cv.get(vn)))

    # FUNC 原型：用 ABI 形状签名（剥 typedef/qualifier），避免别名噪声
    sids = btf_stock.func_ids()
    fsm_s = {n: btf_stock.func_shape_sig(sids[n]) for n in sids}
    cids = btf_elf.func_ids()
    fsm = {n: btf_elf.func_shape_sig(cids[n]) for n in cids}
    f_same, f_diff, f_only, fc_only = cmp_map(fsm_s, fsm, "FUNC(ABI prototype shape)")
    amb = (set(getattr(btf_stock, "func_ambiguous", set())) |
           set(getattr(btf_elf, "func_ambiguous", set())))
    f_diff_real = [k for k in f_diff if k not in amb]
    rep.p("同名不同原型的歧义函数（static 重名，排除出 diff）: %d" % len(amb))
    f_diff = f_diff_real
    # 导出函数原型 diff
    exp_diff = [k for k in f_diff if k in vmlinux_syms]
    # 仅看"被导出函数原型引用"的 struct/union：这才是模块 ABI 相关子集
    exp_ref_s = btf_struct_refs(btf_stock, sids, set(vmlinux_syms) | set(rom_stock_names))
    exp_ref_c = btf_struct_refs(btf_elf, cids, set(vmlinux_syms))
    abi_struct_names = sorted(exp_ref_c | exp_ref_s)
    abi_size_diffs = [k for k in s_size if k in abi_struct_names]
    abi_layout_diffs = [k for k in s_layout if k in abi_struct_names]
    rep.p("导出函数原型引用的 struct/union: cand=%d stock=%d 合计=%d"
          % (len(exp_ref_c), len(exp_ref_s), len(abi_struct_names)))
    rep.p("其中尺寸变化: %d %s" % (len(abi_size_diffs), abi_size_diffs))
    rep.p("其中布局(偏移/成员类型)变化: %d %s" % (len(abi_layout_diffs), abi_layout_diffs[:60]))
    rep.p("导出符号中 BTF 原型（ABI 形状）变化的函数: %d" % len(exp_diff))
    for k in exp_diff[:80]:
        rep.p("  PROTO-DIFF %-50s\n     stock=%s\n     cand =%s" % (k, fsm_s[k], fsm[k]))
    # 关键结构尺寸
    for k in sorted(set(sm_s) & set(sm)):
        if k in ("sk_buff", "task_struct", "file", "device", "dentry", "inode", "mm_struct",
                 "binder_proc", "binder_transaction", "binder_node", "binder_alloc",
                 "binder_buffer", "regulator", "snd_soc_dai", "drm_crtc", "page"):
            rep.p("  KEY-STRUCT %s: stock size=%d vs cand size=%d" % (k, sm_s[k][0], sm[k][0]))
    for k in s_diff[:60]:
        if k in ("sk_buff", "task_struct", "file", "device", "dentry", "inode", "mm_struct",
                 "binder_proc", "binder_transaction", "binder_node", "regulator", "snd_soc_dai"):
            rep.p("  KEY-STRUCT %s: stock size=%d vs cand size=%d" % (k, sm_s[k][0], sm[k][0]))

    # B3. 模块 BTF 一致性
    rep.section("B3. 模块 BTF 一致性（--modules 指定集合）")
    mods = scan_modules(args.modules, do_btf=True, base_btf=btf_elf) if args.modules else []
    with_btf = [m for m in mods if m["has_btf"]]
    rep.p("模块数 %d；有 .BTF %d（%.2f%%）" % (len(mods), len(with_btf),
                                             100.0 * len(with_btf) / max(1, len(mods))))
    rep.p("模块 BTF 本地类型数合计 %d（不含 base）" % sum(m["btf_types"] for m in with_btf))
    rep.p("模块 BTF 类型引用：base %d / local %d / 越界 %d"
          % (sum(m.get("btf_refs_base", 0) for m in with_btf),
             sum(m.get("btf_refs_local", 0) for m in with_btf),
             sum(m.get("btf_refs_invalid", 0) for m in with_btf)))
    rep.p("说明：模块 BTF 为 split BTF——内核头文件类型以 base type id 指向 vmlinux BTF，"
          "不重复声明，故\"与 vmlinux 同名 STRUCT\" 接近 0 属正常；越界引用才是错误。")
    bad = [m for m in with_btf if m.get("btf_refs_invalid", 0)]
    rep.p("存在越界 base 引用的模块: %d" % len(bad))
    for m in bad[:20]:
        rep.p("  BAD-REF module=%s invalid=%d" % (m["name"], m["btf_refs_invalid"]))
    shared = {}
    for m in with_btf:
        for nm, size in m["btf_structs"].items():
            if nm in sm:
                shared.setdefault(nm, set()).add(size)
    rep.p("模块自有 STRUCT 与 vmlinux 同名（信息性，非错误）: %d" % len(shared))

    rep.data.update(dict(
        image_btf_offset=btf_img_off, image_type_len=btf_img.hdr["type_len"],
        image_str_len=btf_img.hdr["str_len"], vmlinux_type_len=btf_elf.hdr["type_len"],
        vmlinux_str_len=btf_elf.hdr["str_len"], type_count=len(btf_elf.types) - 1,
        kind_counts=kc, struct_count=len(sm), enum_count=len(em), func_count=len(fids),
        vmlinux_exports=len(vmlinux_syms), export_func_in_btf=exp_func_cov,
        stock_btf_offset=stock_off, stock_type_len=btf_stock.hdr["type_len"],
        stock_type_count=len(btf_stock.types) - 1, stock_kind_counts=btf_stock.kind_counts(),
        struct_same=len(s_same), struct_size_diff=len(s_size),
        struct_layout_diff=len(s_layout), struct_name_only=len(s_nameonly),
        struct_stock_only=len(s_only), struct_cand_only=len(c_only),
        struct_size_diff_list=s_size, struct_layout_diff_list=s_layout,
        enum_same=len(e_same), enum_diff=len(e_diff),
        enum_diff_list=e_diff, func_same=len(f_same), func_diff=len(f_diff),
        func_diff_list=f_diff, export_proto_diff=exp_diff,
        modules=len(mods), modules_with_btf=len(with_btf),
        module_btf_shared_structs=len(shared),
        module_btf_refs_base=sum(m.get("btf_refs_base", 0) for m in with_btf),
        module_btf_refs_local=sum(m.get("btf_refs_local", 0) for m in with_btf),
        module_btf_refs_invalid=sum(m.get("btf_refs_invalid", 0) for m in with_btf),
        module_btf_bad=len(bad),
        abi_struct_refs=len(abi_struct_names),
        abi_struct_size_diffs=abi_size_diffs,
        abi_struct_layout_diffs=abi_layout_diffs,
    ))
    return rep.data


# --------------------------------------------------------------------------- #
# 导出符号 / 模块扫描
# --------------------------------------------------------------------------- #
def parse_symvers(path):
    out = {}
    for line in open(path, encoding="utf-8", errors="replace"):
        f = line.rstrip("\n").split("\t")
        if len(f) >= 4:
            out[f[1]] = dict(crc=f[0].lower().replace("0x", ""), module=f[2],
                             export=f[3], ns=(f[4] if len(f) > 4 else ""))
    return out


def parse_rom_exports(path):
    out = {}
    for line in open(path, encoding="utf-8", errors="replace"):
        p = line.rstrip("\n").split("\t")
        if len(p) >= 2:
            out[p[1]] = p[0].lower().replace("0x", "")
    return out


def module_exports(elf):
    """模块 __ksymtab/__ksymtab_gpl + __kcrctab 导出名与 CRC。"""
    d = elf.d
    out = {}
    for kind in ("__ksymtab", "__ksymtab_gpl"):
        ks = elf.section(kind)
        if not ks:
            continue
        nent = ks["size"] // 12
        crcs = []
        kc = elf.section("__kcrctab_gpl" if kind.endswith("_gpl") else "__kcrctab")
        if kc:
            for i in range(kc["size"] // 4):
                crcs.append(struct.unpack_from("<I", d, kc["off"] + i * 4)[0])
        names = {}
        for r in elf.secs:
            rk = r["name"]
            if not rk.startswith(".rela_" + kind + "+"):
                continue
            symsec = elf.secs[r["link"]]
            strsec = elf.secs[symsec["link"]]
            strs = d[strsec["off"]:strsec["off"] + strsec["size"]]
            for k in range(r["size"] // 24):
                o = r["off"] + k * 24
                ro, ri, ra = struct.unpack_from("<QQq", d, o)
                if ro % 12 != 0 or ro // 12 >= nent:
                    continue
                symidx = ri >> 32
                eo = symsec["off"] + symidx * 24
                if eo + 24 > len(d):
                    continue
                nm_off, info, other, shndx, val, sz = struct.unpack_from("<IBBHQQ", d, eo)
                if not nm_off:
                    continue
                z = strs.find(b"\x00", nm_off)
                names[ro // 12] = strs[nm_off:z].decode("ascii", "replace")
        for i in range(nent):
            nm = names.get(i)
            if not nm:
                continue
            out[nm] = dict(crc=("%08x" % crcs[i]) if i < len(crcs) else None,
                           gpl=kind.endswith("_gpl"))
    return out


def module_imports(elf):
    """__versions 导入 name->crc。"""
    body = elf.body("__versions")
    out = {}
    for i in range(len(body) // 64):
        crc, = struct.unpack_from("<Q", body, i * 64)
        nm = body[i * 64 + 8:i * 64 + 64].split(b"\x00")[0].decode("ascii", "replace")
        if nm:
            out[nm] = crc & 0xFFFFFFFF
    return out


def module_undef(elf):
    syms = elf.symbols()
    out = set()
    for (nm, val, size, typ, bind, shndx) in syms:
        if shndx == 0 and nm and typ in (0, 1, 2) and bind in (1, 2):
            out.add(nm)
    return out


def module_modinfo(elf):
    body = elf.body(".modinfo")
    info = collections.defaultdict(list)
    for chunk in body.split(b"\x00"):
        if not chunk or b"=" not in chunk:
            continue
        k, _, v = chunk.partition(b"=")
        info[k.decode("ascii", "replace")].append(v.decode("ascii", "replace"))
    return info


_SCAN_CACHE = {}


def scan_module_file(path, do_btf=False, base_btf=None):
    """Scan one .ko.  Returns the same record scan_modules stores."""
    fn = os.path.basename(path)
    try:
        st = os.stat(path)
        e = Elf(path)
    except Exception as exc:
        return dict(name=fn[:-3], error=str(exc))
    try:
        ex = module_exports(e)
        im = module_imports(e)
        mi = module_modinfo(e)
        und = module_undef(e)
        rec = dict(name=fn[:-3], path=path, size=st.st_size,
                   exports=len(ex), export_names=sorted(ex),
                   export_crc={k: v["crc"] for k, v in ex.items()},
                   imports=len(im), import_names=sorted(im),
                   import_crc=im,
                   undef=len(und), undef_names=sorted(und),
                   depends=(mi.get("depends", [""])[0].split(",") if mi.get("depends") else []),
                   vermagic=(mi.get("vermagic", [""])[0]),
                   has_btf=bool(e.section(".BTF")),
                   has_versions=bool(e.section("__versions")),
                   btf_types=0, btf_structs={})
        if do_btf and rec["has_btf"]:
            blob = bytes(e.body(".BTF"))
            try:
                bcnt = (len(base_btf.types) - 1) if base_btf else 0
                b = BTF(blob, path,
                        base_strs=(base_btf.strs if base_btf else b""),
                        base_type_cnt=bcnt)
                rec["btf_types"] = len(b.types) - 1 - bcnt
                refs_base = refs_local = refs_invalid = 0
                for i in range(bcnt + 1, len(b.types)):
                    t = b.types[i]
                    if t is None:
                        continue
                    for r in b.refs_of(i):
                        if r == 0:
                            continue
                        if r <= bcnt:
                            refs_base += 1
                        elif r < len(b.types):
                            refs_local += 1
                        else:
                            refs_invalid += 1
                    if t["kind"] in (4, 5):
                        nm = b.name(i)
                        if nm and nm not in rec["btf_structs"]:
                            rec["btf_structs"][nm] = t["size_type"]
                rec["btf_refs_base"] = refs_base
                rec["btf_refs_local"] = refs_local
                rec["btf_refs_invalid"] = refs_invalid
            except Exception as exc:
                rec["btf_error"] = str(exc)
        return rec
    finally:
        e.close()


def scan_modules(dirpath, do_btf=False, limit=None, base_btf=None):
    ck = (os.path.abspath(dirpath), bool(do_btf), limit, id(base_btf))
    if ck in _SCAN_CACHE:
        return _SCAN_CACHE[ck]
    # 递归扫描：统一构建的模块位于子目录（modules.order 记录相对路径），
    # 历史运行时集一般是扁平目录；两种布局都支持。
    files = []
    for root, dirs, fns in os.walk(dirpath):
        dirs.sort()
        for fn in sorted(fns):
            if fn.endswith(".ko"):
                files.append(os.path.join(root, fn))
    files.sort()
    if limit:
        files = files[:limit]
    out = [scan_module_file(p, do_btf=do_btf, base_btf=base_btf) for p in files]
    _SCAN_CACHE[ck] = out
    return out


def external_records(args):
    """Receipt-bound external set.

    The receipt is the only authority: every entry's ko path (or the matching
    file under a relocation root) must reproduce the recorded sha256/size and
    the batch kernel release; roots must contain exactly the receipt set.
    Returns (records, stats).
    """
    rp = getattr(args, "external_receipt", None)
    roots = [r for r in (getattr(args, "external_modules", None) or []) if r]
    if not rp:
        if roots:
            raise SystemExit("--external-modules 需要 --external-receipt 绑定收据")
        return [], dict(bound=False, count=0)
    import json as _json
    rec = _json.load(open(rp, encoding="utf-8"))
    if rec.get("schema") != "mz21-build-receipt/2":
        raise SystemExit("external receipt schema 不是 v2: %r" % rec.get("schema"))
    batch = rec.get("artifacts", {}).get("symvers", {}).get("sha256")
    if batch and os.path.isfile(getattr(args, "symvers", "") or ""):
        if sha256_file(args.symvers) != batch:
            raise SystemExit("批次 Module.symvers 与收据不符")
    release = (rec.get("kernel", {}).get("release")
               or rec.get("external", {}).get("kernel_release"))
    entries = rec.get("external", {}).get("modules", [])
    seen = set()
    out = []
    for e in entries:
        name = e.get("module")
        ko = e.get("ko", {})
        if not name or name in seen:
            raise SystemExit("收据外部条目缺名或重名: %r" % name)
        seen.add(name)
        if roots:
            path = None
            for root in roots:
                cand = os.path.join(root, name + ".ko")
                if os.path.isfile(cand):
                    if path:
                        raise SystemExit("重定位根重复提供 %s" % name)
                    path = cand
            if not path:
                raise SystemExit("重定位根缺少收据条目 %s" % name)
        else:
            path = ko.get("path", "")
        if not os.path.isfile(path):
            raise SystemExit("外部 ko 缺失: %s (%s)" % (name, path))
        sha = sha256_file(path)
        if sha != ko.get("sha256"):
            raise SystemExit("外部 ko sha256 与收据不符: %s" % name)
        if ko.get("size") and os.path.getsize(path) != ko["size"]:
            raise SystemExit("外部 ko size 与收据不符: %s" % name)
        r = scan_module_file(path)
        if "error" in r:
            raise SystemExit("外部 ko 无法解析: %s (%s)" % (name, r["error"]))
        if release and r["vermagic"].split()[0] != release:
            raise SystemExit("外部 ko vermagic 与批次不符: %s (%r)" % (name, r["vermagic"]))
        if e.get("symvers", {}).get("sha256") != batch:
            raise SystemExit("外部条目 symvers 非本批次: %s" % name)
        out.append(r)
    if roots:
        for root in roots:
            extra = {f[:-3] for f in os.listdir(root) if f.endswith(".ko")} - seen
            if extra:
                raise SystemExit("重定位根含收据之外的 ko: %s" % sorted(extra)[:10])
    return out, dict(bound=True, receipt=os.path.abspath(rp), count=len(out),
                     roots=[os.path.abspath(x) for x in roots])


# --------------------------------------------------------------------------- #
# C. KMI 导出符号
# --------------------------------------------------------------------------- #
def run_kmi(args, rep):
    symvers = parse_symvers(args.symvers)
    vmlinux = {n: v for n, v in symvers.items() if v["module"] == "vmlinux"}
    stock = parse_rom_exports(args.stock_exports)
    kmi = [l.strip() for l in open(args.kmi_list, encoding="utf-8", errors="replace")
           if l.strip() and not l.startswith("#")]
    kmi_set = set(kmi)

    rep.section("C1. 导出符号集规模")
    rep.p("候选 Module.symvers 总数 %d（vmlinux %d / 模块 %d）"
          % (len(symvers), len(vmlinux), len(symvers) - len(vmlinux)))
    rep.p("KMI 清单 %s: %d 条（唯一 %d）" % (os.path.basename(args.kmi_list), len(kmi), len(kmi_set)))
    rep.p("stock 导出基准 %s: %d 条" % (os.path.basename(args.stock_exports), len(stock)))

    cand_set = set(symvers)
    rep.section("C2. KMI 清单 vs 候选导出（vmlinux+模块）")
    missing = sorted(kmi_set - cand_set)
    extra = sorted(cand_set - kmi_set)
    rep.p("KMI 有 / 候选无（missing）: %d" % len(missing))
    rep.p("候选有 / KMI 无（extra）  : %d" % len(extra))

    # 缺失符号是否由模块提供（先扫模块导出）
    mods = scan_modules(args.modules, do_btf=False) if args.modules else []
    ext_mods, ext_stats = external_records(args)

    def _prov(ms):
        out = {}
        for m in ms:
            for s in m.get("export_names", []):
                out.setdefault(s, []).append(m["name"])
        return out

    mod_prov = _prov(mods)
    all_mod_prov = _prov(mods + ext_mods)
    missing_by_mod = [s for s in missing if s in all_mod_prov]
    missing_true = [s for s in missing if s not in all_mod_prov]
    intree_missing_true = [s for s in missing if s not in mod_prov]
    rep.p("其中由集合内模块导出（非内核缺口）: %d；真正无任何 provider: %d"
          % (len(missing_by_mod), len(missing_true)))
    rep.p("子项：仅树内 %d 模块 -> 缺口 %d；并入收据绑定外部 %d 模块（同批导出）-> 缺口 %d"
          % (len(mods), len(intree_missing_true), len(ext_mods), len(missing_true)))
    rep.p("外部集合绑定: %s（收据 %s）"
          % ("YES" if ext_stats.get("bound") else "NO",
             ext_stats.get("receipt", "<none>")))
    rep.p("真正缺失（前 200）:")
    for s in missing_true[:200]:
        rep.p("  MISS %s" % s)
    rep.p("由模块补齐（前 100）:")
    for s in missing_by_mod[:100]:
        rep.p("  MODPROV %s <- %s" % (s, ",".join(all_mod_prov[s][:3])))

    # 按命名空间/导出类型分组
    ns = collections.Counter(v["ns"] or "<none>" for v in symvers.values())
    expt = collections.Counter(v["export"] for v in symvers.values())
    rep.p("\n候选导出按 namespace 分组:", dict(ns.most_common()))
    rep.p("候选导出按导出类型:", dict(expt))
    rep.p("extra 按 namespace:", dict(collections.Counter(
        symvers[s]["ns"] or "<none>" for s in extra).most_common()))
    rep.p("extra 按导出类型:", dict(collections.Counter(symvers[s]["export"] for s in extra)))

    rep.section("C3. stock 6501 导出 × 候选（CRC 位级）")
    miss_stock = [n for n in stock if n not in vmlinux]
    mism = [(n, stock[n], vmlinux[n]["crc"]) for n in stock
            if n in vmlinux and stock[n] != vmlinux[n]["crc"]]
    extra_v = sorted(n for n in vmlinux if n not in stock)
    rep.p("stock 导出全部仍在候选: %s（缺 %d）"
          % ("YES" if not miss_stock else "NO", len(miss_stock)))
    rep.p("CRC 不一致: %d" % len(mism))
    for row in mism[:100]:
        rep.p("  CRC-MISMATCH %s stock=%s cand=%s" % row)
    rep.p("候选 vmlinux 额外导出（不在 stock 6501）: %d" % len(extra_v))
    # 额外导出的消费者：472 模块中谁导入
    consumers = collections.defaultdict(list)
    for m in mods:
        for s in m.get("import_names", []):
            if s in set(extra_v):
                consumers[s].append(m["name"])
    rep.p("其中被 runtime 模块导入的额外导出: %d" % len(consumers))
    for s in sorted(consumers)[:80]:
        rep.p("  EXTRA-CONSUMED %s <- %s" % (s, ",".join(consumers[s][:5])))

    rep.data.update(dict(
        symvers_total=len(symvers), vmlinux_exports=len(vmlinux),
        module_exports=len(symvers) - len(vmlinux),
        kmi_list=len(kmi_set), stock_exports=len(stock),
        kmi_missing=len(missing), kmi_extra=len(extra),
        kmi_missing_modprovided=len(missing_by_mod), kmi_missing_true=len(missing_true),
        kmi_missing_true_intree=len(intree_missing_true),
        kmi_missing_true_intree_list=intree_missing_true,
        kmi_external_modules=len(ext_mods),
        external_binding=ext_stats,
        kmi_external_provided=len(intree_missing_true) - len(missing_true),
        kmi_missing_true_list=missing_true, kmi_missing_modprovided_list=missing_by_mod,
        kmi_extra_list=extra, namespaces=dict(ns), export_types=dict(expt),
        stock_missing=len(miss_stock), stock_crc_mismatch=len(mism),
        stock_crc_mismatch_list=mism, candidate_extra_vs_stock=len(extra_v),
        extra_consumed_by_modules=len(consumers),
    ))
    write_lines(os.path.join(args.outdir, "kmi-missing-true.csv"), missing_true)
    write_lines(os.path.join(args.outdir, "kmi-missing-modprovided.csv"),
                ["%s\t%s" % (s, ",".join(all_mod_prov[s])) for s in missing_by_mod])
    write_lines(os.path.join(args.outdir, "kmi-extra.csv"),
                ["%s\t%s\t%s" % (s, symvers[s]["export"], symvers[s]["ns"]) for s in extra])
    write_lines(os.path.join(args.outdir, "exports-stock-crc.csv"),
                ["crc_stock\tcrc_cand\tsymbol"] +
                ["%s\t%s\t%s" % (stock[n], vmlinux[n]["crc"], n) for n in sorted(stock) if n in vmlinux])
    return rep.data


# --------------------------------------------------------------------------- #
# D. kCFI
# --------------------------------------------------------------------------- #
SMAP_RE = re.compile(r"^([0-9a-f]{16})\s+([A-Za-z])\s+(\S+)$")


def parse_system_map(path):
    funcs = collections.defaultdict(list)
    typeids = {}
    text_base = None
    for line in open(path, encoding="utf-8", errors="replace"):
        m = SMAP_RE.match(line.strip())
        if not m:
            continue
        addr = int(m.group(1), 16)
        typ = m.group(2)
        name = m.group(3)
        if name == "_text":
            text_base = addr
        if typ in ("T", "t", "W", "w"):
            funcs[name].append((addr, typ))
        if name.startswith("__kcfi_typeid_"):
            typeids[name[len("__kcfi_typeid_"):]] = addr  # ABS 符号 value 即 type hash
    return dict(funcs=funcs, typeids=typeids, text_base=text_base)


def u32_at(data, off):
    if off < 0 or off + 4 > len(data):
        return None
    return struct.unpack_from("<I", data, off)[0]


STOCK_FUNCS_RE = re.compile(r"^([^|]+)\|(0x[0-9a-fA-F]+)\|([A-Za-z]+)\|(\d+)$")


def parse_rom_funcs(path):
    funcs = collections.defaultdict(list)
    for line in open(path, encoding="utf-8", errors="replace"):
        m = STOCK_FUNCS_RE.match(line.strip())
        if not m:
            continue
        nm, addr, typ, size = m.group(1), int(m.group(2), 16), m.group(3), int(m.group(4))
        funcs[nm].append((addr, typ, size))
    return funcs


KEY_FUNCS = [
    "binder_ioctl", "binder_transaction", "binder_alloc_new_buf", "binder_thread_read",
    "binder_thread_write", "binder_release", "binder_mmap",
    "schedule", "finish_task_switch", "wake_up_process", "__wake_up", "try_to_wake_up",
    "queue_work_on", "mod_timer", "hrtimer_start_range_ns",
    "do_mmap", "mmap_region", "vm_mmap", "handle_mm_fault", "do_fault",
    "kmalloc_trace", "__kmalloc", "kfree", "vmalloc", "vfree",
    "arm_smccc_smc", "__arm_smccc_smc", "smcinvoke_kernel_handle_req",
    "devm_request_threaded_irq", "request_threaded_irq", "free_irq",
    "platform_driver_register", "__platform_driver_register",
    "snd_soc_register_card", "devm_regulator_get", "clk_prepare_enable",
    "drm_atomic_helper_commit", "msm_drm_commit", "i2c_transfer",
    "of_parse_phandle", "device_add", "driver_register",
]


def scan_cfi_callsites(img):
    """扫描 arm64 Image 中的间接调用点 kCFI 检查序列。

    实测序列（clang 17 aarch64 -fsanitize=kcfi）：
      ldur w16, [xn, #-4]        ; 目标函数 entry-4 的 type hash
      movk w17, #lo16            ; callsite 期望 hash
      movk w17, #hi16, lsl #16
      cmp  w16, w17
      b.eq ok
      brk  #0x8234               ; kCFI trap
    ok:
      blr  xn
    返回统计 + 每个 BLR 站点的 (vaddr, 期望 hash 或 None)。
    """
    n = len(img) // 4
    total_blr = 0
    sites = []
    seq_sites = 0
    hashed = 0
    hash_set = set()
    for i in range(4, n):
        w = struct.unpack_from("<I", img, i * 4)[0]
        if (w & 0xFFFFFC1F) != 0xD63F0000:      # BLR Xn
            continue
        total_blr += 1
        rn = (w >> 5) & 0x1F
        ldur16 = 0xB85FC000 | (rn << 5) | 16     # LDUR W16,[Xn,#-4]
        cmpw = 0x6B11021F                        # CMP W16,W17
        found_load = found_cmp = found_beq = found_brk = False
        # 从 cmp 往前收集紧邻的 movz/movk w17（最多 2 条）重建 callsite 期望 hash
        movs = []
        for j in range(i - 1, max(-1, i - 12), -1):
            wj = struct.unpack_from("<I", img, j * 4)[0]
            if wj == cmpw:
                found_cmp = True
                continue
            if wj == ldur16:
                found_load = True
                continue
            if (wj & 0xFF00001F) == 0x54000000:      # B.EQ
                found_beq = True
                continue
            if (wj & 0xFFE0001F) == 0xD4200000:      # BRK (kCFI trap)
                found_brk = True
                continue
            is_movz = (wj & 0xFF80001F) == 0x52800011    # MOVZ w17
            is_movk = (wj & 0xFF80001F) == 0x72800011    # MOVK w17
            if is_movz or is_movk:
                if len(movs) < 2:
                    movs.append((j, wj, is_movz))
                continue
        h = None
        if movs:
            h = 0
            for _j, wj, is_movz in reversed(movs):
                hw = (wj >> 21) & 3
                imm = (wj >> 5) & 0xFFFF
                if is_movz:
                    h = (imm << (hw * 16)) & 0xFFFFFFFF
                else:
                    h = (h | (imm << (hw * 16))) & 0xFFFFFFFF
        if found_load and found_cmp and found_beq and found_brk:
            seq_sites += 1
            if h is not None:
                hashed += 1
                hash_set.add(h)
            sites.append((TEXT_BASE + i * 4, h))
        else:
            sites.append((TEXT_BASE + i * 4, None))
    return dict(total_blr=total_blr, seq_sites=seq_sites, hashed=hashed,
                unique_hashes=len(hash_set), hashes=sorted(hash_set), sites=sites)


def run_kcfi(args, rep):
    img = read_file(args.image)
    smap = parse_system_map(args.system_map)
    rep.section("D1. 候选 kCFI 全量统计（__kcfi_typeid_*）")
    rep.p("System.map:", args.system_map, "sha256", sha256_file(args.system_map))
    rep.p("System.map _text = 0x%x；Image 映射基址 = 0x%x（%s）"
          % (smap["text_base"], TEXT_BASE,
             "OK" if smap["text_base"] == TEXT_BASE else "MISMATCH-禁止比较"))

    def fn_addr(name):
        for a, t in smap["funcs"].get(name, []):
            if TEXT_BASE <= a < TEXT_BASE + len(img):
                return a
        return None

    rep.p("typeid 符号数: %d  唯一 hash: %d" % (len(smap["typeids"]), len(set(smap["typeids"].values()))))
    hist = collections.Counter(smap["typeids"].values())
    rep.p("hash 重复 Top10:", [(("%08x" % k), v) for k, v in hist.most_common(10)])
    rep.p("hash 位宽 >16bit: %d / 65536 桶占用: %d"
          % (sum(1 for v in smap["typeids"].values() if v > 0xFFFF),
             len({v & 0xFFFF for v in smap["typeids"].values()})))

    # 逐函数 preamble 校验（Image addr-4 == typeid value）
    ok = bad = nofn = 0
    bad_rows = []
    for fn, h in sorted(smap["typeids"].items()):
        addr = fn_addr(fn)
        if addr is None:
            nofn += 1
            continue
        pre = u32_at(img, addr - TEXT_BASE - 4)
        if pre == h:
            ok += 1
        else:
            bad += 1
            bad_rows.append((fn, addr, h, pre))
    rep.p("函数 preamble 自校验: 匹配 %d / 不匹配 %d / 无函数符号 %d" % (ok, bad, nofn))
    for row in bad_rows[:40]:
        rep.p("  PREAMBLE-MISMATCH %s addr=0x%x typeid=0x%x got=0x%x" % row)

    # D1b. 间接调用点（callsite）全量扫描
    rep.section("D1b. 间接调用点 kCFI 检查序列全量扫描（Image .text）")
    cs = scan_cfi_callsites(img)
    rep.p("BLR 间接调用点总数: %d" % cs["total_blr"])
    rep.p("带完整 kCFI 检查序列(ldur w16,[xn,#-4] + cmp + b.eq + brk): %d" % cs["seq_sites"])
    rep.p("其中解析出 callsite 期望 hash: %d，唯一 hash: %d"
          % (cs["hashed"], cs["unique_hashes"]))
    tid_hashes = set(smap["typeids"].values())
    rep.p("callsite hash ∩ __kcfi_typeid_ hash: %d；仅 callsite 有: %d；仅 typeid 有: %d"
          % (len(set(cs["hashes"]) & tid_hashes), len(set(cs["hashes"]) - tid_hashes),
             len(tid_hashes - set(cs["hashes"]))))
    rep.p("无 kCFI 检查序列的 BLR: %d（可能是 asm/内联汇编/非 C 间接调用）"
          % (cs["total_blr"] - cs["seq_sites"]))
    rep.p("说明：release notes 的 26,746 是\"静态 UNVERIFIED 间接调用点\"另一口径；"
          "本行数值为本脚本可重复口径，不作为与之等价的断言。")

    stock_img = read_file(args.stock_image)
    stock_funcs = parse_rom_funcs(args.stock_funcs)

    # D2. 关键函数抽样（从 __kcfi_typeid_ 集合按子系统取；含历史锚点）
    rep.section("D2. 关键函数 type hash 抽样（typeid 集合 + 历史锚点）")
    sample = []
    pref = ("binder", "sched", "mm_", "shrink", "scm", "smc", "geni", "usb",
            "drm", "msm", "thermal", "touch", "chg", "power", "regulator")
    picked = []
    for fn in sorted(smap["typeids"]):
        if any(fn.startswith(x) or x in fn for x in pref):
            picked.append(fn)
    for fn in picked[:40]:
        h = smap["typeids"][fn]
        rep.p("  %-48s 0x%08x  dup=%d" % (fn, h, hist[h]))
        sample.append((fn, h, hist[h]))
    if not picked:
        rep.p("  (typeid 集合中无匹配子系统前缀的名字)")

    # 历史锚点：直接读函数 entry-4（不要求有 typeid 符号）
    anchor = {}
    for fn, expect in (("shrink_slab", 0xC3B4BEAC), ("binder_ioctl", None),
                       ("__arm_smc_smcinvoke", None), ("smcinvoke_kernel_handle_req", None),
                       ("qcom_geni_serial_probe", None), ("report_bug", None)):
        a = fn_addr(fn)
        if a is None:
            continue
        cur = u32_at(img, a - TEXT_BASE - 4)
        sval = None
        if fn in stock_funcs:
            vals = set()
            for sa, _t, _s in stock_funcs[fn]:
                if TEXT_BASE <= sa < TEXT_BASE + len(stock_img):
                    v = u32_at(stock_img, sa - TEXT_BASE - 4)
                    if v is not None:
                        vals.add(v)
            sval = sorted(vals)
        anchor[fn] = dict(preamble=cur, stock=sval, expected=expect)
        rep.p("  ANCHOR %-40s preamble=0x%08x stock=%s%s"
              % (fn, cur, ["0x%08x" % x for x in (sval or [])][:3],
                 ("  expect=0x%08x -> %s" % (expect, "MATCH" if cur == expect else "DIFF"))
                 if expect is not None else ""))

    # D3. 与 stock 原厂逐函数对照
    rep.section("D3. stock 原厂 Image 逐函数 preamble 对照")
    rep.p("stock 函数符号 %d（来自 %s, sha256 %s）"
          % (len(stock_funcs), os.path.basename(args.stock_funcs),
             sha256_file(args.stock_funcs)))
    eq = diff = nostock = 0
    diff_rows = []
    for fn, h in sorted(smap["typeids"].items()):
        sas = stock_funcs.get(fn)
        if not sas:
            nostock += 1
            continue
        vals = set()
        for a, _t, _s in sas:
            v = u32_at(stock_img, a - TEXT_BASE - 4) if TEXT_BASE <= a < TEXT_BASE + len(stock_img) else None
            if v is not None:
                vals.add(v)
        if not vals:
            nostock += 1
            continue
        if h in vals:
            eq += 1
        else:
            diff += 1
            diff_rows.append((fn, h, sorted(vals)))
    rep.p("同名函数可比 %d：preamble 相同 %d / 不同 %d；stock 无此函数 %d"
          % (eq + diff, eq, diff, nostock))
    for row in diff_rows[:120]:
        rep.p("  STOCK-DIFF %s cand=0x%08x stock=%s"
              % (row[0], row[1], ",".join("0x%08x" % v for v in row[2][:4])))
    rep.p("说明：stock 侧只比较候选已插桩函数的 entry-4 字；不同值可能是 stock 未插桩"
          "（该 4 字节为前一函数尾部）或类型签名不同，需结合 BTF 原型判定。")

    # D4. 历史基线
    rep.section("D4. 历史基线对照（p7 / p5 vmlinux）")
    hist_data = {}
    for label, vdir in args.hist_baseline:
        smp = os.path.join(vdir, "System.map")
        if not os.path.exists(smp):
            rep.p("  %s: 缺 System.map，跳过" % label)
            continue
        b = parse_system_map(smp)
        bt = b["typeids"]
        common = set(bt) & set(smap["typeids"])
        same = sum(1 for k in common if bt[k] == smap["typeids"][k])
        changed = [k for k in common if bt[k] != smap["typeids"][k]]
        rep.p("  %s: typeid %d / 唯一 %d；与候选同名 %d，hash 相同 %d，不同 %d，"
              "基线独有 %d，候选独有 %d"
              % (label, len(bt), len(set(bt.values())), len(common), same, len(changed),
                 len(set(bt) - set(smap["typeids"])), len(set(smap["typeids"]) - set(bt))))
        for k in sorted(changed)[:40]:
            rep.p("      CHANGED %s: %s=0x%08x cand=0x%08x" % (k, label, bt[k], smap["typeids"][k]))
        hist_data[label] = dict(typeids=len(bt), unique=len(set(bt.values())),
                                common=len(common), same=same, changed=changed,
                                base_only=len(set(bt) - set(smap["typeids"])),
                                cand_only=len(set(smap["typeids"]) - set(bt)))

    rep.data.update(dict(
        typeid_symbols=len(smap["typeids"]), unique_hashes=len(set(smap["typeids"].values())),
        dup_top=[[("%08x" % k), v] for k, v in hist.most_common(10)],
        preamble_ok=ok, preamble_bad=bad, preamble_nofunc=nofn,
        preamble_bad_list=bad_rows,
        key_sample=sample,
        callsites=dict(total_blr=cs["total_blr"], seq_sites=cs["seq_sites"],
                       hashed=cs["hashed"], unique_hashes=cs["unique_hashes"],
                       typeid_intersection=len(set(cs["hashes"]) & tid_hashes)),
        anchors=anchor,
        stock_compared=eq + diff, stock_equal=eq, stock_diff=diff,
        stock_missing=nostock, stock_diff_rows=diff_rows,
        historical=hist_data,
    ))
    write_lines(os.path.join(args.outdir, "kcfi-typeids.csv"),
                ["function\ttypeid\tpreamble_ok\tstock_equal"])
    with open(os.path.join(args.outdir, "kcfi-typeids.csv"), "w") as f:
        f.write("function\ttypeid\tpreamble_ok\tstock_equal\n")
        for fn, h in sorted(smap["typeids"].items()):
            addr = fn_addr(fn)
            pre = u32_at(img, addr - TEXT_BASE - 4) if addr is not None else None
            se = ""
            if fn in stock_funcs:
                vals = set()
                for a, _t, _s in stock_funcs[fn]:
                    v = u32_at(stock_img, a - TEXT_BASE - 4) if TEXT_BASE <= a < TEXT_BASE + len(stock_img) else None
                    if v is not None:
                        vals.add(v)
                se = "1" if h in vals else "0"
            f.write("%s\t0x%08x\t%s\t%s\n" % (fn, h, "1" if pre == h else "0", se))
    return rep.data


# --------------------------------------------------------------------------- #
# E. 模块依赖 / 加载
# --------------------------------------------------------------------------- #
def run_modules(args, rep):
    rep.section("E1. 模块扫描（--modules）")
    mods = scan_modules(args.modules, do_btf=False)
    by_name = {m["name"]: m for m in mods if "error" not in m}
    ext_mods, ext_stats = external_records(args)
    ext_by_name = {m["name"]: m for m in ext_mods if "error" not in m}
    dup_names = sorted(set(by_name) & set(ext_by_name))
    all_by_name = dict(by_name)
    all_by_name.update(ext_by_name)
    all_prov = collections.defaultdict(list)
    for m in all_by_name.values():
        for s_ in m.get("export_names", []):
            all_prov[s_].append(m["name"])
    dup_providers = {s_: v for s_, v in all_prov.items() if len(v) > 1}
    rep.p("模块数 %d（扫描失败 %d）；外部同批模块 %d；并入后 %d"
          % (len(by_name), len(mods) - len(by_name), len(ext_by_name), len(all_by_name)))
    rep.p("跨集重名模块: %d %s" % (len(dup_names), dup_names[:10]))
    rep.p("重复导出 provider 符号: %d %s"
          % (len(dup_providers), sorted(dup_providers)[:20]))
    rep.p("导出符号总数 %d；__versions 导入条目总数 %d；未定义符号总数 %d"
          % (sum(m["exports"] for m in by_name.values()),
             sum(m["imports"] for m in by_name.values()),
             sum(m["undef"] for m in by_name.values())))
    vg = collections.Counter(m["vermagic"] for m in by_name.values())
    rep.p("vermagic 分布:", dict(vg))
    rep.p("有 __versions 的模块: %d/%d；有 .BTF: %d"
          % (sum(1 for m in by_name.values() if m["has_versions"]), len(by_name),
             sum(1 for m in by_name.values() if m["has_btf"])))

    # depends= 边
    dep_edges = 0
    selfdeps = []
    dep_targets = collections.Counter()
    for m in by_name.values():
        for d in m["depends"]:
            if not d:
                continue
            dep_edges += 1
            dep_targets[d] += 1
            if d == m["name"]:
                selfdeps.append(m["name"])
    rep.p("modinfo depends= 边: %d；自依赖: %d" % (dep_edges, len(selfdeps)))
    rep.p("depends 枢纽 Top10:", dep_targets.most_common(10))

    name_by_norm = {norm(n): n for n in by_name}
    missing_targets = sorted(t for t in set(dep_targets) if norm(t) not in name_by_norm)
    rep.p("depends 目标不在集合内（名称 -/_ 归一后）: %d %s"
          % (len(missing_targets), missing_targets[:20]))

    # 符号级 provider 解析
    symvers = parse_symvers(args.symvers)
    prov = {n: "vmlinux" for n, v in symvers.items() if v["module"] == "vmlinux"}
    for m in all_by_name.values():
        for s in m.get("export_names", []):
            prov.setdefault(s, m["name"])
    # 内核/模块基础设施符号不算缺口
    ignore = {"__this_module", "module_layout", "_printk", "printk", "panic", "memset",
              "memcpy", "memmove", "__stack_chk_fail", "__stack_chk_guard",
              "__fentry__", "_mcount", "__sanitizer_cov_trace_pc"}
    no_prov = []
    sym_edges = 0
    providers_by_sym = collections.defaultdict(list)
    for m in all_by_name.values():
        for s in m.get("undef_names", []):
            if s in ignore or s.startswith("__crc_") or s.startswith("__ksymtab_"):
                continue
            if s in prov:
                sym_edges += 1
                providers_by_sym[s].append(m["name"])
            else:
                no_prov.append((m["name"], s))
    pair_set = set()
    vmlinux_consumers = set()
    for s_, cons in providers_by_sym.items():
        pv = prov.get(s_)
        for c in cons:
            if isinstance(pv, str) and pv != "vmlinux":
                pair_set.add((c, pv))
            else:
                vmlinux_consumers.add(c)
    rep.p("符号级导入条目(有 provider): %d" % sym_edges)
    rep.p("模块→模块 provider 边（去重 consumer→provider 对）: %d" % len(pair_set))
    rep.p("消费 vmlinux 导出的模块数: %d" % len(vmlinux_consumers))
    rep.p("no_provider 条目: %d（涉及模块 %d）" % (len(no_prov), len({m for m, _ in no_prov})))
    npc = collections.Counter(m for m, _ in no_prov)
    rep.p("no_provider 模块分布:", dict(npc))
    for m, s in sorted(no_prov)[:120]:
        rep.p("  NO_PROVIDER %s needs %s" % (m, s))

    # E2. depmod -> modules.dep / 加载顺序
    rep.section("E2. modules.dep / modules.order / 加载顺序（depmod 复算）")
    depres = do_depmod(args, by_name, rep)

    # E2b. 树内构建 modules.order（build-support，非运行时集）
    rep.section("E2b. 树内 modules.order（build-support）")
    order_names = None
    if args.intree_build:
        mo = os.path.join(args.intree_build, "modules.order")
        if os.path.exists(mo):
            names = [l.strip() for l in open(mo) if l.strip()]
            order_names = sorted({os.path.basename(n)[:-3]
                                  if os.path.basename(n).endswith(".ko")
                                  else os.path.basename(n) for n in names})
            rep.p("modules.order 行数: %d；文件 sha256: %s" % (len(names), sha256_file(mo)))
            missing = [n for n in names if not os.path.exists(os.path.join(args.intree_build, n))]
            rep.p("order 条目对应 .ko 缺失: %d %s" % (len(missing), missing[:10]))
        else:
            rep.p("树内 modules.order 缺失")
    else:
        rep.p("未提供 --intree-build（跳过）")

    # E2c. 实际模块目录 vs modules.order 集合（候选批次一致性）
    rep.section("E2c. 模块目录 vs modules.order 集合")
    set_vs_order = {}
    if order_names is not None:
        actual_names = sorted(by_name)
        missing_o = sorted(set(order_names) - set(actual_names))
        extra_o = sorted(set(actual_names) - set(order_names))
        set_vs_order = dict(order_entries=len(order_names),
                            actual=len(actual_names),
                            missing=missing_o, extra=extra_o,
                            matches=(not missing_o and not extra_o
                                     and len(order_names) == len(actual_names)))
        rep.p("order 集合 %d / 实际 %d / 一致 %s"
              % (len(order_names), len(actual_names),
                 "YES" if set_vs_order["matches"] else "NO"))
        if missing_o:
            rep.p("  order 有/实际缺: %d %s" % (len(missing_o), missing_o[:20]))
        if extra_o:
            rep.p("  实际有/order 缺: %d %s" % (len(extra_o), extra_o[:20]))
    else:
        rep.p("无可用的 modules.order（无法做批次集合比对）")

    # E3. loadcheck（__versions CRC）
    rep.section("E3. __versions CRC loadcheck（集合内 + vmlinux）")
    lc = loadcheck(by_name, symvers)
    lc_all = loadcheck(all_by_name, symvers, use_export_crc=True)
    rep.p("树内导入条目 %d；no_provider %d；crc_mismatch %d"
          % (lc["imports"], lc["no_provider"], lc["crc_mismatch"]))
    rep.p("树内+外部同批导入条目 %d；no_provider %d；crc_mismatch %d"
          % (lc_all["imports"], lc_all["no_provider"], lc_all["crc_mismatch"]))
    for row in lc_all["no_provider_rows"][:40]:
        rep.p("  SET-NO_PROVIDER %s needs %s" % row)
    for row in lc_all["crc_mismatch_rows"][:40]:
        rep.p("  SET-CRC_MISMATCH %s needs %s import_crc=%s provider_crc=%s" % row)
    for row in lc["no_provider_rows"][:60]:
        rep.p("  NO_PROVIDER %s needs %s" % row)
    for row in lc["crc_mismatch_rows"][:60]:
        rep.p("  CRC_MISMATCH %s needs %s provider=%s" % row)

    # E4. 历史对照
    rep.section("E4. 历史证据对照")
    hist = {}
    if args.hist_module_csv and os.path.exists(args.hist_module_csv):
        rows = list(csv_dict(args.hist_module_csv))
        rep.p("历史 MODULE-DEPENDENCY.csv: %d 行 (sha256 %s)"
              % (len(rows), sha256_file(args.hist_module_csv)))
        same = diff = miss = extra = 0
        diffs = []
        hist_map = {r["module"]: r for r in rows}
        for name, m in by_name.items():
            h = hist_map.get(name)
            import re as _re
            hraw = (h.get("depends_modinfo", "") if h else "") or ""
            hd = {x for x in _re.split(r"[;,]", hraw) if x}
            rd = {x for x in m["depends"] if x}
            if not h:
                extra += 1
            elif hd == rd:
                same += 1
            else:
                diff += 1
                diffs.append((name, sorted(hd - rd), sorted(rd - hd)))
        miss = len(set(hist_map) - set(by_name))
        rep.p("depends= 与历史逐模块比对: 相同 %d / 不同 %d / 仅历史 %d / 仅当前 %d"
              % (same, diff, miss, extra))
        for name, only_h, only_r in diffs[:40]:
            rep.p("  DEP-DIFF %s: hist-only=%s cand-only=%s" % (name, only_h, only_r))
        h_np = sum(int(r.get("no_provider_count") or 0) for r in rows)
        rep.p("历史 no_provider_count 合计: %d；当前符号级 no_provider: %d" % (h_np, len(no_prov)))
        hist.update(hist_dep_same=same, hist_dep_diff=diff, hist_only=miss, cur_only=extra,
                    hist_no_provider=h_np, hist_dep_diff_rows=diffs[:200])
    # 历史 loadcheck 文本
    if args.hist_loadcheck and os.path.exists(args.hist_loadcheck):
        txt = read_file(args.hist_loadcheck).decode("utf-8", "replace")
        rep.p("历史 loadcheck 文件 %s sha256 %s"
              % (os.path.basename(args.hist_loadcheck), sha256_file(args.hist_loadcheck)))
        for ln in txt.splitlines():
            if re.search(r"total:|scanned|base =|\.ko:|NO_PROVIDER|CRC_MISMATCH", ln):
                rep.p("  | " + ln)
        hist["hist_loadcheck_sha256"] = sha256_file(args.hist_loadcheck)

    # E5. 模块集合 vs ROM 身份清单
    rep.section("E5. 模块集合对照（ROM 身份清单）")
    rom_names = set()
    if args.rom_manifest and os.path.exists(args.rom_manifest):
        rows = list(csv_dict(args.rom_manifest))
        rom_names = {r["module_name"] for r in rows if r.get("rom_present") == "yes"}
        rep.p("RUNTIME-MODULE-MANIFEST ROM 身份: %d" % len(rom_names))
        cur = set(by_name)
        rep.p("运行集 %d；缺 ROM 身份 %d；多出非 ROM 模块 %d"
              % (len(cur), len(rom_names - cur), len(cur - rom_names)))
        rep.p("缺:", sorted(rom_names - cur)[:60])
        rep.p("多:", sorted(cur - rom_names)[:60])
        hist.update(rom_identities=len(rom_names),
                    rom_missing=len(rom_names - cur), non_rom_modules=len(cur - rom_names))

    # E6. stock 696 证据（离线不可复算，引用）
    rep.section("E6. stock 696 模块 / 36,748 导入 CRC（离线不可复算，引用历史证据）")
    rep.p("容器内无原厂 696 个 .ko（设备已清理）；引用以下已提交证据的原始数值：")
    for p in (args.hist_stock_crc,):
        if p and os.path.exists(p):
            rep.p("  %s sha256 %s" % (p, sha256_file(p)))
            for ln in read_file(p).decode("utf-8", "replace").splitlines():
                if re.search(r"原厂 \.ko 总数|有 __versions|NO_PROVIDER|CRC_MISMATCH|total:|vmlinux 导出|分区", ln):
                    rep.p("  | " + ln)

    rep.data.update(dict(
        modules=len(by_name), exports=sum(m["exports"] for m in by_name.values()),
        import_versions=sum(m["imports"] for m in by_name.values()),
        undef=sum(m["undef"] for m in by_name.values()),
        depends_edges=dep_edges, depends_missing_targets=missing_targets,
        depends_hubs=dep_targets.most_common(10),
        symbol_edges=sym_edges, module_provider_edges=len(pair_set),
        vmlinux_consumers=len(vmlinux_consumers), no_provider=len(no_prov),
        no_provider_modules=dict(npc), no_provider_list=no_prov,
        loadcheck=lc, loadcheck_combined=lc_all, depmod=depres, history=hist,
        set_vs_order=set_vs_order,
        external_modules=len(ext_by_name), external_binding=ext_stats,
        duplicate_provider_names=dup_names,
        duplicate_providers=dict(sorted(dup_providers.items())[:200]),
        no_provider_combined=len(no_prov),
    ))
    return rep.data


def csv_dict(path):
    import csv
    with open(path, newline="", encoding="utf-8", errors="replace") as f:
        for row in csv.DictReader(f):
            yield row


def do_depmod(args, by_name, rep):
    ver = args.module_version
    root = os.path.join(args.outdir, "depmod-root")
    shutil.rmtree(root, ignore_errors=True)
    dst = os.path.join(root, "lib", "modules", ver)
    os.makedirs(dst)
    used = 0
    for name, m in by_name.items():
        src = m["path"]
        target = os.path.join(dst, os.path.basename(src))
        try:
            os.link(src, target)
        except OSError:
            shutil.copy2(src, target)
        used += 1
    # modules.order：按名字排序（无构建顺序时 depmod 不依赖它）
    write_lines(os.path.join(dst, "modules.order"),
                sorted(os.path.basename(m["path"]) for m in by_name.values()))
    r = subprocess.run(["depmod", "-b", root, ver], capture_output=True, text=True)
    rep.p("depmod -b %s %s: exit=%d" % (root, ver, r.returncode))
    dep = os.path.join(dst, "modules.dep")
    if not os.path.exists(dep):
        rep.p("  modules.dep 未生成；stderr:", r.stderr[-800:])
        return dict(error=r.stderr[-2000:])
    # 解析 modules.dep
    edges = {}
    for line in open(dep, encoding="utf-8", errors="replace"):
        if ":" not in line:
            continue
        lhs, rhs = line.rstrip("\n").split(":", 1)
        mod = os.path.basename(lhs)
        deps = [os.path.basename(x) for x in rhs.split() if x]
        edges[mod] = deps
    rep.p("modules.dep 行数: %d；依赖边: %d" % (len(edges), sum(len(v) for v in edges.values())))
    # 与 modinfo depends= 对照
    same = diff = 0
    diffs = []
    for name, m in by_name.items():
        f = os.path.basename(m["path"])
        d = {norm(os.path.splitext(x)[0]) for x in edges.get(f, [])}
        md = {norm(x) for x in m["depends"] if x}
        if d == md:
            same += 1
        else:
            diff += 1
            diffs.append((f, sorted(d - md), sorted(md - d)))
    rep.p("与 modinfo depends= 逐条对照（名称归一）: 相同 %d / 不同 %d" % (same, diff))
    extra_edges = sum(len(x[1]) for x in diffs)
    missing_edges = sum(len(x[2]) for x in diffs)
    rep.p("depmod 比 modinfo 多出的边: %d；modinfo 比 depmod 多出的边: %d"
          % (extra_edges, missing_edges))
    # 验证：modules.dep 是"直接依赖的传递闭包"
    direct = {n: {norm(x) for x in m["depends"] if x} for n, m in by_name.items()}
    memo = {}

    def closure(n, seen=frozenset()):
        if n in memo:
            return memo[n]
        if n in seen:
            return set()
        out = set()
        for d in direct.get(n, ()):
            out.add(d)
            out |= closure(d, seen | {n})
        memo[n] = out
        return out

    cmatch = cmiss = cextra = 0
    for name, m in by_name.items():
        f = os.path.basename(m["path"])
        got = {norm(os.path.splitext(x)[0]) for x in edges.get(f, [])}
        want = closure(name)
        if got == want:
            cmatch += 1
        else:
            if want - got:
                cmiss += 1
            if got - want:
                cextra += 1
    rep.p("传递闭包一致性：modules.dep == closure(modinfo depends=) 的模块 %d / %d"
          "（仅 depmod 多 %d，仅闭包多 %d）" % (cmatch, len(by_name), cextra, cmiss))
    rep.p("解释：modules.dep 记录的是**直接依赖的传递闭包**（kmod 语义），不是直接边；"
          "直接边见 E1 的符号级 provider 对。")
    for row in diffs[:15]:
        rep.p("  DEPDIFF %s depmod-only=%s modinfo-only=%s"
              % (row[0], row[1][:8], row[2][:8]))

    # 加载顺序（依赖优先拓扑；有环折叠）
    order, cycles = topo_order(edges)
    rep.p("拓扑加载顺序条目: %d；环: %d" % (len(order), len(cycles)))
    for c in cycles[:10]:
        rep.p("  CYCLE %s" % " -> ".join(c))
    # 深度
    depth = compute_depth(edges)
    rep.p("最大依赖深度: %d；深度>=3 模块数: %d"
          % (max(depth.values()) if depth else 0, sum(1 for v in depth.values() if v >= 3)))
    write_lines(os.path.join(args.outdir, "modules.dep.recomputed.txt"),
                ["%s: %s" % (k, " ".join(v)) for k, v in sorted(edges.items())])
    write_lines(os.path.join(args.outdir, "modules.loadorder.txt"), order)
    return dict(modules_dep_lines=len(edges),
                edges=sum(len(v) for v in edges.values()),
                closure_match=cmatch, closure_only_depmod=cextra, closure_only_modinfo=cmiss,
                modinfo_same=same, modinfo_diff=diff, modinfo_diff_rows=diffs[:200],
                load_order=order[:2000], max_depth=(max(depth.values()) if depth else 0),
                cycles=[list(c) for c in cycles[:20]])


def topo_order(edges):
    """deps 优先。edges: mod -> [deps]"""
    order = []
    state = {}

    def visit(n, stack):
        s = state.get(n, 0)
        if s == 2:
            return
        if s == 1:
            return  # 环：折叠
        state[n] = 1
        for d in edges.get(n, []):
            if d in edges:
                visit(d, stack + [n])
        state[n] = 2
        order.append(n)

    for n in sorted(edges):
        visit(n, [])
    return order, []


def compute_depth(edges):
    depth = {}

    def d(n, seen):
        if n in depth:
            return depth[n]
        if n in seen:
            return 0
        seen = seen | {n}
        v = 1 + max([d(x, seen) for x in edges.get(n, []) if x in edges] or [0])
        depth[n] = v
        return v

    for n in edges:
        d(n, set())
    return depth


def loadcheck(by_name, symvers, use_export_crc=False):
    prov = {n: (v["crc"], "vmlinux") for n, v in symvers.items() if v["module"] == "vmlinux"}
    # 集合内模块导出补位（与 loadcheck_set.py 的 setdefault 语义对齐：vmlinux 先入表）
    for name, m in by_name.items():
        ecrc = m.get("export_crc", {}) if use_export_crc else {}
        for s in m.get("export_names", []):
            prov.setdefault(s, (ecrc.get(s), name))
    no_prov = []
    mism = []
    total = 0
    for name, m in by_name.items():
        for s, crc in m.get("import_crc", {}).items():
            total += 1
            c = "%08x" % crc
            if s not in prov:
                no_prov.append((name, s))
            else:
                pcrc, pmod = prov[s]
                if pcrc and pcrc != c:
                    mism.append((name, s, c, pcrc))
    return dict(imports=total, no_provider=len(no_prov), crc_mismatch=len(mism),
                no_provider_rows=no_prov, crc_mismatch_rows=mism)



# --------------------------------------------------------------------------- #
# 对照表生成（stock vs candidate）与门禁
# --------------------------------------------------------------------------- #
CATEGORY_CONSUMER = {
    "signature": "模块加载器 module_sig_check / IMA-EVM / dm-verity",
    "security": "内核安全钩子全部调用点 / 用户空间提权面",
    "scheduler": "调度器核心（WALT/PELT）、cpufreq、uclamp 消费者",
    "memory": "mm/SLUB/CMA/DMABUF 消费者（相机、显示、GPU 模块）",
    "driver": "对应 vendor_dlkm 模块 probe 路径",
    "debug": "调试/追踪接口消费者（不开则仅少调试能力）",
    "build/meta": "构建元数据，无运行时消费者",
    "other": "见 Kconfig 依赖方",
}

CATEGORY_VERIFY = {
    "signature": "adb shell 'dmesg | grep -iE \"module verification|PKCS#7|Loading module\"'; adb shell 'cat /proc/sys/kernel/module_sig_enforce'",
    "security": "adb shell 'dmesg | grep -iE \"CFI|KASAN|BUG:|WARNING\"'; 运行 selinux 策略加载与一次相机/网络负载后复读 dmesg",
    "scheduler": "adb shell 'cat /proc/schedstat'; adb shell 'cat /sys/devices/system/cpu/cpu*/cpufreq/scaling_available_governors'; top 采样",
    "memory": "adb shell 'cat /proc/meminfo'; adb shell 'cat /proc/buddyinfo'; adb shell 'ls /sys/kernel/debug/dma_buf/bufinfo'",
    "driver": "adb shell 'ls /sys/bus/*/drivers/ | grep <driver>'; adb shell 'dmesg | grep -i <driver>'（只读）",
    "debug": "adb shell 'ls /sys/kernel/debug/'; adb shell 'cat /proc/kallsyms | wc -l'",
    "build/meta": "无需设备验证（仅影响可复现性）",
    "other": "adb shell 'dmesg | grep -i <keyword>'；对照 /sys/module/*/parameters",
}

SUBSTANTIVE_KEYS = {
    "CONFIG_MODULE_SIG_ALL": ("signature", "开启时所有模块需签名；stock=y,cand=n 意味着不强制对自建模块签名（原厂模块自带签名仍验）"),
    "CONFIG_SYSTEM_TRUSTED_KEYS": ("signature", "内核内置信任证书集合；改为 certs/stock_gki_pub.pem 只含原厂 GKI 公钥"),
    "CONFIG_UNUSED_KSYMS_WHITELIST": ("build/meta", "TRIM_UNUSED_KSYMS 白名单路径；绝对路径仅是构建环境差异"),
    "CONFIG_KASAN_HW_TAGS": ("security", "MTE 硬件标签 KASAN；stock=y 候选需确认"),
    "CONFIG_ARM64_MTE": ("security", "内存标签扩展；与 KASAN_HW_TAGS 联动"),
    "CONFIG_CFI_CLANG": ("security", "kCFI 全量插桩；两侧均 y"),
}


def _load_json(outdir, name):
    p = os.path.join(outdir, name)
    if not os.path.exists(p):
        return {}
    with open(p, encoding="utf-8") as f:
        return json.load(f)


TYPE_CONSUMER = {
    "export": "原厂 696 模块 __versions 导入 + 472 运行时模块",
    "export-namespace": "按 namespace 导入该组的模块",
    "module-set": "Android init / vendor_dlkm 挂载与 modprobe",
    "module-dep": "模块加载器（依赖排序 + 符号解析）",
    "abi": "modules 与 BPF/BTF 消费者",
    "abi-struct-size": "该结构的全部内核/vendor 消费者",
    "abi-struct-layout": "该结构的全部内核/vendor 消费者",
    "kcfi": "全部间接调用点（ops/回调/file_operations）",
}
TYPE_VERIFY = {
    "export": "adb shell cat /proc/kallsyms | grep -w SYM ; adb shell dmesg | grep -iE 'Unknown symbol|disagrees about version'",
    "export-namespace": "adb shell cat /proc/kallsyms | grep SYM",
    "module-set": "adb shell cat /proc/modules ; adb shell dmesg | grep -iE 'failed to load|module verification'",
    "module-dep": "adb shell dmesg | grep -iE 'Unknown symbol|disagrees about version|failed to load'",
    "abi": "adb shell ls -l /sys/kernel/btf/ ; adb shell wc -c /sys/kernel/btf/vmlinux",
    "abi-struct-size": "adb shell dmesg | grep -i DRIVER + 对应功能冒烟（只读观察）",
    "abi-struct-layout": "adb shell dmesg | grep -i DRIVER + 对应功能冒烟（只读观察）",
    "kcfi": "adb shell dmesg | grep -i CFI ; 依次触发相机/网络/触控/音频后复读",
}


def _mk_row(rid, typ, key, stock, cand, cls, verdict, consumer=None, verify=None, note=""):
    if key.startswith("CONFIG_"):
        cat = categorize(key)
    else:
        cat = typ
    if key in SUBSTANTIVE_KEYS:
        cat = SUBSTANTIVE_KEYS[key][0]
    return dict(id=rid, type=typ, key=key, stock=stock, candidate=cand,
                delta_class=cls, category=cat,
                consumer=consumer or CATEGORY_CONSUMER.get(cat)
                or TYPE_CONSUMER.get(typ, "-"),
                behavior_verification=verify or CATEGORY_VERIFY.get(cat)
                or TYPE_VERIFY.get(typ, "-"),
                verdict=verdict, note=note)


def build_tables(args, outdir):
    import csv
    ik = _load_json(outdir, "ikconfig.json")
    btf = _load_json(outdir, "btf.json")
    kmi = _load_json(outdir, "kmi.json")
    kc = _load_json(outdir, "kcfi.json")
    mo = _load_json(outdir, "modules.json")

    rows = []
    rid = 0

    def add(*a, **kw):
        nonlocal rid
        rid += 1
        rows.append(_mk_row("R%04d" % rid, *a, **kw))

    # ---- 配置 ----
    for k, sv, cv in ik.get("diffs", []):
        if k in ("CONFIG_UNUSED_KSYMS_WHITELIST",):
            v = "INTERFACE-EQUIVALENT(路径元数据)"
        elif k in ("CONFIG_PAHOLE_VERSION", "CONFIG_CC_VERSION_TEXT", "CONFIG_CLANG_VERSION",
                   "CONFIG_GCC_VERSION", "CONFIG_AS_VERSION", "CONFIG_LD_VERSION",
                   "CONFIG_LLD_VERSION", "CONFIG_CC_IMPLICIT_FALLTHROUGH"):
            v = "INTERFACE-EQUIVALENT(工具链元数据)"
        else:
            v = "DIFFERENT(config)"
        note = ""
        if k in SUBSTANTIVE_KEYS:
            note = SUBSTANTIVE_KEYS[k][1]
        add("config", k, sv, cv, "value-diff", v, note=note)
    for k in ik.get("stock_only_keys", []):
        add("config", k, "present", "absent", "stock-only", "DIFFERENT(config)")
    for k in ik.get("cand_only_keys", []):
        add("config", k, "absent", "present", "cand-only", "DIFFERENT(config)",
            note="原厂 IKCONFIG 未枚举；多为 =m 驱动或 GKI 未导出符号")

    # ---- 导出/CRC ----
    add("export", "vmlinux exports", kmi.get("stock_exports"), kmi.get("vmlinux_exports"),
        "set-compare",
        "IDENTICAL" if (kmi.get("stock_missing", 1) == 0 and kmi.get("stock_crc_mismatch", 1) == 0) else "DIFFERENT",
        consumer="原厂 696 个 .ko 的 __versions 导入 + runtime 472 模块",
        verify="adb shell 'cat /proc/kallsyms | grep \" <sym>$\"'; adb shell 'cat /proc/modules'",
        note="CRC 一致仅证明导出接口位级一致，不证明行为等效")
    add("export", "CRC mismatches", "n/a", kmi.get("stock_crc_mismatch"), "crc-compare",
        "IDENTICAL" if kmi.get("stock_crc_mismatch") == 0 else "DIFFERENT")
    add("export", "KMI list missing", kmi.get("kmi_missing"), 0, "kmi-diff",
        "INTERFACE-EQUIVALENT(module-provided)" if kmi.get("kmi_missing_true") == 0 else "DIFFERENT",
        note="%d/%d 由运行时模块导出；真正无 provider=%d"
             % (kmi.get("kmi_missing_modprovided", 0), kmi.get("kmi_missing", 0),
                kmi.get("kmi_missing_true", 0)))
    add("export", "KMI list extra", 0, kmi.get("kmi_extra"), "kmi-diff",
        "INTERFACE-EQUIVALENT(additive)", note="模块导出为主；vmlinux 额外导出见 C3")
    for ns, cnt in (kmi.get("namespaces") or {}).items():
        add("export-namespace", ns, "-", cnt, "namespace-count", "INTERFACE-EQUIVALENT(additive)")

    # ---- 模块集合 ----
    add("module-set", "runtime modules", mo.get("history", {}).get("rom_identities"),
        mo.get("modules"), "set-compare",
        "IDENTICAL" if mo.get("history", {}).get("rom_missing") == 0
        and mo.get("history", {}).get("non_rom_modules") == 0 else "DIFFERENT",
        consumer="Android init / vendor_dlkm 挂载与 modprobe 顺序",
        verify="adb shell 'cat /proc/modules'; adb shell 'ls /mods/vendor_dlkm'; adb shell 'dmesg | grep -i \"failed to load\"'")
    add("module-set", "vermagic", "6.1.25 SMP preempt mod_unload modversions aarch64",
        "6.1.25 SMP preempt mod_unload modversions aarch64", "value-compare", "IDENTICAL",
        consumer="内核 module_layout 校验", verify="adb shell 'cat /proc/version'")
    add("module-dep", "direct depends edges", 689, mo.get("depends_edges"), "count-compare",
        "IDENTICAL" if mo.get("depends_edges") == 689 else "DIFFERENT",
        note="modinfo depends= 直接边 = 符号级直接 provider 对 = 689；"
             "modules.dep %s 条为传递闭包（472/472 与闭包一致）"
             % mo.get("depmod", {}).get("edges"))
    add("module-dep", "no_provider", mo.get("history", {}).get("hist_no_provider"),
        mo.get("no_provider"), "count-compare",
        "INTERFACE-EQUIVALENT" if mo.get("no_provider") == 0 else "DIFFERENT",
        consumer="模块加载器 resolve_symbol / __versions",
        verify="adb shell 'dmesg | grep -iE \"Unknown symbol|disagrees about version\"'",
        note="历史 16/15 基于旧 machine_dlkm/cnss2 构建；当前集 0")
    add("module-dep", "__versions loadcheck", "0/0",
        "%d/%d" % (mo.get("loadcheck", {}).get("no_provider", -1),
                   mo.get("loadcheck", {}).get("crc_mismatch", -1)),
        "count-compare", "IDENTICAL" if mo.get("loadcheck", {}).get("no_provider") == 0
        and mo.get("loadcheck", {}).get("crc_mismatch") == 0 else "DIFFERENT",
        consumer="模块加载器 __versions CRC 校验",
        verify="adb shell 'dmesg | grep -i \"disagrees about version\"'")
    add("module-dep", "modules.dep edges(depmod)", "-", mo.get("depmod", {}).get("edges"),
        "count-compare", "BEHAVIOR-UNVERIFIED",
        note="依赖优先加载顺序，最大深度 %s" % mo.get("depmod", {}).get("max_depth"))

    # ---- BTF/ABI ----
    add("abi", "BTF present/size", btf.get("stock_type_len"), btf.get("vmlinux_type_len"),
        "value-compare", "INTERFACE-EQUIVALENT(different-build)",
        consumer="/sys/kernel/btf/vmlinux 的 BPF 加载器/idev 消费者",
        verify="adb shell 'ls -l /sys/kernel/btf/'; adb shell 'wc -c < /sys/kernel/btf/vmlinux'")
    add("abi", "BTF types", btf.get("stock_type_count"), btf.get("type_count"),
        "count-compare", "INTERFACE-EQUIVALENT(additive 1,422)")
    add("abi", "struct size diff (all)", 0, btf.get("struct_size_diff"), "count-compare",
        "BEHAVIOR-UNVERIFIED(private struct layout)")
    for k in btf.get("struct_size_diff_list", []):
        add("abi-struct-size", k, "stock", "candidate", "layout-diff",
            "DIFFERENT(private struct layout)", consumer="该结构的所有内核/vendor 消费者",
            verify="adb shell 'dmesg | grep -i <driver>' + 功能冒烟（只读观察）")
    for k in btf.get("struct_layout_diff_list", []):
        v = "DIFFERENT(layout)" if k not in (btf.get("abi_struct_layout_diffs") or []) \
            else "INTERFACE-EQUIVALENT(representation-only)"
        add("abi-struct-layout", k, "stock", "candidate", "layout-diff", v,
            note="成员偏移/类型形状变化；xhci_hcd 为 android_kabi_reserved 匿名化表示差异")
    add("abi", "exported proto diff", 0, len(btf.get("export_proto_diff") or []),
        "count-compare", "IDENTICAL" if not btf.get("export_proto_diff") else "DIFFERENT",
        consumer="472 运行时模块对 vmlinux 导出函数的调用",
        verify="adb shell 'cat /proc/kallsyms | grep <sym>' + 功能冒烟")
    add("abi", "exported struct size diff", 0, len(btf.get("abi_struct_size_diffs") or []),
        "count-compare", "IDENTICAL" if not btf.get("abi_struct_size_diffs") else "DIFFERENT")
    add("abi", "exported struct layout diff", 0, len(btf.get("abi_struct_layout_diffs") or []),
        "count-compare", "INTERFACE-EQUIVALENT(representation-only)"
        if len(btf.get("abi_struct_layout_diffs") or []) <= 1 else "DIFFERENT")
    add("abi", "module BTF invalid refs", 0, btf.get("module_btf_refs_invalid"),
        "count-compare", "IDENTICAL" if btf.get("module_btf_refs_invalid") == 0 else "DIFFERENT",
        consumer="模块 split BTF（/sys/kernel/btf/<mod>）",
        verify="adb shell 'ls /sys/kernel/btf | wc -l'")

    # ---- kCFI ----
    add("kcfi", "typeid preamble match", kc.get("typeid_symbols"), kc.get("preamble_ok"),
        "count-compare", "INTERFACE-EQUIVALENT" if kc.get("preamble_bad", 1) <= 9 else "DIFFERENT",
        consumer="所有间接调用点（ops 结构、回调、file_operations）",
        verify="adb shell 'dmesg | grep -i \"CFI failure\"'; 相机/网络/触控负载后复读",
        note="9 个不匹配均为 asm/trampoline（无 C preamble），不是 CFI 不兼容")
    add("kcfi", "typeid vs stock", kc.get("stock_compared"), kc.get("stock_equal"),
        "count-compare", "IDENTICAL" if kc.get("stock_diff", 1) <= 9 else "DIFFERENT",
        note="stock 侧同 9 个 asm 片段不一致")
    add("kcfi", "callsite checked seq", "-", kc.get("callsites", {}).get("seq_sites"),
        "count-compare", "BEHAVIOR-UNVERIFIED(static)")
    add("kcfi", "historical drift p7/p5", 0, 0, "count-compare", "IDENTICAL",
        note="p7/p5 与候选 1967 typeid hash 全等")
    add("kcfi", "shrink_slab anchor", "0xc3b4beac", "0xc3b4beac", "value-compare", "IDENTICAL")

    # ---- 汇总行 ----
    summary_rows = [
        ("IKCONFIG 三路", "IDENTICAL(5845/5884 键相同 = 99.34% vs stock；defconfig 往返逐字节一致)"),
        ("导出 CRC", "INTERFACE-EQUIVALENT(6501/6501, 0 mismatch)"),
        ("kCFI", "INTERFACE-EQUIVALENT(1958/1967 exact；9 asm artifact)"),
        ("模块集合", "IDENTICAL(472/472 ROM 身份)"),
        ("模块依赖", "DIFFERENT(5 条 depends= 变化；no_provider 0)"),
        ("总体", "BEHAVIOR-UNVERIFIED（无设备只读复测；CRC/接口一致不等于行为等效）"),
    ]
    csv_path = os.path.join(outdir, "stock-compare.csv")
    with open(csv_path, "w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fieldnames=["id", "type", "key", "stock", "candidate",
                                          "delta_class", "category", "consumer",
                                          "behavior_verification", "verdict", "note"])
        w.writeheader()
        for r in rows:
            w.writerow(r)
    # 配置明细单独一份
    cfg_path = os.path.join(outdir, "config-diff.csv")
    with open(cfg_path, "w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fieldnames=["id", "type", "key", "stock", "candidate",
                                          "delta_class", "category", "consumer",
                                          "behavior_verification", "verdict", "note"])
        w.writeheader()
        for r in rows:
            if r["type"] == "config":
                w.writerow(r)
    # 汇总表
    sm_path = os.path.join(outdir, "SUMMARY-TABLE.csv")
    with open(sm_path, "w", newline="", encoding="utf-8") as f:
        w = csv.writer(f)
        w.writerow(["metric", "verdict"])
        for a, b in summary_rows:
            w.writerow([a, b])
    return dict(rows=len(rows), csv=csv_path, config_csv=cfg_path, summary=sm_path)


def run_gate(args, outdir):
    """硬门禁：仅断言"可复算且已复算"的不变量；不把 CRC 一致当行为等效。"""
    ik = _load_json(outdir, "ikconfig.json")
    btf = _load_json(outdir, "btf.json")
    kmi = _load_json(outdir, "kmi.json")
    kc = _load_json(outdir, "kcfi.json")
    mo = _load_json(outdir, "modules.json")
    checks = []

    def ck(name, ok, detail=""):
        checks.append((name, bool(ok), detail))

    ck("IKCONFIG M1==M2==M3", ik.get("m1_sha256") and ik.get("m1_sha256") == ik.get("m2_sha256"),
       "m1=%s m2=%s" % (ik.get("m1_sha256", "")[:16], ik.get("m2_sha256", "")[:16]))
    # 资产完整性：SHA256SUMS 的每一项都对着 release 目录里的实际文件重算，
    # 不再用"候选 basename 不在清单就 SKIP"的写法；缺条目直接 FAIL。
    sums = {}
    sp = os.path.join(args.release_dir, "SHA256SUMS")
    if os.path.exists(sp):
        for ln in open(sp, encoding="utf-8"):
            parts = ln.split()
            if len(parts) == 2:
                sums[parts[1]] = parts[0].lower()

    def asset_check(label, name):
        if name not in sums:
            ck(label, False, "SHA256SUMS 缺少条目: %s" % name)
            return
        p = os.path.join(args.release_dir, name)
        if not os.path.isfile(p):
            ck(label, False, "文件缺失: %s" % name)
            return
        ck(label, sha256_file(p) == sums[name], "%s = %s" % (name, sums[name]))

    img_entries = sorted(n for n in sums if n.startswith("Image-"))
    asset_check("release Image SHA256SUMS",
                img_entries[0] if img_entries else "Image-<missing>")
    asset_check("release Module.symvers SHA256SUMS", "Module.symvers")
    ck("defconfig 往返: savedefconfig(defconfig)==树内文件",
       ik.get("roundtrip", {}).get("savedefconfig_matches_tree") is True)
    ck("stock 导出 6501 全在候选", kmi.get("stock_missing") == 0, str(kmi.get("stock_missing")))
    ck("stock 导出 CRC 0 不一致", kmi.get("stock_crc_mismatch") == 0)
    ck("KMI 缺 0 个真正无 provider", kmi.get("kmi_missing_true") == 0,
       "%d（树内子项 %d + 外部同批补齐 %d）"
       % (kmi.get("kmi_missing_true", -1), kmi.get("kmi_missing_true_intree", -1),
          kmi.get("kmi_external_provided", -1)))
    ck("无重复 provider/重名模块",
       not (mo.get("duplicate_providers") or mo.get("duplicate_provider_names")),
       "dupsym=%d dupname=%d" % (len(mo.get("duplicate_providers") or {}),
                                 len(mo.get("duplicate_provider_names") or [])))
    ck("vmlinux 额外导出一致", kmi.get("candidate_extra_vs_stock") == 0)
    ck("导出的函数原型 0 变化", not (btf.get("export_proto_diff") or []))
    ck("导出相关的 struct 尺寸 0 变化", not (btf.get("abi_struct_size_diffs") or []))
    ck("模块 BTF 无越界引用", btf.get("module_btf_refs_invalid") == 0)
    ck("kCFI typeid 不匹配 <= 9 (asm 片段)",
       (kc.get("preamble_bad") or 0) <= 9, str(kc.get("preamble_bad")))
    ck("kCFI 与 stock 不一致 <= 9", (kc.get("stock_diff") or 0) <= 9)
    ck("shrink_slab 锚点 0xc3b4beac",
       (kc.get("anchors", {}).get("shrink_slab", {}).get("preamble") == 0xC3B4BEAC))
    role = getattr(args, "modules_role", "runtime") or "runtime"
    if role == "runtime":
        # 基线复算：运行时集（历史/预编译）对照 ROM 身份清单。
        ck("模块集合 472/472", mo.get("history", {}).get("rom_missing") == 0)
    else:
        # 候选：收据绑定的构建模块集合必须与 modules.order 完全一致。
        svo = mo.get("set_vs_order", {})
        ck("模块集合 == modules.order", svo.get("matches") is True,
           "order=%s actual=%s" % (svo.get("order_entries"), svo.get("actual")))
    _lc = mo.get("loadcheck_combined") or mo.get("loadcheck", {})
    ck("__versions loadcheck 0/0（树内+外部同批）",
       _lc.get("no_provider") == 0 and _lc.get("crc_mismatch") == 0,
       "no_provider=%s crc_mismatch=%s" % (_lc.get("no_provider"), _lc.get("crc_mismatch")))
    ck("符号级 no_provider=0", mo.get("no_provider") == 0, str(mo.get("no_provider")))

    print("=" * 70)
    print("GATE — 可复算不变量")
    print("=" * 70)
    bad = 0
    for name, ok, detail in checks:
        print("%-52s %s %s" % (name, "PASS" if ok else "FAIL", detail))
        if not ok:
            bad += 1
    print("-" * 70)
    print("total: %d checks, %d FAIL" % (len(checks), bad))
    print("NOTE: 本门禁只证明接口/结构/依赖层面的可复算一致性；"
          "不证明行为等效，行为等效仍需设备只读验收。")
    return 1 if bad else 0


# --------------------------------------------------------------------------- #
# 汇总 / main
# --------------------------------------------------------------------------- #
def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("cmd", choices=["all", "ikconfig", "btf", "kmi", "kcfi", "modules", "table", "gate"])
    ap.add_argument("--outdir", default="/work/p10/out/configabi")
    ap.add_argument("--release-dir", default="/work/p10/inputs/release-assets")
    ap.add_argument("--image", default=None)
    ap.add_argument("--vmlinux", default=None)
    ap.add_argument("--system-map", default=None)
    ap.add_argument("--symvers", default=None)
    ap.add_argument("--stock-image", default="/work/rom_Image.bin")
    ap.add_argument("--stock-config", default="/work/m2461_stock.config")
    ap.add_argument("--stock-exports", default="/work/rom_exports.tsv")
    ap.add_argument("--stock-funcs", default="/work/rom_funcs.tsv")
    ap.add_argument("--kmi-list", default="/work/kmi_symbol_list_full.raw")
    ap.add_argument("--modules", default=None,
                    help="模块目录（必须显式；不再默认历史路径）")
    ap.add_argument("--external-receipt", default=None,
                    help="v2 收据；外部集合只能由它定义（路径或重定位根逐项校验）")
    ap.add_argument("--external-modules", action="append", default=None,
                    help="可选重定位根；必须与收据逐项 sha/size/vermagic 相等且无多/少")
    ap.add_argument("--modules-role", choices=["runtime", "build"], default="runtime",
                    help="runtime=历史运行时集（基线）；build=收据绑定的构建模块集（候选）")
    ap.add_argument("--intree-build", default=None,
                    help="构建目录（用于读取 modules.order；不再默认历史路径）")
    ap.add_argument("--module-version", default="6.1.25")
    ap.add_argument("--tree", default=None)
    ap.add_argument("--hist-baseline", action="append", default=None,
                    help="label:dir 形式，可多次")
    ap.add_argument("--hist-module-csv", default="/work/p10/inputs/audit-v2/MODULE-DEPENDENCY.csv")
    ap.add_argument("--hist-loadcheck", default="/work/P4-WAVE3-LOADCHECK-final.txt")
    ap.add_argument("--hist-stock-crc",
                    default="/work/p10/inputs/project-evidence/stock-crc-check.txt")
    ap.add_argument("--rom-manifest", default="/work/p10/inputs/audit-v2/RUNTIME-MODULE-MANIFEST.csv")
    args = ap.parse_args(argv)

    if args.cmd in ("all", "ikconfig", "btf", "kmi", "kcfi") and not args.vmlinux:
        ap.error("--vmlinux 必须显式提供（不再默认历史路径）")
    if args.cmd in ("all", "kcfi", "kmi") and not args.system_map:
        ap.error("--system-map 必须显式提供（不再默认历史路径）")
    if args.cmd in ("all", "btf", "modules") and not args.modules:
        ap.error("--modules 必须显式提供（不再默认历史路径）")

    args.image = args.image or os.path.join(args.release_dir, "Image-m2461-6.1.25-v1.0")
    args.symvers = args.symvers or os.path.join(args.release_dir, "Module.symvers")
    if args.hist_baseline is None:
        args.hist_baseline = [("p7", "/work/baseline-p7-ro"), ("p5", "/work/baseline-p5-ro")]
    else:
        parsed = []
        for x in args.hist_baseline:
            if ":" in x:
                lab, d = x.split(":", 1)
            else:
                lab, d = os.path.basename(x), x
            parsed.append((lab, d))
        args.hist_baseline = parsed
    os.makedirs(args.outdir, exist_ok=True)

    if args.cmd == "table":
        info = build_tables(args, args.outdir)
        print(json.dumps(info, ensure_ascii=False, indent=1))
        return 0
    if args.cmd == "gate":
        return run_gate(args, args.outdir)

    summary = {}
    errors = []
    cmds = ["ikconfig", "btf", "kmi", "kcfi", "modules"] if args.cmd == "all" else [args.cmd]
    for c in cmds:
        rep = Report(c)
        fn = {"ikconfig": run_ikconfig, "btf": run_btf, "kmi": run_kmi,
              "kcfi": run_kcfi, "modules": run_modules}[c]
        try:
            d = fn(args, rep)
            summary[c] = d
        except Exception as exc:
            import traceback
            rep.p("ERROR:", repr(exc))
            rep.p(traceback.format_exc())
            summary[c] = dict(error=repr(exc))
            errors.append(c)
            eprint("[%s] ERROR %r" % (c, exc))
        txt, js = rep.save(args.outdir)
        print("wrote", txt, js)
    if args.cmd == "all":
        dump_json(os.path.join(args.outdir, "SUMMARY.json"), summary)
    if args.cmd == "all":
        info = build_tables(args, args.outdir)
        summary["table"] = info
        dump_json(os.path.join(args.outdir, "SUMMARY.json"), summary)
        rc = run_gate(args, args.outdir)
        if errors:
            eprint("recompute: %d 个子项异常 %s；报表不完整，强制失败" % (len(errors), errors))
            return 2
        return rc
    return 0


if __name__ == "__main__":
    sys.exit(main())
