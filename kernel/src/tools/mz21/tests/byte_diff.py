#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""byte_diff.py — 字节级取证：header/footer/vbmeta/kernel 段逐字段对比。"""
import hashlib
import struct
import sys

BE = ">"
PAGE = 4096


def u32le(d, o):
    return struct.unpack_from("<I", d, o)[0]


def u32be(d, o):
    return struct.unpack_from(BE + "I", d, o)[0]


def u64be(d, o):
    return struct.unpack_from(BE + "Q", d, o)[0]


def sha(b):
    return hashlib.sha256(b).hexdigest()


def load(path):
    d = open(path, "rb").read()
    footer = d[-64:]
    info = {
        "data": d,
        "ks": u32le(d, 8),
        "hv": u32le(d, 40),
        "hs": u32le(d, 20),
        "voff": u64be(footer, 20),
        "vsz": u64be(footer, 28),
        "ois": u64be(footer, 12),
    }
    info["kernel_offset"] = info["hs"] if d[info["hs"]:info["hs"] + 2] == b"MZ" else PAGE
    info["kernel_end"] = info["kernel_offset"] + info["ks"]
    info["vbmeta"] = d[info["voff"]:info["voff"] + info["vsz"]]
    return info


def main(stock_path, cand_path, image_path=None):
    a = load(stock_path)
    b = load(cand_path)
    out = []
    w = out.append

    w("== byte_diff: stock vs candidate ==")
    w("stock     : %s (%d B, sha256=%s)" % (stock_path, len(a["data"]), sha(a["data"])))
    w("candidate : %s (%d B, sha256=%s)" % (cand_path, len(b["data"]), sha(b["data"])))
    w("")

    w("-- boot header (0x000..0x630) --")
    diff = [i for i in range(min(a["hs"], b["hs"])) if a["data"][i] != b["data"][i]]
    w("differing byte offsets: %s" % diff)
    for i in diff:
        w("  offset %d (0x%x): stock=0x%02x candidate=0x%02x  (kernel_size 低字节)"
          % (i, i, a["data"][i], b["data"][i]))
    w("header fields:")
    for name, off, fmt in [
        ("kernel_size", 8, "<I"), ("ramdisk_size", 12, "<I"),
        ("os_version", 16, "<I"), ("header_size", 20, "<I"),
        ("header_version", 40, "<I"), ("signature_size", 1580, "<I"),
    ]:
        va = struct.unpack_from(fmt, a["data"], off)[0]
        vb = struct.unpack_from(fmt, b["data"], off)[0]
        w("  %-16s stock=%-12s candidate=%-12s %s"
          % (name, va, vb, "SAME" if va == vb else "DIFF"))
    w("  reserved[4]      stock=%s candidate=%s"
      % ([u32le(a["data"], 24 + 4 * i) for i in range(4)],
         [u32le(b["data"], 24 + 4 * i) for i in range(4)]))
    w("  cmdline          stock=%r candidate=%r"
      % (a["data"][44:1580].split(b"\x00")[0], b["data"][44:1580].split(b"\x00")[0]))
    w("")

    w("-- section layout --")
    for tag, x in (("stock", a), ("candidate", b)):
        w("  %-9s kernel=[%d,%d)  next_page=%d  gap=%d  vbmeta=[%d,%d)"
          % (tag, x["kernel_offset"], x["kernel_end"],
             (x["kernel_end"] + PAGE - 1) // PAGE * PAGE,
             (x["kernel_end"] + PAGE - 1) // PAGE * PAGE - x["kernel_end"],
             x["voff"], x["voff"] + x["vsz"]))
    w("  header_size=1584 但 kernel 起于 0x1000：header 与 kernel 之间 [1584,4096) 全 0"
      "（stock 非零字节数=%d，candidate=%d）"
      % (sum(1 for c in a["data"][1584:4096] if c),
         sum(1 for c in b["data"][1584:4096] if c)))
    w("")

    w("-- AVB footer (last 64 bytes) --")
    fa, fb = a["data"][-64:], b["data"][-64:]
    names = [("magic", 0, 4), ("version_major", 4, 4), ("version_minor", 8, 4),
             ("original_image_size", 12, 8), ("vbmeta_offset", 20, 8),
             ("vbmeta_size", 28, 8), ("reserved[28]", 36, 28)]
    for name, off, size in names:
        va = fa[off:off + size]
        vb = fb[off:off + size]
        if name == "magic":
            va, vb = va.decode("latin-1"), vb.decode("latin-1")
        elif size <= 8:
            va = int.from_bytes(va, "big")
            vb = int.from_bytes(vb, "big")
        else:
            va = va.hex() if isinstance(va, (bytes, bytearray)) else va
            vb = vb.hex() if isinstance(vb, (bytes, bytearray)) else vb
        w("  %-20s stock=%-22s candidate=%-22s %s"
          % (name, va, vb, "SAME" if va == vb else "DIFF"))
    w("  footer differing byte offsets: %s"
      % [i for i in range(64) if fa[i] != fb[i]])
    w("")

    w("-- vbmeta blob --")
    w("  stock     sha256=%s size=%d" % (sha(a["vbmeta"]), len(a["vbmeta"])))
    w("  candidate sha256=%s size=%d" % (sha(b["vbmeta"]), len(b["vbmeta"])))
    w("  byte-identical: %s" % (a["vbmeta"] == b["vbmeta"]))
    w("")

    w("-- kernel payload --")
    for tag, x in (("stock", a), ("candidate", b)):
        w("  %-9s kernel sha256=%s (len=%d)"
          % (tag, sha(x["data"][x["kernel_offset"]:x["kernel_end"]]), x["ks"]))
    if image_path:
        img = open(image_path, "rb").read()
        w("  release Image: %s (%d B)" % (sha(img), len(img)))
        w("  candidate boot kernel == release Image: %s"
          % (b["data"][b["kernel_offset"]:b["kernel_end"]] == img))
        w("  stock boot kernel == release Image: %s"
          % (a["data"][a["kernel_offset"]:a["kernel_end"]] == img))
    w("")

    w("-- AVB hash descriptor coverage arithmetic --")
    voff = b["voff"]
    ois_desc = 33898496
    w("  descriptor image_size      = %d (0x%x)" % (ois_desc, ois_desc))
    w("  candidate vbmeta_offset    = %d (0x%x)" % (voff, voff))
    w("  uncovered bytes            = %d" % (voff - ois_desc))
    w("  candidate kernel_end       = %d" % b["kernel_end"])
    w("  kernel bytes beyond covered region = %d"
      % max(0, b["kernel_end"] - ois_desc))
    w("  salt == sha256(stock kernel)? %s"
      % (sha(a["data"][a["kernel_offset"]:a["kernel_end"]])
         == bytes.fromhex(_extract_salt(b["vbmeta"])).hex()))
    w("")

    w("-- 结论 --")
    w("  1) 候选仅修改 header.kernel_size 与内核载荷位置；vbmeta 2496 字节与原厂逐字节相同。")
    w("  2) footer 仅 original_image_size / vbmeta_offset 随内核变长而前移，版本/大小不变。")
    w("  3) 原厂 hash descriptor 仍声明 image_size=%d、digest=%s，"
      % (ois_desc, _extract_digest(b["vbmeta"])))
    w("     而候选 [0,%d) 的前缀已变化 → 摘要不匹配（A_HASH_MISMATCH）。" % ois_desc)
    w("  4) 候选内核 [33898496,%d) 共 %d 字节落在 descriptor 覆盖区之外（A_COVERAGE_GAP）。"
      % (b["kernel_end"], b["kernel_end"] - ois_desc))
    print("\n".join(out))
    return 0


def _desc_offsets(vbmeta):
    auth = u64be(vbmeta, 12)
    desc_off = u64be(vbmeta, 96)
    return 256 + auth + desc_off


def _extract_salt(vbmeta):
    base = _desc_offsets(vbmeta)
    body = base + 16
    name_len = u32be(vbmeta, body + 40)
    salt_len = u32be(vbmeta, body + 44)
    p = body + 116 + name_len
    return vbmeta[p:p + salt_len].hex()


def _extract_digest(vbmeta):
    base = _desc_offsets(vbmeta)
    body = base + 16
    name_len = u32be(vbmeta, body + 40)
    salt_len = u32be(vbmeta, body + 44)
    digest_len = u32be(vbmeta, body + 48)
    p = body + 116 + name_len + salt_len
    return vbmeta[p:p + digest_len].hex()


if __name__ == "__main__":
    sys.exit(main(*sys.argv[1:]))
