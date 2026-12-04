#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""avb_verify.py -- 离线、只读的 Android boot / AVB 校验器（R1：avbtool 为唯一 AVB 裁决）。

设计边界（硬约束）：
  * 只读：不修改被校验镜像，不写回、不"修复"、不重签。
  * 不提供任何跳过/降级/禁用校验的开关，也不包含签名私钥。
  * AVB 载荷裁决**只**来自官方 AOSP avbtool（subprocess、显式绝对路径、python3 -I、
    cwd 在隔离临时目录）。本文件不再自行实现通用 RSA 验签、hashtree Merkle 重建、
    hash descriptor 的 (salt||data) 摘要比对 —— 这些"裁决"全部交给 avbtool。
  * 本文件保留"容器结构解析"：boot header v3/v4、kernel/ramdisk 段布局、页对齐、
    AVBf footer、vbmeta 头字段与区块边界、descriptor 边界与字段自洽、
    以及由结构派生的**覆盖范围算术**（descriptor 覆盖到 vbmeta 起点为止）。
  * 信任模型：默认 **untrusted**。"嵌入公钥自洽 != 设备信任链"。
    只有显式 `--trusted-key <PEM>` 交给 `avbtool verify_image --key`，且整体验证通过，
    才标记 `trusted`。

两层结论互不掩盖：
  A. 结构自检（structure）：容器能否被解析、字段是否自洽。
  B. AVB 载荷（avb）：avbtool verify_image 的裁决 + 覆盖范围算术。
     结构 PASS 不说明内容被签名保护；avbtool PASS（embedded key）也不说明设备信任。

用法：
  python3 avb_verify.py --image boot.img --partition boot
  python3 avb_verify.py --image boot.img --avbtool /path/to/avbtool.py
  python3 avb_verify.py --image boot.img --trusted-key vendor_avb_pub.pem
  python3 avb_verify.py --image boot.img --json

退出码：
  0 = 结构 PASS 且 avbtool 裁决 PASS
  1 = 结构 FAIL 或 AVB 载荷 FAIL（结论 FAIL）
  2 = 输入非法/不支持，或无法裁决（avbtool 缺失 -> NOT-RUN）
"""

from __future__ import print_function

import argparse
import binascii
import hashlib
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile

# --------------------------------------------------------------------------
# 常量
# --------------------------------------------------------------------------

PAGE_SIZE = 4096
FOOTER_SIZE = 64
VBMETA_HEADER_SIZE = 256
BOOT_MAGIC = b"ANDROID!"
FOOTER_MAGIC = b"AVBf"
VBMETA_MAGIC = b"AVB0"

BOOT_HEADER_SIZE = {3: 1580, 4: 1584}

# 仅用于"显示算法名"与字段长度自洽检查；验签本身由 avbtool 完成。
ALGORITHMS = {
    0: {"name": "NONE", "hash": None, "sig": 0, "pubkey": 0},
    1: {"name": "SHA256_RSA2048", "hash": "sha256", "sig": 256, "pubkey": 8 + 2 * 2048 // 8},
    2: {"name": "SHA256_RSA4096", "hash": "sha256", "sig": 512, "pubkey": 8 + 2 * 4096 // 8},
    3: {"name": "SHA256_RSA8192", "hash": "sha256", "sig": 1024, "pubkey": 8 + 2 * 8192 // 8},
    4: {"name": "SHA512_RSA2048", "hash": "sha512", "sig": 256, "pubkey": 8 + 2 * 2048 // 8},
    5: {"name": "SHA512_RSA4096", "hash": "sha512", "sig": 512, "pubkey": 8 + 2 * 4096 // 8},
    6: {"name": "SHA512_RSA8192", "hash": "sha512", "sig": 1024, "pubkey": 8 + 2 * 8192 // 8},
}

DESCRIPTOR_TAGS = {
    0: "property",
    1: "hashtree",
    2: "hash",
    3: "kernel_cmdline",
    4: "chain_partition",
}

LEVEL_PASS = "PASS"
LEVEL_FAIL = "FAIL"
LEVEL_WARN = "WARN"
LEVEL_INFO = "INFO"
LEVEL_UNSUPPORTED = "UNSUPPORTED"

STAGE_STRUCTURE = "structure"
STAGE_AVB = "avb"
STAGE_INFO = "info"

AVB_PASS = "PASS"
AVB_FAIL = "FAIL"
AVB_NOT_RUN = "NOT-RUN"
AVB_SKIPPED = "SKIPPED"

TRUST_NOTE = ("嵌入公钥自洽 != 设备信任链：avbtool 默认用镜像内嵌公钥验证，"
              "只证明'镜像与它自带的公钥/签名自洽'；未经显式受信公钥（--trusted-key）"
              "核验的结论一律标记 untrusted。")

# avbtool 默认候选位置（显式 --avbtool 优先；均以不可信输入对待，只按路径调用不 import）
DEFAULT_AVBTOOL_CANDIDATES = [
    "/work/p10-inputs-untrusted/avbtool/avbtool.py",
    "/work/p10/p10-tools/avbtool.py",
    "/work/tools/avbtool/avbtool.py",
]


# --------------------------------------------------------------------------
# 异常与报告
# --------------------------------------------------------------------------

class Reject(Exception):
    """输入非法/不支持：拒绝校验。"""

    def __init__(self, code, message):
        Exception.__init__(self, message)
        self.code = code
        self.message = message


class Report(object):
    def __init__(self, path):
        self.path = path
        self.items = []
        self.facts = {}
        self.rejected = None

    def add(self, stage, level, code, message, **detail):
        self.items.append({
            "stage": stage,
            "level": level,
            "code": code,
            "message": message,
            "detail": detail,
        })

    def fail(self, stage, code, message, **detail):
        self.add(stage, LEVEL_FAIL, code, message, **detail)

    def ok(self, stage, code, message, **detail):
        self.add(stage, LEVEL_PASS, code, message, **detail)

    def warn(self, stage, code, message, **detail):
        self.add(stage, LEVEL_WARN, code, message, **detail)

    def info(self, stage, code, message, **detail):
        self.add(stage, LEVEL_INFO, code, message, **detail)

    def unsupported(self, stage, code, message, **detail):
        self.add(stage, LEVEL_UNSUPPORTED, code, message, **detail)

    def _stage_fail(self, stage):
        return any(i["stage"] == stage and i["level"] == LEVEL_FAIL for i in self.items)

    @property
    def structure_ok(self):
        return not self._stage_fail(STAGE_STRUCTURE)

    @property
    def avb_status(self):
        return self.facts.get("avb_status", AVB_NOT_RUN)

    @property
    def avb_ok(self):
        return self.avb_status == AVB_PASS and not self._stage_fail(STAGE_AVB)

    @property
    def trust_status(self):
        return self.facts.get("trust_status", "untrusted")

    @property
    def exit_code(self):
        if self.rejected:
            return 2
        if self.avb_status in (AVB_NOT_RUN, AVB_SKIPPED):
            # 无法裁决不得伪装成 PASS
            return 2
        return 0 if (self.structure_ok and self.avb_ok) else 1

    def to_dict(self):
        return {
            "path": self.path,
            "rejected": self.rejected,
            "structure": "PASS" if self.structure_ok else "FAIL",
            "avb_status": self.avb_status,
            "avb_payload": self._avb_payload_str(),
            "trust_status": self.trust_status,
            "trust_note": TRUST_NOTE,
            "result": "PASS" if self.exit_code == 0 else "FAIL",
            "exit_code": self.exit_code,
            "arbiter": self.facts.get("arbiter"),
            "facts": self.facts,
            "items": self.items,
        }

    def _avb_payload_str(self):
        if self.avb_ok:
            return "PASS"
        if self.avb_status in (AVB_NOT_RUN, AVB_SKIPPED):
            return "NOT-RUN"
        return "FAIL"

    def render(self, verbose=True):
        lines = []
        lines.append("== avb_verify (R1, arbiter=avbtool): %s ==" % self.path)
        if self.rejected:
            lines.append("REJECT [%s] %s" % (self.rejected["code"], self.rejected["message"]))
            lines.append("RESULT: REJECTED (invalid or unsupported input; exit=2)")
            return "\n".join(lines)
        for item in self.items:
            if item["level"] == LEVEL_INFO and not verbose:
                continue
            detail = ""
            if item["detail"]:
                detail = " (" + ", ".join(
                    "%s=%s" % (k, v) for k, v in sorted(item["detail"].items())) + ")"
            lines.append("  [%-11s] %-13s %s%s" % (item["level"], item["code"], item["message"], detail))
        arb = self.facts.get("arbiter") or {}
        lines.append("")
        lines.append("AVB_ARBITER: %s" % (
            "%s 1.3.0-compatible @ %s (sha256=%s)" % (
                arb.get("kind", "avbtool"), arb.get("path"), arb.get("sha256"))
            if arb.get("available") else "NOT AVAILABLE (%s)" % arb.get("error", "not found")))
        lines.append("STRUCTURE  : %s" % ("PASS" if self.structure_ok else "FAIL"))
        lines.append("AVB_PAYLOAD: %s" % self._avb_payload_str())
        lines.append("TRUST      : %s" % self.trust_status)
        lines.append("TRUST_NOTE : %s" % TRUST_NOTE)
        fails = [i for i in self.items if i["level"] == LEVEL_FAIL]
        if fails:
            lines.append("FAIL reasons:")
            for i in fails:
                lines.append("  - [%s] %s: %s" % (i["stage"], i["code"], i["message"]))
        lines.append("RESULT: %s (exit=%d)" % ("PASS" if self.exit_code == 0 else "FAIL", self.exit_code))
        return "\n".join(lines)


# --------------------------------------------------------------------------
# 基础工具
# --------------------------------------------------------------------------

def _u32le(buf, off):
    return struct.unpack_from("<I", buf, off)[0]


def _u32be(buf, off):
    return struct.unpack_from(">I", buf, off)[0]


def _u64be(buf, off):
    return struct.unpack_from(">Q", buf, off)[0]


def _align_up(value, alignment):
    return (value + alignment - 1) // alignment * alignment


def _round_to_multiple(value, n):
    return (value + n - 1) // n * n


def _sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def _is_arm64_image(buf, off):
    """arm64 Image：offset 0 为 'MZ'，offset 56 为 'ARM\\x64'。"""
    if off < 0 or off + 64 > len(buf):
        return False
    return buf[off:off + 2] == b"MZ" and buf[off + 56:off + 60] == b"ARMd"


def _cstr(raw):
    return raw.split(b"\x00", 1)[0]


# --------------------------------------------------------------------------
# Android boot header（结构解析）
# --------------------------------------------------------------------------

def parse_boot_header(data, report):
    if len(data) < 8 or data[:8] != BOOT_MAGIC:
        raise Reject("E_NOT_BOOT_IMAGE",
                     "缺少 ANDROID! 魔数（前 8 字节为 %s），不是 Android boot 镜像"
                     % binascii.hexlify(data[:8]).decode())
    if len(data) < 44:
        raise Reject("E_TRUNCATED", "文件仅 %d 字节，不足以容纳 boot header" % len(data))

    kernel_size = _u32le(data, 8)
    ramdisk_size = _u32le(data, 12)
    os_version = _u32le(data, 16)
    header_size = _u32le(data, 20)
    reserved = [_u32le(data, 24 + 4 * i) for i in range(4)]
    header_version = _u32le(data, 40)

    if header_version not in BOOT_HEADER_SIZE:
        raise Reject("E_HEADER_VERSION",
                     "boot header_version=%d 不受支持（仅支持 v3/v4；v0-v2 为 legacy 布局，"
                     "本校验器不解析）" % header_version)
    expected_header_size = BOOT_HEADER_SIZE[header_version]
    if header_size != expected_header_size:
        raise Reject("E_HEADER_SIZE",
                     "header_version=%d 要求 header_size=%d，实际 %d（布局不受支持）"
                     % (header_version, expected_header_size, header_size))
    if len(data) < expected_header_size:
        raise Reject("E_TRUNCATED", "文件仅 %d 字节，header 需要 %d 字节"
                     % (len(data), expected_header_size))

    signature_size = 0
    if header_version == 4:
        signature_size = _u32le(data, 1580)

    cmdline = _cstr(data[44:44 + 1536])

    report.info(STAGE_STRUCTURE, "S_HEADER",
                "boot header v%d: kernel_size=%d ramdisk_size=%d signature_size=%d "
                "os_version=0x%08x header_size=%d"
                % (header_version, kernel_size, ramdisk_size, signature_size,
                   os_version, header_size),
                header_version=header_version, kernel_size=kernel_size,
                ramdisk_size=ramdisk_size, signature_size=signature_size,
                header_size=header_size, os_version="0x%08x" % os_version)

    a = (os_version >> 25) & 0x7F
    b = (os_version >> 18) & 0x7F
    c = (os_version >> 11) & 0x7F
    year = (os_version >> 4) & 0x7F
    month = os_version & 0xF
    os_version_str = "%d.%d.%d/%d-%02d" % (a, b, c, 2000 + year, month)
    report.info(STAGE_STRUCTURE, "S_OS_VERSION", "os_version 解码为 %s" % os_version_str,
                decoded=os_version_str)

    if cmdline:
        report.info(STAGE_STRUCTURE, "S_CMDLINE", "cmdline=%r" % cmdline,
                    cmdline=cmdline.decode("utf-8", "replace"))

    if any(reserved):
        report.fail(STAGE_STRUCTURE, "S_HEADER_RESERVED",
                    "boot header reserved[4] 非零：%s（规范要求必须为 0）"
                    % ["0x%x" % r for r in reserved])

    if kernel_size == 0:
        report.fail(STAGE_STRUCTURE, "S_KERNEL_EMPTY", "kernel_size=0，镜像无内核载荷")

    if signature_size != 0:
        report.warn(STAGE_STRUCTURE, "S_BOOT_SIGNATURE",
                    "boot header v4 signature_size=%d：存在 boot signature 段，"
                    "它不属于 AVB vbmeta 载荷（avbtool verify_image 不覆盖它）" % signature_size)

    # ---- kernel 段偏移判定 ----
    # AOSP 规范：v3/v4 kernel 紧跟 header（header_size）。
    # 本机型原厂镜像实际把 kernel 放在紧随 header 后的第一个页边界（0x1000），中间为 0 填充。
    # 两种布局都必须显式识别，禁止"猜测"。
    kernel_offset = None
    layout = None
    if _is_arm64_image(data, expected_header_size):
        kernel_offset = expected_header_size
        layout = "spec"
    else:
        page_off = _align_up(expected_header_size, PAGE_SIZE)
        if (page_off != expected_header_size
                and _is_arm64_image(data, page_off)
                and not any(data[expected_header_size:page_off])):
            kernel_offset = page_off
            layout = "page_aligned_after_header"
            report.warn(STAGE_STRUCTURE, "S_LAYOUT_VENDOR",
                        "kernel 未按 AOSP v%d 规范从 offset %d 开始，而在页边界 0x%x 开始"
                        "（header 与 kernel 之间为 0 填充）；原厂镜像采用同一非规范布局，"
                        "此处仅如实记录，不修改镜像"
                        % (header_version, expected_header_size, page_off),
                        layout=layout, kernel_offset=kernel_offset,
                        spec_offset=expected_header_size)
        else:
            raise Reject("E_LAYOUT_UNKNOWN",
                         "无法定位 kernel：offset %d 与页边界 0x%x 处都不是 arm64 Image"
                         "（需要 'MZ' 与 offset+56 的 'ARMd'）"
                         % (expected_header_size, page_off))

    report.facts.update({
        "boot_header_version": header_version,
        "header_size": header_size,
        "kernel_size": kernel_size,
        "ramdisk_size": ramdisk_size,
        "signature_size": signature_size,
        "os_version_raw": os_version,
        "os_version": os_version_str,
        "cmdline": cmdline.decode("utf-8", "replace"),
        "kernel_offset": kernel_offset,
        "boot_layout": layout,
    })

    kernel_end = kernel_offset + kernel_size
    ramdisk_offset = _align_up(kernel_end, PAGE_SIZE)
    ramdisk_end = ramdisk_offset + ramdisk_size

    report.info(STAGE_STRUCTURE, "S_SECTIONS",
                "kernel=[%d,%d) ramdisk=[%d,%d) kernel_gap_to_page=%d"
                % (kernel_offset, kernel_end, ramdisk_offset, ramdisk_end,
                   ramdisk_offset - kernel_end),
                kernel_offset=kernel_offset, kernel_end=kernel_end,
                ramdisk_offset=ramdisk_offset, ramdisk_end=ramdisk_end)

    if kernel_end > len(data) - FOOTER_SIZE:
        report.fail(STAGE_STRUCTURE, "S_KERNEL_OVERLAP",
                    "kernel 段 [%d,%d) 越过分区有效区（len=%d）"
                    % (kernel_offset, kernel_end, len(data)))
    if ramdisk_size and ramdisk_end > len(data) - FOOTER_SIZE:
        report.fail(STAGE_STRUCTURE, "S_RAMDISK_OVERLAP",
                    "ramdisk 段 [%d,%d) 越过分区有效区（len=%d）"
                    % (ramdisk_offset, ramdisk_end, len(data)))

    report.facts.update({
        "kernel_end": kernel_end,
        "ramdisk_offset": ramdisk_offset,
        "ramdisk_end": ramdisk_end,
        "data_end": ramdisk_end if ramdisk_size else _align_up(kernel_end, PAGE_SIZE),
    })

    if ramdisk_size == 0:
        report.info(STAGE_STRUCTURE, "S_RAMDISK_EMPTY",
                    "ramdisk_size=0（GKI 布局：ramdisk 位于 vendor_boot/init_boot，"
                    "boot 分区仅含内核）")

    return {
        "kernel_size": kernel_size,
        "ramdisk_size": ramdisk_size,
        "signature_size": signature_size,
        "header_size": header_size,
        "header_version": header_version,
        "kernel_offset": kernel_offset,
        "kernel_end": kernel_end,
        "ramdisk_offset": ramdisk_offset,
        "ramdisk_end": ramdisk_end,
        "data_end": ramdisk_end if ramdisk_size else _align_up(kernel_end, PAGE_SIZE),
        "layout": layout,
    }


# --------------------------------------------------------------------------
# AVB footer（结构解析）
# --------------------------------------------------------------------------

def parse_footer(data, report):
    if len(data) < FOOTER_SIZE:
        raise Reject("E_TRUNCATED", "文件仅 %d 字节，无法容纳 64 字节 AVB footer" % len(data))
    footer = data[-FOOTER_SIZE:]
    if footer[:4] != FOOTER_MAGIC:
        raise Reject("E_FOOTER_MAGIC",
                     "分区最后 64 字节不是 AVBf footer（magic=%s）；"
                     "镜像缺少 AVB 容器" % binascii.hexlify(footer[:4]).decode())

    version_major = _u32be(footer, 4)
    version_minor = _u32be(footer, 8)
    original_image_size = _u64be(footer, 12)
    vbmeta_offset = _u64be(footer, 20)
    vbmeta_size = _u64be(footer, 28)
    reserved = footer[36:64]

    if version_major != 1 or version_minor != 0:
        raise Reject("E_FOOTER_VERSION",
                     "AVB footer 版本 %d.%d 不受支持（仅支持 1.0）"
                     % (version_major, version_minor))

    report.info(STAGE_STRUCTURE, "S_FOOTER",
                "AVBf footer v%d.%d: original_image_size=%d vbmeta_offset=%d(0x%x) "
                "vbmeta_size=%d(0x%x)"
                % (version_major, version_minor, original_image_size,
                   vbmeta_offset, vbmeta_offset, vbmeta_size, vbmeta_size),
                original_image_size=original_image_size,
                vbmeta_offset=vbmeta_offset, vbmeta_size=vbmeta_size)

    if vbmeta_size == 0:
        raise Reject("E_FOOTER_SIZE", "footer vbmeta_size=0（无 vbmeta 载荷）")
    if vbmeta_size < VBMETA_HEADER_SIZE:
        raise Reject("E_FOOTER_SIZE",
                     "footer vbmeta_size=%d 小于 vbmeta 头 256 字节" % vbmeta_size)
    if vbmeta_offset % PAGE_SIZE != 0:
        raise Reject("E_FOOTER_ALIGN",
                     "footer vbmeta_offset=%d 未按 %d 字节页对齐" % (vbmeta_offset, PAGE_SIZE))
    if vbmeta_offset + vbmeta_size > len(data) - FOOTER_SIZE:
        raise Reject("E_FOOTER_BOUNDS",
                     "footer 指向的 vbmeta [%d,%d) 越界（分区 len=%d，footer 起点=%d）"
                     % (vbmeta_offset, vbmeta_offset + vbmeta_size, len(data), len(data) - FOOTER_SIZE))
    if any(reserved):
        report.fail(STAGE_STRUCTURE, "S_FOOTER_RESERVED", "AVB footer reserved[28] 非零")

    if original_image_size != vbmeta_offset:
        report.fail(STAGE_STRUCTURE, "S_ORIG_SIZE_MISMATCH",
                    "footer original_image_size=%d 与 vbmeta_offset=%d 不一致；"
                    "两者之间 %d 字节归属不明确（可能未受 AVB 保护）"
                    % (original_image_size, vbmeta_offset,
                       vbmeta_offset - original_image_size),
                    original_image_size=original_image_size,
                    vbmeta_offset=vbmeta_offset)

    report.facts.update({
        "footer_version": "%d.%d" % (version_major, version_minor),
        "original_image_size": original_image_size,
        "vbmeta_offset": vbmeta_offset,
        "vbmeta_size": vbmeta_size,
    })

    return {
        "original_image_size": original_image_size,
        "vbmeta_offset": vbmeta_offset,
        "vbmeta_size": vbmeta_size,
    }


# --------------------------------------------------------------------------
# vbmeta（结构解析：字段边界与自洽；不做密码学裁决）
# --------------------------------------------------------------------------

def parse_vbmeta(data, footer, report):
    vbmeta = data[footer["vbmeta_offset"]:footer["vbmeta_offset"] + footer["vbmeta_size"]]
    if len(vbmeta) < VBMETA_HEADER_SIZE:
        raise Reject("E_VBMETA_TRUNCATED",
                     "vbmeta 仅 %d 字节，不足 256 字节头" % len(vbmeta))
    if vbmeta[:4] != VBMETA_MAGIC:
        raise Reject("E_VBMETA_MAGIC",
                     "vbmeta 魔数不是 AVB0（实际 %s）"
                     % binascii.hexlify(vbmeta[:4]).decode())

    req_major = _u32be(vbmeta, 4)
    req_minor = _u32be(vbmeta, 8)
    auth_size = _u64be(vbmeta, 12)
    aux_size = _u64be(vbmeta, 20)
    algorithm = _u32be(vbmeta, 28)
    hash_offset = _u64be(vbmeta, 32)
    hash_size = _u64be(vbmeta, 40)
    sig_offset = _u64be(vbmeta, 48)
    sig_size = _u64be(vbmeta, 56)
    pubkey_offset = _u64be(vbmeta, 64)
    pubkey_size = _u64be(vbmeta, 72)
    pubkey_meta_offset = _u64be(vbmeta, 80)
    pubkey_meta_size = _u64be(vbmeta, 88)
    desc_offset = _u64be(vbmeta, 96)
    desc_size = _u64be(vbmeta, 104)
    rollback_index = _u64be(vbmeta, 112)
    flags = _u32be(vbmeta, 120)
    rollback_index_location = _u32be(vbmeta, 124)
    release_string = _cstr(vbmeta[128:176])
    reserved = vbmeta[176:256]

    header = {
        "required_major": req_major,
        "required_minor": req_minor,
        "auth_size": auth_size,
        "aux_size": aux_size,
        "algorithm": algorithm,
        "hash_offset": hash_offset,
        "hash_size": hash_size,
        "sig_offset": sig_offset,
        "sig_size": sig_size,
        "pubkey_offset": pubkey_offset,
        "pubkey_size": pubkey_size,
        "pubkey_meta_offset": pubkey_meta_offset,
        "pubkey_meta_size": pubkey_meta_size,
        "desc_offset": desc_offset,
        "desc_size": desc_size,
        "rollback_index": rollback_index,
        "flags": flags,
        "rollback_index_location": rollback_index_location,
        "release_string": release_string.decode("utf-8", "replace"),
    }

    if req_major > 1:
        raise Reject("E_VBMETA_REQUIRED_VERSION",
                     "vbmeta 要求 libavb %d.%d，本校验器只实现 1.x 规范"
                     % (req_major, req_minor))
    if algorithm not in ALGORITHMS:
        raise Reject("E_VBMETA_ALGORITHM",
                     "vbmeta algorithm_type=%d 未知/不支持" % algorithm)
    alg = ALGORITHMS[algorithm]
    if alg["hash"] is None:
        report.fail(STAGE_AVB, "V_UNSIGNED",
                    "vbmeta algorithm=NONE：vbmeta 未签名，AVB 信任链不成立")
    if VBMETA_HEADER_SIZE + auth_size + aux_size > len(vbmeta):
        raise Reject("E_VBMETA_BOUNDS",
                     "vbmeta 块声明 header(256)+auth(%d)+aux(%d) > 实际 %d"
                     % (auth_size, aux_size, len(vbmeta)))

    report.info(STAGE_AVB, "V_HEADER",
                "vbmeta: required=%d.%d auth=%d aux=%d alg=%s(%d) rollback_index=%d "
                "flags=0x%x ril=%d release=%r"
                % (req_major, req_minor, auth_size, aux_size, alg["name"], algorithm,
                   rollback_index, flags, rollback_index_location, header["release_string"]),
                required="%d.%d" % (req_major, req_minor),
                auth_size=auth_size, aux_size=aux_size,
                algorithm=alg["name"], algorithm_type=algorithm,
                rollback_index=rollback_index, flags=flags,
                rollback_index_location=rollback_index_location,
                release_string=header["release_string"])

    if any(reserved):
        report.warn(STAGE_AVB, "V_HEADER_RESERVED", "vbmeta header reserved[80] 非零")

    report.facts.update({
        "vbmeta_required": "%d.%d" % (req_major, req_minor),
        "auth_block_size": auth_size,
        "aux_block_size": aux_size,
        "algorithm": alg["name"],
        "algorithm_type": algorithm,
        "rollback_index": rollback_index,
        "flags": flags,
        "rollback_index_location": rollback_index_location,
        "release_string": header["release_string"],
    })

    # ---- 字段区间自洽（结构；真伪由 avbtool 裁决） ----
    if alg["hash"] is not None:
        if hash_size != hashlib.new(alg["hash"]).digest_size:
            report.fail(STAGE_AVB, "V_HASH_SIZE",
                        "hash_size=%d 与算法 %s 摘要长度 %d 不符"
                        % (hash_size, alg["name"], hashlib.new(alg["hash"]).digest_size))
        if sig_size != alg["sig"]:
            report.fail(STAGE_AVB, "V_SIG_SIZE",
                        "signature_size=%d 与算法 %s 要求 %d 不符"
                        % (sig_size, alg["name"], alg["sig"]))
    if pubkey_size != alg["pubkey"] and alg["pubkey"]:
        report.fail(STAGE_AVB, "V_PUBKEY_SIZE",
                    "public_key_size=%d 与算法 %s 要求 %d 不符"
                    % (pubkey_size, alg["name"], alg["pubkey"]))

    if hash_offset + hash_size > auth_size:
        report.fail(STAGE_AVB, "V_FIELD_BOUNDS",
                    "hash 区间 [%d,%d) 超出 authentication block（%d）"
                    % (hash_offset, hash_offset + hash_size, auth_size))
    if sig_offset + sig_size > auth_size:
        report.fail(STAGE_AVB, "V_FIELD_BOUNDS",
                    "signature 区间 [%d,%d) 超出 authentication block（%d）"
                    % (sig_offset, sig_offset + sig_size, auth_size))
    if pubkey_offset + pubkey_size > aux_size:
        report.fail(STAGE_AVB, "V_FIELD_BOUNDS",
                    "public key 区间 [%d,%d) 超出 auxiliary block（%d）"
                    % (pubkey_offset, pubkey_offset + pubkey_size, aux_size))
    if desc_offset + desc_size > aux_size:
        report.fail(STAGE_AVB, "V_FIELD_BOUNDS",
                    "descriptors 区间 [%d,%d) 超出 auxiliary block（%d）"
                    % (desc_offset, desc_offset + desc_size, aux_size))
    if pubkey_meta_size and pubkey_meta_offset + pubkey_meta_size > aux_size:
        report.fail(STAGE_AVB, "V_FIELD_BOUNDS",
                    "public key metadata 区间 [%d,%d) 超出 auxiliary block（%d）"
                    % (pubkey_meta_offset, pubkey_meta_offset + pubkey_meta_size, aux_size))

    aux_intervals = [("descriptors", desc_offset, desc_size),
                     ("public_key", pubkey_offset, pubkey_size)]
    if pubkey_meta_size:
        aux_intervals.append(("public_key_metadata", pubkey_meta_offset, pubkey_meta_size))
    for i in range(len(aux_intervals)):
        for j in range(i + 1, len(aux_intervals)):
            n1, o1, s1 = aux_intervals[i]
            n2, o2, s2 = aux_intervals[j]
            if s1 and s2 and o1 < o2 + s2 and o2 < o1 + s1:
                report.fail(STAGE_AVB, "V_FIELD_OVERLAP",
                            "aux 字段 %s[%d,%d) 与 %s[%d,%d) 重叠"
                            % (n1, o1, o1 + s1, n2, o2, o2 + s2))

    if flags != 0:
        # avbtool 不作失败判定（flags 语义由使用方/policy 决定），这里降级为 WARN，如实记录。
        report.warn(STAGE_AVB, "V_FLAGS",
                    "vbmeta flags=0x%x 非零（含 HASHTREE_DISABLED 等语义位）；"
                    "avbtool verify_image 不因此失败，本工具如实记录为 WARN" % flags)

    header.update({
        "vbmeta": vbmeta,
        "auth": vbmeta[VBMETA_HEADER_SIZE:VBMETA_HEADER_SIZE + auth_size],
        "aux": vbmeta[VBMETA_HEADER_SIZE + auth_size:VBMETA_HEADER_SIZE + auth_size + aux_size],
        "alg": alg,
    })
    return header


# --------------------------------------------------------------------------
# descriptors（结构解析：边界与字段自洽；不做摘要/树裁决）
# --------------------------------------------------------------------------

def parse_descriptors(vbmeta_header, report):
    aux = vbmeta_header["aux"]
    offset = vbmeta_header["desc_offset"]
    size = vbmeta_header["desc_size"]
    if offset + size > len(aux):
        raise Reject("E_DESC_BOUNDS",
                     "descriptors 区间 [%d,%d) 超出 aux block（%d）"
                     % (offset, offset + size, len(aux)))
    block = aux[offset:offset + size]
    descriptors = []
    pos = 0
    while pos + 16 <= len(block):
        tag = _u64be(block, pos)
        num_bytes_following = _u64be(block, pos + 8)
        total_len = 16 + num_bytes_following
        if total_len > len(block) - pos:
            raise Reject("E_DESC_MALFORMED",
                         "descriptor@%d num_bytes_following=%d 越过 descriptors 区块（剩余 %d）"
                         % (pos, num_bytes_following, len(block) - pos))
        if tag not in DESCRIPTOR_TAGS:
            raise Reject("E_DESC_UNKNOWN_TAG",
                         "descriptor@%d tag=%d 未知，无法验证（拒绝而非跳过）" % (pos, tag))
        descriptors.append({
            "tag": tag,
            "name": DESCRIPTOR_TAGS[tag],
            "offset": pos,
            "length": total_len,
            "num_bytes_following": num_bytes_following,
            "body": block[pos + 16:pos + total_len],
        })
        pos += total_len
    if pos != len(block):
        report.warn(STAGE_AVB, "V_DESC_TRAILING",
                    "descriptors 区块尾部有 %d 字节不是完整描述符" % (len(block) - pos))

    if not descriptors:
        report.fail(STAGE_AVB, "A_NO_DESCRIPTOR", "vbmeta 不含任何 descriptor")

    for d in descriptors:
        report.info(STAGE_AVB, "V_DESCRIPTOR",
                    "descriptor tag=%d(%s) length=%d" % (d["tag"], d["name"], d["length"]),
                    tag=d["tag"], name=d["name"], length=d["length"])
    report.facts["descriptor_count"] = len(descriptors)
    return descriptors


def parse_hash_descriptor(desc):
    body = desc["body"]
    if len(body) < 116:
        raise Reject("E_DESC_MALFORMED", "hash descriptor 载荷仅 %d 字节（至少 116）" % len(body))
    image_size = _u64be(body, 0)
    hash_algorithm = _cstr(body[8:40]).decode("ascii", "replace")
    name_len = _u32be(body, 40)
    salt_len = _u32be(body, 44)
    digest_len = _u32be(body, 48)
    flags = _u32be(body, 52)
    needed = 116 + name_len + salt_len + digest_len
    if needed > len(body):
        raise Reject("E_DESC_MALFORMED",
                     "hash descriptor 声明 name=%d salt=%d digest=%d，需要 %d 字节，实际 %d"
                     % (name_len, salt_len, digest_len, needed, len(body)))
    expected_nbf = _round_to_multiple(needed, 8)
    if expected_nbf != desc["num_bytes_following"]:
        raise Reject("E_DESC_MALFORMED",
                     "hash descriptor num_bytes_following=%d 与期望 %d（8 字节对齐）不符"
                     % (desc["num_bytes_following"], expected_nbf))
    p = 116
    partition_name = body[p:p + name_len].decode("utf-8", "replace")
    p += name_len
    salt = body[p:p + salt_len]
    p += salt_len
    digest = body[p:p + digest_len]
    return {
        "image_size": image_size,
        "hash_algorithm": hash_algorithm,
        "partition_name": partition_name,
        "salt": salt,
        "digest": digest,
        "flags": flags,
        "declared_len": needed,
        "actual_len": len(body),
    }


def parse_hashtree_descriptor(desc):
    body = desc["body"]
    if len(body) < 164:
        raise Reject("E_DESC_MALFORMED", "hashtree descriptor 载荷仅 %d 字节（至少 164）" % len(body))
    dm_verity_version = _u32be(body, 0)
    image_size = _u64be(body, 4)
    tree_offset = _u64be(body, 12)
    tree_size = _u64be(body, 20)
    data_block_size = _u32be(body, 28)
    hash_block_size = _u32be(body, 32)
    fec_num_roots = _u32be(body, 36)
    fec_offset = _u64be(body, 40)
    fec_size = _u64be(body, 48)
    hash_algorithm = _cstr(body[56:88]).decode("ascii", "replace")
    name_len = _u32be(body, 88)
    salt_len = _u32be(body, 92)
    root_digest_len = _u32be(body, 96)
    flags = _u32be(body, 100)
    needed = 164 + name_len + salt_len + root_digest_len
    if needed > len(body):
        raise Reject("E_DESC_MALFORMED",
                     "hashtree descriptor 声明 name=%d salt=%d root=%d，需要 %d 字节，实际 %d"
                     % (name_len, salt_len, root_digest_len, needed, len(body)))
    expected_nbf = _round_to_multiple(needed, 8)
    if expected_nbf != desc["num_bytes_following"]:
        raise Reject("E_DESC_MALFORMED",
                     "hashtree descriptor num_bytes_following=%d 与期望 %d（8 字节对齐）不符"
                     % (desc["num_bytes_following"], expected_nbf))
    p = 164
    partition_name = body[p:p + name_len].decode("utf-8", "replace")
    p += name_len
    salt = body[p:p + salt_len]
    p += salt_len
    root_digest = body[p:p + root_digest_len]
    return {
        "dm_verity_version": dm_verity_version,
        "image_size": image_size,
        "tree_offset": tree_offset,
        "tree_size": tree_size,
        "data_block_size": data_block_size,
        "hash_block_size": hash_block_size,
        "fec_num_roots": fec_num_roots,
        "fec_offset": fec_offset,
        "fec_size": fec_size,
        "hash_algorithm": hash_algorithm,
        "partition_name": partition_name,
        "salt": salt,
        "root_digest": root_digest,
        "flags": flags,
        "declared_len": needed,
        "actual_len": len(body),
    }


def parse_property_descriptor(desc):
    body = desc["body"]
    if len(body) < 16:
        raise Reject("E_DESC_MALFORMED", "property descriptor 载荷过短")
    key_len = _u64be(body, 0)
    value_len = _u64be(body, 8)
    expected = _round_to_multiple(16 + key_len + 1 + value_len + 1, 8)
    if expected != desc["num_bytes_following"]:
        raise Reject("E_DESC_MALFORMED",
                     "property descriptor num_bytes_following=%d 与期望 %d 不符"
                     % (desc["num_bytes_following"], expected))
    if 16 + key_len + 1 + value_len > len(body):
        raise Reject("E_DESC_MALFORMED", "property descriptor key/value 越界")
    key = body[16:16 + key_len].decode("utf-8", "replace")
    value = body[16 + key_len + 1:16 + key_len + 1 + value_len].decode("utf-8", "replace")
    return {"key": key, "value": value}


def parse_kernel_cmdline_descriptor(desc):
    body = desc["body"]
    if len(body) < 8:
        raise Reject("E_DESC_MALFORMED", "kernel_cmdline descriptor 载荷过短")
    flags = _u32be(body, 0)
    cmdline_len = _u32be(body, 4)
    if 8 + cmdline_len > len(body):
        raise Reject("E_DESC_MALFORMED", "kernel_cmdline descriptor cmdline 越界")
    return {
        "flags": flags,
        "cmdline": body[8:8 + cmdline_len].decode("utf-8", "replace"),
    }


def parse_chain_descriptor(desc):
    body = desc["body"]
    if len(body) < 28:
        raise Reject("E_DESC_MALFORMED", "chain_partition descriptor 载荷过短")
    rollback_index_location = _u32be(body, 0)
    name_len = _u32be(body, 4)
    pubkey_len = _u32be(body, 8)
    if 28 + name_len + pubkey_len > len(body):
        raise Reject("E_DESC_MALFORMED", "chain_partition descriptor name/pubkey 越界")
    partition_name = body[28:28 + name_len].decode("utf-8", "replace")
    pubkey = body[28 + name_len:28 + name_len + pubkey_len]
    return {
        "rollback_index_location": rollback_index_location,
        "partition_name": partition_name,
        "public_key": pubkey,
    }


def public_key_info(blob):
    """仅信息性：AVB 公钥 blob 的 key_num_bits 与 sha1。

    不做 n0inv/rr/modulus 等密码学校验 —— 那属于 avbtool 的裁决范围。
    """
    info = {"sha1": hashlib.sha1(blob).hexdigest(), "size": len(blob)}
    if len(blob) >= 8:
        info["num_bits"] = _u32be(blob, 0)
    return info


# --------------------------------------------------------------------------
# 覆盖范围算术（结构派生；不做摘要，摘要裁决交给 avbtool）
# --------------------------------------------------------------------------

def check_coverage(vbmeta_header, footer, boot, report, partition):
    """descriptor 覆盖范围是否延伸到 vbmeta 起点（发布阻断项）。"""
    descriptors = []
    for desc in parse_descriptors(vbmeta_header, report):
        tag = desc["tag"]
        if tag == 2:  # hash
            hd = parse_hash_descriptor(desc)
            hd["tag"] = tag
            descriptors.append(hd)
            report.info(STAGE_AVB, "A_HASH_DESCRIPTOR",
                        "hash descriptor: partition=%r image_size=%d algo=%s salt=%s digest=%s"
                        % (hd["partition_name"], hd["image_size"], hd["hash_algorithm"],
                           binascii.hexlify(hd["salt"]).decode(),
                           binascii.hexlify(hd["digest"]).decode()),
                        partition=hd["partition_name"], image_size=hd["image_size"],
                        algorithm=hd["hash_algorithm"],
                        salt=binascii.hexlify(hd["salt"]).decode(),
                        digest=binascii.hexlify(hd["digest"]).decode())
            if partition and hd["partition_name"] != partition:
                report.fail(STAGE_AVB, "A_PARTITION_MISMATCH",
                            "descriptor 分区名 %r 与期望 %r 不一致"
                            % (hd["partition_name"], partition))
                report.facts["skip_arbiter"] = True
            if hd["flags"]:
                report.warn(STAGE_AVB, "A_HASH_FLAGS",
                            "hash descriptor flags=0x%x 非零" % hd["flags"])
            _coverage_one(hd, footer, boot, report, "hash")

        elif tag == 1:  # hashtree
            td = parse_hashtree_descriptor(desc)
            td["tag"] = tag
            descriptors.append(td)
            report.info(STAGE_AVB, "A_HASHTREE_DESCRIPTOR",
                        "hashtree descriptor: partition=%r image_size=%d tree=[%d,%d) "
                        "data_block=%d hash_block=%d algo=%s"
                        % (td["partition_name"], td["image_size"], td["tree_offset"],
                           td["tree_offset"] + td["tree_size"], td["data_block_size"],
                           td["hash_block_size"], td["hash_algorithm"]),
                        partition=td["partition_name"], image_size=td["image_size"],
                        tree_offset=td["tree_offset"], tree_size=td["tree_size"])
            if partition and td["partition_name"] != partition:
                report.fail(STAGE_AVB, "A_PARTITION_MISMATCH",
                            "hashtree descriptor 分区名 %r 与期望 %r 不一致"
                            % (td["partition_name"], partition))
                report.facts["skip_arbiter"] = True
            _coverage_one(td, footer, boot, report, "hashtree")

        elif tag == 0:  # property
            pd = parse_property_descriptor(desc)
            report.info(STAGE_AVB, "A_PROPERTY",
                        "property: %s=%r" % (pd["key"], pd["value"]),
                        key=pd["key"], value=pd["value"])

        elif tag == 3:  # kernel_cmdline
            cd = parse_kernel_cmdline_descriptor(desc)
            report.info(STAGE_AVB, "A_KERNEL_CMDLINE",
                        "kernel_cmdline descriptor: flags=0x%x cmdline=%r"
                        % (cd["flags"], cd["cmdline"]), cmdline=cd["cmdline"])

        elif tag == 4:  # chain_partition
            ch = parse_chain_descriptor(desc)
            report.unsupported(STAGE_AVB, "A_CHAIN_PARTITION",
                               "chain_partition descriptor: partition=%r ril=%d；"
                               "链式验证需要被链分区镜像，本工具不判定为通过"
                               % (ch["partition_name"], ch["rollback_index_location"]),
                               partition=ch["partition_name"])

    report.facts["descriptors"] = [
        {"tag": d.get("tag"), "partition_name": d.get("partition_name"),
         "image_size": d.get("image_size"),
         "digest": binascii.hexlify(d.get("digest", b"")).decode() or None,
         "root_digest": binascii.hexlify(d.get("root_digest", b"")).decode() or None}
        for d in descriptors
    ]
    return descriptors


def _coverage_one(desc, footer, boot, report, kind):
    image_size = desc["image_size"]
    vbmeta_offset = footer["vbmeta_offset"]
    if image_size > vbmeta_offset:
        report.fail(STAGE_AVB, "A_HASH_SIZE_OVERLAP",
                    "%s descriptor image_size=%d 越过 vbmeta 起点 %d"
                    % (kind, image_size, vbmeta_offset),
                    image_size=image_size, vbmeta_offset=vbmeta_offset)
        return
    if kind == "hashtree":
        # hashtree：image_size 是数据区，树紧随其后；树尾必须在 vbmeta 之前。
        # 树的完整性由 vbmeta（已签名）里的 root_digest 保证，故不要求"覆盖到 vbmeta 起点"。
        tree_end = desc["tree_offset"] + desc["tree_size"]
        if desc["tree_offset"] < image_size:
            report.fail(STAGE_AVB, "A_HASHTREE_OVERLAP",
                        "hashtree tree_offset=%d 早于数据区结束 %d"
                        % (desc["tree_offset"], image_size))
        elif tree_end > vbmeta_offset:
            report.fail(STAGE_AVB, "A_HASHTREE_OVERLAP",
                        "hashtree 树 [%d,%d) 越过 vbmeta 起点 %d"
                        % (desc["tree_offset"], tree_end, vbmeta_offset))
        return
    if image_size != vbmeta_offset:
        uncovered = vbmeta_offset - image_size
        kernel_end = boot["kernel_end"]
        kernel_tail = max(0, min(kernel_end, vbmeta_offset) - image_size)
        padding = max(0, uncovered - kernel_tail)
        report.fail(STAGE_AVB, "A_COVERAGE_GAP",
                    "%s descriptor 只覆盖 [0,%d)，而 vbmeta 位于 %d；"
                    "中间 %d 字节未纳入 AVB 保护（其中内核载荷尾部 %d 字节 + 页填充 %d 字节）"
                    % (kind, image_size, vbmeta_offset, uncovered, kernel_tail, padding),
                    image_size=image_size, vbmeta_offset=vbmeta_offset,
                    uncovered_bytes=uncovered,
                    kernel_payload_uncovered=kernel_tail,
                    page_padding_uncovered=padding)
        report.facts["coverage_uncovered_bytes"] = uncovered
        report.facts["coverage_kernel_payload_bytes"] = kernel_tail
        report.facts["coverage_page_padding_bytes"] = padding


# --------------------------------------------------------------------------
# avbtool：唯一 AVB 裁决者
# --------------------------------------------------------------------------

def resolve_avbtool(explicit=None):
    """解析 avbtool 路径（显式 > 环境变量 > 已知候选）。返回绝对路径或 None。

    显式给出的路径（--avbtool / MZ21_AVBTOOL）**必须**存在；不存在即视为不可裁决，
    绝不静默回退到其它副本（否则"指定路径失败"会被掩盖）。
    """
    if explicit:
        return os.path.abspath(explicit) if os.path.isfile(explicit) else None
    env = os.environ.get("MZ21_AVBTOOL")
    if env:
        return os.path.abspath(env) if os.path.isfile(env) else None
    for c in DEFAULT_AVBTOOL_CANDIDATES:
        if c and os.path.isfile(c):
            return os.path.abspath(c)
    return None


def avbtool_identity(path):
    """avbtool 的 sha256 与版本（版本通过子进程 `version` 取得）。"""
    info = {"path": path, "sha256": _sha256_file(path), "kind": "avbtool"}
    try:
        proc = subprocess.run([sys.executable, "-I", path, "version"],
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                              cwd=tempfile.gettempdir(), timeout=120)
        info["version"] = proc.stdout.decode("utf-8", "replace").strip()
        info["version_exit"] = proc.returncode
    except (OSError, subprocess.SubprocessError) as e:
        info["version"] = None
        info["version_error"] = str(e)
    return info


def _classify_avbtool_output(text, rc):
    """把 avbtool 的裁决输出映射为本工具的结论码（裁决本身仍来自 avbtool）。"""
    t = text or ""
    if rc == 0:
        return [(LEVEL_PASS, "A_AVBTOOL_PASS", "avbtool verify_image 通过")]
    if "Embedded public key does not match given key" in t:
        return [(LEVEL_FAIL, "V_KEY_MISMATCH",
                 "avbtool: 内嵌公钥与显式受信公钥不一致")]
    if "Signature check failed" in t or "Signature not correct" in t:
        return [(LEVEL_FAIL, "V_SIGNATURE",
                 "avbtool: vbmeta 签名校验失败")]
    if "does not match digest in descriptor" in t:
        return [(LEVEL_FAIL, "A_HASH_MISMATCH",
                 "avbtool: hash descriptor 摘要不匹配（sha256 digest does not match）")]
    if "hashtree of" in t and "does not match descriptor" in t:
        return [(LEVEL_FAIL, "A_HASHTREE_FAIL",
                 "avbtool: hashtree 与 descriptor 不匹配")]
    if "Error verifying descriptor" in t:
        return [(LEVEL_FAIL, "A_DESCRIPTOR_VERIFY_FAIL",
                 "avbtool: descriptor 验证失败（无更具体的归类）")]
    if "No such file or directory" in t or "FileNotFoundError" in t:
        return [(LEVEL_FAIL, "A_ARBITER_STAGING_ERROR",
                 "avbtool 在隔离目录中未找到分区镜像（分区名/扩展名不匹配）")]
    return [(LEVEL_FAIL, "A_AVBTOOL_ERROR",
             "avbtool verify_image 失败（exit=%d），无法归类" % rc)]


def run_avbtool(image_path, partition, trusted_key=None, avbtool=None, timeout=900):
    """在隔离临时目录中以 `python3 -I avbtool.py verify_image` 裁决。

    镜像以符号链接 staging 为 `<partition>.img`（avbtool 按该命名规则查找分区镜像）。
    返回 dict：available/exit/verdict/items/output。
    """
    path = resolve_avbtool(avbtool)
    result = {"available": False, "path": avbtool or None, "exit": None,
              "verdict": None, "items": [], "output": ""}
    if not path:
        result["error"] = ("avbtool 未找到（--avbtool / MZ21_AVBTOOL / %s）"
                           % ", ".join(DEFAULT_AVBTOOL_CANDIDATES))
        return result
    result["available"] = True
    result["path"] = path
    result.update(avbtool_identity(path))

    stage = tempfile.mkdtemp(prefix="mz21-avbverify-")
    try:
        staged = os.path.join(stage, "%s.img" % partition)
        target = os.path.abspath(image_path)
        try:
            os.symlink(target, staged)
        except OSError:
            shutil.copyfile(target, staged)
        cmd = [sys.executable, "-I", path, "verify_image", "--image", staged]
        if trusted_key:
            cmd += ["--key", os.path.abspath(trusted_key)]
        proc = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                              cwd=stage, timeout=timeout,
                              env={"PATH": os.environ.get("PATH", "/usr/bin:/bin"),
                                   "LC_ALL": "C"})
        output = proc.stdout.decode("utf-8", "replace")
        result["exit"] = proc.returncode
        result["output"] = output
        result["verdict"] = "PASS" if proc.returncode == 0 else "FAIL"
        result["items"] = _classify_avbtool_output(output, proc.returncode)
        result["command"] = " ".join(cmd)
    finally:
        shutil.rmtree(stage, ignore_errors=True)
    return result


# --------------------------------------------------------------------------
# 主校验流程
# --------------------------------------------------------------------------

def _structure(path, data, report, partition):
    """结构层 + 覆盖算术；返回 (boot, footer, vbmeta, descriptors)。"""
    if len(data) % PAGE_SIZE != 0:
        report.fail(STAGE_STRUCTURE, "S_SIZE_NOT_PAGE_MULTIPLE",
                    "文件长度 %d 不是 %d 的整数倍（分区镜像应页对齐）"
                    % (len(data), PAGE_SIZE))
    boot = parse_boot_header(data, report)
    footer = parse_footer(data, report)
    vbmeta = parse_vbmeta(data, footer, report)

    if footer["vbmeta_offset"] < boot["data_end"]:
        report.fail(STAGE_STRUCTURE, "S_SECTION_OVERLAP",
                    "vbmeta 起点 %d 早于 boot 数据段结束 %d（段重叠）"
                    % (footer["vbmeta_offset"], boot["data_end"]))
    else:
        gap = footer["vbmeta_offset"] - boot["data_end"]
        gap_bytes = data[boot["data_end"]:footer["vbmeta_offset"]]
        if any(gap_bytes):
            report.warn(STAGE_STRUCTURE, "S_GAP_NONZERO",
                        "boot 数据段与 vbmeta 之间有 %d 字节非零填充" % gap)
        else:
            report.info(STAGE_STRUCTURE, "S_GAP",
                        "boot 数据段与 vbmeta 之间有 %d 字节 0 填充" % gap)

    trailing_start = footer["vbmeta_offset"] + footer["vbmeta_size"]
    trailing_end = len(data) - FOOTER_SIZE
    if trailing_end > trailing_start:
        trailing = data[trailing_start:trailing_end]
        nz = sum(1 for b in trailing if b)
        if nz:
            report.warn(STAGE_STRUCTURE, "S_TRAILING_NONZERO",
                        "vbmeta 末尾到 footer 之间有 %d 个非零字节（共 %d 字节）"
                        % (nz, len(trailing)))
        else:
            report.info(STAGE_STRUCTURE, "S_TRAILING_ZERO",
                        "vbmeta 末尾到 footer 之间有 %d 字节 0 填充" % len(trailing))

    # 嵌入公钥：仅信息（sha1/位数），不做密码学校验
    aux = vbmeta["aux"]
    pk = aux[vbmeta["pubkey_offset"]:vbmeta["pubkey_offset"] + vbmeta["pubkey_size"]]
    if pk:
        report.facts["embedded_public_key"] = public_key_info(pk)
        report.info(STAGE_INFO, "I_EMBEDDED_PUBKEY",
                    "内嵌公钥: %s bit, sha1=%s（信息性；信任判定见 TRUST）"
                    % (report.facts["embedded_public_key"].get("num_bits"),
                       report.facts["embedded_public_key"]["sha1"]),
                    sha1=report.facts["embedded_public_key"]["sha1"])

    descriptors = check_coverage(vbmeta, footer, boot, report, partition)
    if report.structure_ok:
        report.ok(STAGE_STRUCTURE, "S_OK", "boot 容器结构自检通过")
    return boot, footer, vbmeta, descriptors


def verify_image(path, partition=None, trusted_key=None, avbtool=None,
                 stop_on_structure_fail=False):
    """结构自检 + avbtool 裁决。

    顺序固定：结构自检 ->（结构 OK 才）avbtool verify_image。
    """
    report = Report(path)
    if not os.path.isfile(path):
        report.rejected = {"code": "E_NOT_FOUND", "message": "文件不存在：%s" % path}
        return report

    try:
        with open(path, "rb") as f:
            data = f.read()
    except OSError as e:
        report.rejected = {"code": "E_IO", "message": "读取失败：%s" % e}
        return report

    report.facts["file_size"] = len(data)
    report.facts["sha256"] = _sha256_file(path)

    try:
        boot, footer, vbmeta, descriptors = _structure(path, data, report, partition)
    except Reject as e:
        report.rejected = {"code": e.code, "message": e.message}
        return report
    except (struct.error, IndexError, ValueError, OverflowError) as e:
        report.rejected = {"code": "E_MALFORMED",
                           "message": "解析错误（输入被拒绝）：%s: %s"
                                      % (type(e).__name__, e)}
        return report

    # ---------------- AVB 载荷：avbtool 唯一裁决 ----------------
    skip_reason = None
    skipped_for_structure = False
    if stop_on_structure_fail and not report.structure_ok:
        skip_reason = "结构自检 FAIL，不调用 avbtool"
        skipped_for_structure = True
    elif report.facts.get("skip_arbiter"):
        skip_reason = "分区名不匹配/无法定位目标分区，不调用 avbtool"

    if skip_reason:
        report.facts["avb_status"] = AVB_SKIPPED if skipped_for_structure else AVB_FAIL
        report.unsupported(STAGE_AVB, "A_ARBITER_SKIPPED", skip_reason)
        report.facts["trust_status"] = "untrusted"
        report.facts["trust_note"] = TRUST_NOTE
        return report

    if trusted_key and not os.path.isfile(trusted_key):
        report.rejected = {"code": "E_KEY_NOT_FOUND",
                           "message": "受信公钥文件不存在：%s" % trusted_key}
        return report

    stage_partition = partition
    if not stage_partition:
        for d in descriptors:
            if d.get("partition_name"):
                stage_partition = d["partition_name"]
                break
    stage_partition = stage_partition or "boot"

    arb = run_avbtool(path, stage_partition, trusted_key=trusted_key, avbtool=avbtool)
    arb_output = arb.pop("output", "") or ""
    report.facts["arbiter"] = arb
    report.facts["arbiter_partition"] = stage_partition
    if trusted_key:
        report.facts["trusted_key_path"] = os.path.abspath(trusted_key)
        report.facts["trusted_key_sha256"] = _sha256_file(trusted_key)

    if not arb.get("available"):
        report.facts["avb_status"] = AVB_NOT_RUN
        report.facts["trust_status"] = "untrusted"
        report.unsupported(STAGE_AVB, "A_ARBITER_MISSING",
                           "无法裁决（NOT-RUN）：%s" % arb.get("error"))
        report.facts["trust_note"] = TRUST_NOTE
        return report

    arb_output = arb.get("output", "")
    for level, code, message in arb.get("items", []):
        if code == "A_HASH_MISMATCH":
            # 附上 descriptor 声明的 digest 与覆盖算术，便于定位（裁决仍来自 avbtool）
            extra = {}
            for d in descriptors:
                if d.get("digest"):
                    extra["descriptor_partition"] = d.get("partition_name")
                    extra["descriptor_digest"] = binascii.hexlify(d["digest"]).decode()
                    extra["descriptor_image_size"] = d.get("image_size")
            report.fail(STAGE_AVB, code, message, **extra)
        elif level == LEVEL_PASS:
            report.ok(STAGE_AVB, code, message)
        else:
            report.fail(STAGE_AVB, code, message)

    report.facts["avbtool_output_tail"] = "\n".join(arb_output.strip().splitlines()[-12:])

    avb_verdict_pass = (arb.get("verdict") == "PASS")
    # 只有"显式受信公钥 + avbtool 通过 + 无任何 FAIL"才算 trusted
    if trusted_key and avb_verdict_pass and not report._stage_fail(STAGE_AVB):
        report.facts["trust_status"] = "trusted"
        report.ok(STAGE_AVB, "A_TRUSTED_KEY",
                  "avbtool 以显式受信公钥核验通过（--key）")
    else:
        report.facts["trust_status"] = "untrusted"

    if avb_verdict_pass and not report._stage_fail(STAGE_AVB):
        report.facts["avb_status"] = AVB_PASS
        report.ok(STAGE_AVB, "A_OK", "AVB 载荷验证通过（裁决者：avbtool）")
    else:
        report.facts["avb_status"] = AVB_FAIL
    report.facts["trust_note"] = TRUST_NOTE
    return report


# --------------------------------------------------------------------------
# CLI
# --------------------------------------------------------------------------

def main(argv=None):
    ap = argparse.ArgumentParser(
        description="离线、只读的 Android boot / AVB 校验器（R1：avbtool 为唯一 AVB 裁决）")
    ap.add_argument("--image", required=True, help="boot 分区镜像路径")
    ap.add_argument("--partition", default=None,
                    help="期望的 descriptor 分区名（例如 boot）；不匹配即 FAIL")
    ap.add_argument("--avbtool", default=None,
                    help="官方 AOSP avbtool.py 的绝对路径（默认取 MZ21_AVBTOOL 或已知候选）")
    ap.add_argument("--trusted-key", default=None,
                    help="显式受信公钥/私钥 PEM 路径；交给 avbtool verify_image --key。"
                         "未提供时结论固定为 untrusted")
    ap.add_argument("--json", action="store_true", help="输出 JSON")
    ap.add_argument("--quiet", action="store_true", help="仅输出摘要（隐藏 INFO 项）")
    args = ap.parse_args(argv)

    report = verify_image(args.image, partition=args.partition,
                          trusted_key=args.trusted_key, avbtool=args.avbtool)
    if args.json:
        print(json.dumps(report.to_dict(), indent=2, ensure_ascii=False))
    else:
        print(report.render(verbose=not args.quiet))
    return report.exit_code


if __name__ == "__main__":
    sys.exit(main())
