#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""make-boot-img.py -- 用原厂 boot.img 作模板装配 boot 镜像（R1：原子发布 + 别名保护）。

背景（P6A 实测结论，见 19-phase6a-boot-test/）：
  * 本机 ABL 要求 boot.img 末尾存在结构完整的 AVB footer，且 footer 指向的 vbmeta 可解析；
  * 但本工具**不**校验、**不**伪造、**不**绕过 AVB 载荷：vbmeta 原样搬运，签名与
    hash descriptor 仍是原厂对"原厂内核"的签名。替换内核后 AVB 载荷校验必然 FAIL，
    这是已知且被明示的发布阻断项，不是本工具需要"修好"的东西。

R1 语义（发布路径 = 结构 + 官方 avbtool + 显式受信公钥 三重通过才落盘）：
  1. 在**目标目录**用 mkstemp 创建唯一临时文件（同目录 -> os.replace 原子）；
  2. 先做容器结构自检，再调用官方 AOSP avbtool `verify_image`（唯一 AVB 裁决者）；
  3. 只有"结构 PASS 且 avbtool PASS 且 TRUST=trusted"才 os.replace 到正式 --out，
     并 fsync 文件与目录。TRUST=trusted 的唯一来源是：显式给出 --trusted-key
     （PEM 公钥）且 avbtool `verify_image --key` 核验通过。未给 --key 时 avbtool
     只用镜像内嵌公钥做自洽验证，**不构成设备信任链**，结论固定 untrusted，不得发布；
  4. 任何失败：删除临时文件、正式输出**不存在或保持原字节**、退出非零；
  5. 所有输出路径（--out / --report-json / 输入 / 诊断目录 / --trusted-key）两两做
     realpath + samefile（含硬链接）别名检查，任一别名立即拒绝且不写任何文件。

由于本候选复用原厂 vbmeta（未重签），替换内核后 avbtool 必然 FAIL；并且即使
avbtool 以镜像内嵌公钥自洽 PASS（例如用原厂内核重建），只要没有显式给出受信公钥，
TRUST 仍为 untrusted，正式发布依旧被拒绝（exit=6）。因此**发布路径默认被阻断**
（这是预期行为，不是缺陷）。需要留档取证时使用显式的隔离诊断模式：
    --diagnostic-dir DIR --allow-untrusted-diagnostic
它只把镜像与报告写到调用者给定的隔离目录，文件名与 JSON 明确标 `untrusted`，
绝不触碰正式输出，且**始终非零退出**（exit=3）。该模式不是发布，不得伪装成发布成功。

本工具的合法范围（不问自明地拒绝越界输入）：
  1. 只接受 GKI 布局模板（ramdisk_size == 0、v4 signature_size == 0）；
  2. 只接受结构完整、自洽的 AVB 容器（footer/vbmeta/hash descriptor 边界合法，
     descriptor 分区名与 --partition 一致）；
  3. 只替换 kernel 段与（可选）cmdline，其余字节保持原厂值；
  4. 不改写 vbmeta、不重签、不改 rollback index、不触碰其它分区。

退出码：
  0 = 结构 PASS + avbtool PASS + TRUST=trusted（显式受信公钥核验通过），已原子发布
  1 = 用法 / IO 错误
  2 = 输入被拒绝（REJECT <CODE>: 具体原因），未写任何文件
  3 = AVB 裁决 FAIL（RELEASE BLOCKED），未发布；或诊断模式正常结束（始终 3）
  4 = 装配结果结构自检 FAIL，未发布
  5 = 无法裁决（avbtool 缺失/不可执行，NOT-RUN），未发布
  6 = AVB 自洽 PASS 但 TRUST=untrusted（未给 --trusted-key），RELEASE BLOCKED，未发布

用法：
  python3 make-boot-img.py --stock-boot boot_stock.img --kernel Image --out boot.img
  python3 make-boot-img.py ... --report-json verify.json --trusted-key vendor_avb_pub.pem
  python3 make-boot-img.py ... --diagnostic-dir /tmp/diag --allow-untrusted-diagnostic
"""

import argparse
import hashlib
import importlib.util
import json
import os
import struct
import sys
import tempfile

PAGE_SIZE = 4096
BOOT_MAGIC = b"ANDROID!"
FOOTER_MAGIC = b"AVBf"
VBMETA_MAGIC = b"AVB0"
HEADER_SIZE_BY_VERSION = {3: 1580, 4: 1584}
VBMETA_HEADER_SIZE = 256
DESCRIPTOR_HASH = 2

EXIT_OK = 0
EXIT_USAGE = 1
EXIT_REJECT = 2
EXIT_AVB_FAIL = 3
EXIT_STRUCTURE_FAIL = 4
EXIT_ARBITER_MISSING = 5
EXIT_TRUST_FAIL = 6


class Reject(Exception):
    """输入不合法：拒绝装配，不产生输出。"""

    def __init__(self, code, message):
        Exception.__init__(self, message)
        self.code = code
        self.message = message


def _reject(code, message):
    raise Reject(code, message)


def _u32le(buf, off):
    return struct.unpack_from("<I", buf, off)[0]


def _u32be(buf, off):
    return struct.unpack_from(">I", buf, off)[0]


def _u64be(buf, off):
    return struct.unpack_from(">Q", buf, off)[0]


def _align_up(value, alignment):
    return (value + alignment - 1) // alignment * alignment


def _is_arm64_image(buf, off):
    if off < 0 or off + 64 > len(buf):
        return False
    return buf[off:off + 2] == b"MZ" and buf[off + 56:off + 60] == b"ARMd"


def sha256_bytes(data):
    return hashlib.sha256(data).hexdigest()


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def load_verifier():
    """从同目录加载 avb_verify.py（不引入第三方依赖）。"""
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "avb_verify.py")
    if not os.path.isfile(path):
        _reject("E_VERIFIER_MISSING", "同目录缺少 avb_verify.py：%s" % path)
    spec = importlib.util.spec_from_file_location("mz21_avb_verify", path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


# --------------------------------------------------------------------------
# 别名保护（realpath + samefile，含已存在硬链接）
# --------------------------------------------------------------------------

def _same_file(a, b):
    if os.path.realpath(a) == os.path.realpath(b):
        return True
    try:
        return os.path.samefile(a, b)
    except OSError:
        return False


def check_aliases(named):
    """named: [(label, path), ...]；任一别名即 Reject，且此函数在任何写操作之前调用。"""
    entries = [(label, path) for label, path in named if path]
    for i in range(len(entries)):
        for j in range(i + 1, len(entries)):
            l1, p1 = entries[i]
            l2, p2 = entries[j]
            if _same_file(p1, p2):
                _reject("E_ALIAS",
                        "%s 与 %s 指向同一文件（realpath 或硬链接）：%s / %s；"
                        "拒绝执行，未写任何文件" % (l1, l2, p1, p2))


# --------------------------------------------------------------------------
# 模板合法范围检查
# --------------------------------------------------------------------------

def inspect_template(stock, partition):
    """检查模板是否落在本工具的合法范围内；越界即 Reject。"""
    if len(stock) <= PAGE_SIZE * 3:
        _reject("E_TEMPLATE_SIZE", "模板过小（%d 字节），不像 boot 分区镜像" % len(stock))
    if len(stock) % PAGE_SIZE != 0:
        _reject("E_TEMPLATE_SIZE",
                "模板长度 %d 不是 %d 的整数倍（分区镜像必须页对齐）"
                % (len(stock), PAGE_SIZE))
    if stock[:8] != BOOT_MAGIC:
        _reject("E_TEMPLATE_MAGIC",
                "模板缺少 ANDROID! 魔数（前 8 字节 %r），不是 Android boot 镜像"
                % stock[:8])

    header_version = _u32le(stock, 40)
    if header_version not in HEADER_SIZE_BY_VERSION:
        _reject("E_HEADER_VERSION",
                "不支持的 boot header_version=%d（仅支持 v3/v4；v0-v2 布局不同，拒绝）"
                % header_version)
    header_size = _u32le(stock, 20)
    expected_header_size = HEADER_SIZE_BY_VERSION[header_version]
    if header_size != expected_header_size:
        _reject("E_HEADER_SIZE",
                "header_version=%d 要求 header_size=%d，模板为 %d（布局不受支持）"
                % (header_version, expected_header_size, header_size))

    reserved = [_u32le(stock, 24 + 4 * i) for i in range(4)]
    if any(reserved):
        _reject("E_TEMPLATE_HEADER_RESERVED",
                "模板 boot header reserved[4] 非零：%s（规范要求为 0，拒绝作为模板）"
                % ["0x%x" % r for r in reserved])

    kernel_size = _u32le(stock, 8)
    ramdisk_size = _u32le(stock, 12)
    signature_size = _u32le(stock, 1580) if header_version == 4 else 0

    if ramdisk_size != 0:
        _reject("E_RAMDISK_UNSUPPORTED",
                "模板 ramdisk_size=%d != 0：本工具不搬移/不重排 ramdisk 段，"
                "无法保证其内容与对齐，拒绝（GKI 布局应 ramdisk_size=0）"
                % ramdisk_size)
    if signature_size != 0:
        _reject("E_BOOT_SIGNATURE_UNSUPPORTED",
                "模板 boot v4 signature_size=%d != 0：替换内核会使 boot signature 失效，"
                "本工具既不重签也不保留错误签名，拒绝" % signature_size)
    if kernel_size == 0:
        _reject("E_TEMPLATE_KERNEL_EMPTY", "模板 kernel_size=0，无内核可作布局基准")

    kernel_offset = None
    layout = None
    if _is_arm64_image(stock, expected_header_size):
        kernel_offset = expected_header_size
        layout = "spec"
    else:
        page_offset = _align_up(expected_header_size, PAGE_SIZE)
        if (page_offset != expected_header_size
                and _is_arm64_image(stock, page_offset)
                and not any(stock[expected_header_size:page_offset])):
            kernel_offset = page_offset
            layout = "vendor_page_aligned"
        else:
            _reject("E_LAYOUT_UNKNOWN",
                    "无法确定 kernel 段偏移：offset %d 与页边界 0x%x 处都不是 arm64 Image"
                    % (expected_header_size, page_offset))

    kernel_end = kernel_offset + kernel_size
    if kernel_end > len(stock) - 64:
        _reject("E_TEMPLATE_OVERLAP",
                "模板 kernel 段 [%d,%d) 越过分区有效区（%d）"
                % (kernel_offset, kernel_end, len(stock) - 64))

    footer = stock[-64:]
    if footer[:4] != FOOTER_MAGIC:
        _reject("E_FOOTER_MAGIC",
                "模板末尾 64 字节不是 AVBf footer（magic=%r）；没有 AVB 容器不能作模板"
                % footer[:4])
    version_major = _u32be(footer, 4)
    version_minor = _u32be(footer, 8)
    if (version_major, version_minor) != (1, 0):
        _reject("E_FOOTER_VERSION",
                "模板 AVB footer 版本 %d.%d 不受支持（仅 1.0）"
                % (version_major, version_minor))
    original_image_size = _u64be(footer, 12)
    vbmeta_offset = _u64be(footer, 20)
    vbmeta_size = _u64be(footer, 28)
    if vbmeta_size < VBMETA_HEADER_SIZE:
        _reject("E_FOOTER_SIZE",
                "模板 footer vbmeta_size=%d 小于 256 字节头" % vbmeta_size)
    if vbmeta_offset % PAGE_SIZE != 0:
        _reject("E_FOOTER_ALIGN",
                "模板 footer vbmeta_offset=%d 未按 %d 字节页对齐"
                % (vbmeta_offset, PAGE_SIZE))
    if vbmeta_offset + vbmeta_size > len(stock) - 64:
        _reject("E_FOOTER_BOUNDS",
                "模板 footer 指向的 vbmeta [%d,%d) 越界（分区 %d 字节）"
                % (vbmeta_offset, vbmeta_offset + vbmeta_size, len(stock)))
    if any(footer[36:]):
        _reject("E_FOOTER_RESERVED", "模板 AVB footer reserved[28] 非零，拒绝")
    if original_image_size != vbmeta_offset:
        _reject("E_ORIG_SIZE_MISMATCH",
                "模板 footer original_image_size=%d != vbmeta_offset=%d，容器自相矛盾"
                % (original_image_size, vbmeta_offset))

    if kernel_end > vbmeta_offset or _align_up(kernel_end, PAGE_SIZE) > vbmeta_offset:
        _reject("E_TEMPLATE_OVERLAP",
                "模板段重叠：kernel 段 [%d,%d) 与其页对齐终点 %d 越过 vbmeta 起点 %d"
                % (kernel_offset, kernel_end,
                   _align_up(kernel_end, PAGE_SIZE), vbmeta_offset))

    vbmeta = stock[vbmeta_offset:vbmeta_offset + vbmeta_size]
    if len(vbmeta) < VBMETA_HEADER_SIZE or vbmeta[:4] != VBMETA_MAGIC:
        _reject("E_VBMETA_MAGIC", "模板 vbmeta 缺少 AVB0 魔数")

    partition_descriptors = scan_hash_descriptors(vbmeta)
    if not partition_descriptors:
        _reject("E_TEMPLATE_PARTITION",
                "模板 vbmeta 不含 hash descriptor，无法确认目标分区")
    names = [d["partition_name"] for d in partition_descriptors]
    if partition not in names:
        _reject("E_TEMPLATE_PARTITION",
                "模板与目标分区不匹配：模板 hash descriptor 分区名=%s，期望 %r"
                % (names, partition))

    for d in partition_descriptors:
        if d["partition_name"] == partition and d["image_size"] != vbmeta_offset:
            _reject("E_TEMPLATE_COVERAGE",
                    "模板自身 AVB 覆盖不完整：descriptor image_size=%d != vbmeta_offset=%d，"
                    "不能作为装配基准（拒绝在已损坏的容器上继续操作）"
                    % (d["image_size"], vbmeta_offset))

    return {
        "header_version": header_version,
        "header_size": header_size,
        "kernel_offset": kernel_offset,
        "kernel_size": kernel_size,
        "kernel_end": kernel_end,
        "layout": layout,
        "vbmeta_offset": vbmeta_offset,
        "vbmeta_size": vbmeta_size,
        "vbmeta": vbmeta,
        "partition_descriptor": [d for d in partition_descriptors
                                 if d["partition_name"] == partition][0],
    }


def scan_hash_descriptors(vbmeta):
    """最小化 descriptor 扫描：只取 hash descriptor 的分区名与 image_size。"""
    try:
        auth_size = _u64be(vbmeta, 12)
        aux_size = _u64be(vbmeta, 20)
        desc_offset = _u64be(vbmeta, 96)
        desc_size = _u64be(vbmeta, 104)
    except struct.error:
        _reject("E_VBMETA_MALFORMED", "模板 vbmeta header 截断")
    if VBMETA_HEADER_SIZE + auth_size + aux_size > len(vbmeta):
        _reject("E_VBMETA_MALFORMED",
                "模板 vbmeta 块大小越界：256+%d+%d > %d"
                % (auth_size, aux_size, len(vbmeta)))
    aux = vbmeta[VBMETA_HEADER_SIZE + auth_size:VBMETA_HEADER_SIZE + auth_size + aux_size]
    if desc_offset + desc_size > len(aux):
        _reject("E_VBMETA_MALFORMED", "模板 vbmeta descriptor 区间超出 aux block")

    block = aux[desc_offset:desc_offset + desc_size]
    found = []
    pos = 0
    while pos + 16 <= len(block):
        tag = _u64be(block, pos)
        num_bytes_following = _u64be(block, pos + 8)
        total = 16 + num_bytes_following
        if total > len(block) - pos:
            _reject("E_VBMETA_MALFORMED",
                    "模板 descriptor@%d 越过 descriptors 区块" % pos)
        if tag == DESCRIPTOR_HASH:
            body = block[pos + 16:pos + total]
            if len(body) < 116:
                _reject("E_VBMETA_MALFORMED", "模板 hash descriptor 载荷过短")
            image_size = _u64be(body, 0)
            name_len = _u32be(body, 40)
            salt_len = _u32be(body, 44)
            digest_len = _u32be(body, 48)
            if 116 + name_len + salt_len + digest_len > len(body):
                _reject("E_VBMETA_MALFORMED", "模板 hash descriptor 字段越界")
            name = body[116:116 + name_len].decode("utf-8", "replace")
            found.append({"partition_name": name, "image_size": image_size})
        pos += total
    return found


# --------------------------------------------------------------------------
# 内核 / cmdline 检查
# --------------------------------------------------------------------------

def inspect_kernel(kernel):
    if not kernel:
        _reject("E_KERNEL_EMPTY", "内核文件为空")
    if len(kernel) > 0xFFFFFFFF:
        _reject("E_KERNEL_TOO_BIG_FIELD",
                "内核 %d 字节超出 boot header kernel_size 的 u32 范围" % len(kernel))
    if not _is_arm64_image(kernel, 0):
        _reject("E_KERNEL_NOT_IMAGE",
                "内核缺少 arm64 Image 头（需要 offset 0 的 'MZ' 与 offset 56 的 'ARMd'）")


def inspect_cmdline(cmdline):
    if cmdline is None:
        return None
    raw = cmdline.encode("utf-8")
    if b"\x00" in raw:
        _reject("E_CMDLINE_NUL", "cmdline 含 NUL 字节")
    if len(raw) > 1535:
        _reject("E_CMDLINE_TOO_LONG",
                "cmdline %d 字节超过 1535（header 字段 1536 字节需留 1 字节 NUL）"
                % len(raw))
    return raw


# --------------------------------------------------------------------------
# 装配
# --------------------------------------------------------------------------

def assemble(stock, template, kernel, cmdline_raw, out_size):
    kernel_offset = template["kernel_offset"]
    new_kernel_end = kernel_offset + len(kernel)
    new_vbmeta_offset = _align_up(new_kernel_end, PAGE_SIZE)
    vbmeta_size = template["vbmeta_size"]
    if new_vbmeta_offset + vbmeta_size > out_size - 64:
        _reject("E_KERNEL_TOO_BIG",
                "新内核 %d 字节：装配后 vbmeta 需在 %d 起 %d 字节，超出分区容量 %d"
                % (len(kernel), new_vbmeta_offset, vbmeta_size, out_size))

    out = bytearray(out_size)
    header = bytearray(stock[:template["header_size"]])
    struct.pack_into("<I", header, 8, len(kernel))
    if cmdline_raw is not None:
        header[44:44 + 1536] = b"\x00" * 1536
        header[44:44 + len(cmdline_raw)] = cmdline_raw
    out[:template["header_size"]] = header
    out[kernel_offset:kernel_offset + len(kernel)] = kernel
    out[new_vbmeta_offset:new_vbmeta_offset + vbmeta_size] = template["vbmeta"]
    struct.pack_into(">4sIIQQQ28s", out, out_size - 64,
                     FOOTER_MAGIC, 1, 0, new_vbmeta_offset, new_vbmeta_offset,
                     vbmeta_size, b"\x00" * 28)
    return bytes(out), new_vbmeta_offset


# --------------------------------------------------------------------------
# 原子写 / 发布
# --------------------------------------------------------------------------

def _fsync_dir(path):
    try:
        fd = os.open(path, os.O_RDONLY)
    except OSError:
        return
    try:
        os.fsync(fd)
    except OSError:
        pass
    finally:
        os.close(fd)


def _write_temp(target_path, data):
    """在 target 所在目录创建唯一临时文件并写入 + fsync；返回临时文件路径。"""
    target_dir = os.path.dirname(os.path.abspath(target_path)) or "."
    base = os.path.basename(os.path.abspath(target_path))
    fd, tmp_path = tempfile.mkstemp(dir=target_dir,
                                    prefix=".mz21-boot-img.%s." % base,
                                    suffix=".tmp")
    try:
        with os.fdopen(fd, "wb") as f:
            f.write(data)
            f.flush()
            os.fsync(f.fileno())
    except BaseException:
        _unlink_quiet(tmp_path)
        raise
    return tmp_path


def _unlink_quiet(path):
    try:
        os.unlink(path)
    except OSError:
        pass


def publish_atomic(temp_path, out_path):
    """os.replace 到正式输出，并 fsync 目录。"""
    try:
        os.chmod(temp_path, 0o644)
    except OSError:
        pass
    os.replace(temp_path, out_path)
    _fsync_dir(os.path.dirname(os.path.abspath(out_path)) or ".")


def write_json_atomic(path, payload):
    data = (json.dumps(payload, indent=2, ensure_ascii=False) + "\n").encode("utf-8")
    tmp = _write_temp(path, data)
    try:
        os.chmod(tmp, 0o644)
    except OSError:
        pass
    os.replace(tmp, path)
    _fsync_dir(os.path.dirname(os.path.abspath(path)) or ".")


# --------------------------------------------------------------------------
# 输出
# --------------------------------------------------------------------------

def print_assembly(stock_path, kernel_path, kernel, template, out_bytes,
                   new_vbmeta_offset, cmdline_prefix_ok=True):
    print("template      : %s" % stock_path)
    print("  layout      : %s (kernel_offset=%d, header_size=%d, header_version=%d)"
          % (template["layout"], template["kernel_offset"],
             template["header_size"], template["header_version"]))
    print("  vbmeta      : off=0x%x size=%d sha256=%s"
          % (template["vbmeta_offset"], template["vbmeta_size"],
             sha256_bytes(template["vbmeta"])))
    print("kernel        : %s (%d B, sha256=%s)"
          % (kernel_path, len(kernel), sha256_bytes(kernel)))
    print("assembled     : %d B, sha256=%s"
          % (len(out_bytes), sha256_bytes(out_bytes)))
    print("  kernel off  : %d -> end %d; vbmeta off 0x%x (was 0x%x)"
          % (template["kernel_offset"], template["kernel_offset"] + len(kernel),
             new_vbmeta_offset, template["vbmeta_offset"]))
    print("  cmdline     : %r"
          % out_bytes[44:44 + 1536].split(b"\x00")[0].decode("utf-8", "replace"))
    print("  note        : vbmeta 字节原样搬运，未重签、未改 rollback index")


def report_exit_for(report):
    """把校验报告映射为发布阻断的退出码。

    正式发布的必要充分条件是：结构 PASS + avbtool PASS + TRUST=trusted。
    avbtool 用镜像内嵌公钥自洽 PASS 但未给 --trusted-key 时，trust_status 为
    untrusted —— 这不构成设备信任链，必须阻断正式输出（EXIT_TRUST_FAIL）。
    """
    if report.rejected:
        return EXIT_REJECT
    if not report.structure_ok:
        return EXIT_STRUCTURE_FAIL
    if report.avb_status == "NOT-RUN":
        return EXIT_ARBITER_MISSING
    if not report.avb_ok:
        return EXIT_AVB_FAIL
    if report.trust_status != "trusted":
        return EXIT_TRUST_FAIL
    return EXIT_OK


def main(argv=None):
    ap = argparse.ArgumentParser(
        description="按原厂模板装配 boot 镜像（R1：原子发布 + 别名保护；avbtool 为 AVB 裁决）")
    ap.add_argument("--stock-boot", required=True, help="原厂 boot 分区镜像（模板，只读）")
    ap.add_argument("--kernel", required=True, help="待装配的 arm64 Image")
    ap.add_argument("--out", default=None,
                    help="发布输出镜像路径（仅发布模式；诊断模式下禁止）")
    ap.add_argument("--partition", default="boot",
                    help="目标分区名（必须与模板 hash descriptor 一致，默认 boot）")
    ap.add_argument("--cmdline", default=None,
                    help="可选：覆写 header.cmdline（<=1535 字节，UTF-8）")
    ap.add_argument("--report-json", default=None,
                    help="可选：发布成功后的报告 JSON（仅发布模式；诊断模式下禁止）")
    ap.add_argument("--avbtool", default=None,
                    help="官方 AOSP avbtool.py 绝对路径（默认 MZ21_AVBTOOL 或已知候选）")
    ap.add_argument("--trusted-key", default=None,
                    help="显式受信公钥/私钥 PEM，交给 avbtool verify_image --key")
    ap.add_argument("--diagnostic-dir", default=None,
                    help="隔离诊断目录：只写 untrusted 工件，绝不触碰正式输出")
    ap.add_argument("--allow-untrusted-diagnostic", action="store_true",
                    help="与 --diagnostic-dir 同时使用，确认产出不可信、不可发布")
    ap.add_argument("--diagnostic-name", default="boot",
                    help="诊断工件基名（默认 boot -> boot.untrusted.img/.json）")
    ap.add_argument("--quiet", action="store_true", help="减少输出")
    args = ap.parse_args(argv)

    diagnostic = args.diagnostic_dir is not None
    try:
        # ---------- 模式与用法 ----------
        if diagnostic:
            if not args.allow_untrusted_diagnostic:
                _reject("E_DIAGNOSTIC_FLAG_REQUIRED",
                        "--diagnostic-dir 必须配 --allow-untrusted-diagnostic 显式确认")
            if args.out or args.report_json:
                _reject("E_DIAGNOSTIC_ISOLATED",
                        "诊断模式禁止 --out / --report-json（工件只写 --diagnostic-dir，"
                        "绝不触碰正式输出）")
            if not args.diagnostic_name or "/" in args.diagnostic_name:
                _reject("E_DIAGNOSTIC_NAME", "--diagnostic-name 必须是不含 '/' 的基名")
        else:
            if args.allow_untrusted_diagnostic:
                _reject("E_DIAGNOSTIC_FLAG_WITHOUT_DIR",
                        "--allow-untrusted-diagnostic 必须与 --diagnostic-dir 同时使用")
            if not args.out:
                _reject("E_OUT_REQUIRED", "发布模式必须给 --out")

        # ---------- 路径规范化（不写任何文件） ----------
        stock_path = os.path.realpath(args.stock_boot)
        kernel_path = os.path.realpath(args.kernel)
        out_path = os.path.realpath(args.out) if args.out else None
        report_json_path = os.path.realpath(args.report_json) if args.report_json else None
        diag_dir = os.path.realpath(args.diagnostic_dir) if args.diagnostic_dir else None
        trusted_key = os.path.realpath(args.trusted_key) if args.trusted_key else None

        check_aliases([
            ("--stock-boot", stock_path),
            ("--kernel", kernel_path),
            ("--out", out_path),
            ("--report-json", report_json_path),
            ("--diagnostic-dir", diag_dir),
            ("--trusted-key", trusted_key),
        ])

        if out_path and os.path.isdir(out_path):
            _reject("E_OUT_IS_DIR", "--out 指向目录：%s" % out_path)
        if report_json_path and os.path.isdir(report_json_path):
            _reject("E_REPORT_IS_DIR", "--report-json 指向目录：%s" % report_json_path)
        if out_path and not os.path.isdir(os.path.dirname(out_path)):
            _reject("E_OUT_PARENT_MISSING",
                    "--out 的父目录不存在：%s" % os.path.dirname(out_path))
        if report_json_path and not os.path.isdir(os.path.dirname(report_json_path)):
            _reject("E_REPORT_PARENT_MISSING",
                    "--report-json 的父目录不存在：%s"
                    % os.path.dirname(report_json_path))
        if trusted_key and not os.path.isfile(trusted_key):
            _reject("E_TRUSTED_KEY_NOT_FOUND", "--trusted-key 不存在：%s" % trusted_key)

        # ---------- 读取并检查输入（只读） ----------
        with open(stock_path, "rb") as f:
            stock = f.read()
        with open(kernel_path, "rb") as f:
            kernel = f.read()

        inspect_kernel(kernel)
        cmdline_raw = inspect_cmdline(args.cmdline)
        template = inspect_template(stock, args.partition)
        out_bytes, new_vbmeta_offset = assemble(stock, template, kernel,
                                                cmdline_raw, len(stock))

        avb_verify = load_verifier()
        if not args.quiet:
            print_assembly(stock_path, kernel_path, kernel, template, out_bytes,
                           new_vbmeta_offset)

        if diagnostic:
            return _run_diagnostic(args, avb_verify, out_bytes, template,
                                   kernel, new_vbmeta_offset, diag_dir, trusted_key,
                                   stock_path, kernel_path)
        return _run_publish(args, avb_verify, out_bytes, template,
                            kernel, new_vbmeta_offset, out_path, report_json_path,
                            trusted_key, stock_path, kernel_path)

    except Reject as e:
        sys.stderr.write("REJECT [%s] %s\n" % (e.code, e.message))
        sys.stderr.write("结论: 输入被拒绝，未写任何文件（正式输出不存在或保持原字节）。\n")
        return EXIT_REJECT
    except OSError as e:
        sys.stderr.write("ERROR [E_IO] %s\n" % e)
        sys.stderr.write("结论: IO 失败，未发布（正式输出不存在或保持原字节）。\n")
        return EXIT_USAGE


def _run_publish(args, avb_verify, out_bytes, template, kernel,
                 new_vbmeta_offset, out_path, report_json_path, trusted_key,
                 stock_path, kernel_path):
    """发布路径：临时文件 -> 结构自检 -> avbtool -> 结构 PASS + avbtool PASS +
    TRUST=trusted 三重通过才原子发布。"""
    tmp_path = None
    try:
        tmp_path = _write_temp(out_path, out_bytes)
        # verify_image 内部顺序固定：结构自检 -> avbtool；结构 FAIL 时不调用 avbtool
        report = avb_verify.verify_image(tmp_path, partition=args.partition,
                                         trusted_key=trusted_key,
                                         avbtool=args.avbtool,
                                         stop_on_structure_fail=True)
    except BaseException:
        if tmp_path:
            _unlink_quiet(tmp_path)
        raise

    if not args.quiet:
        print("")
        print(report.render(verbose=True))

    code = report_exit_for(report)
    if code != EXIT_OK:
        _unlink_quiet(tmp_path)
        _fsync_dir(os.path.dirname(out_path) or ".")
        sys.stderr.write(
            "\n结论: 未发布（exit=%d）。正式输出 %s %s；临时文件已删除。\n"
            % (code, out_path,
               "不存在" if not os.path.exists(out_path) else "保持原字节"))
        if code == EXIT_AVB_FAIL:
            sys.stderr.write(
                "      AVB 裁决 FAIL —— RELEASE BLOCKED。原因是替换内核后原厂 vbmeta 的\n"
                "      hash descriptor 不再匹配（且覆盖范围不足）。合法修复需厂商私钥重签\n"
                "      vbmeta；本工具不重签、不伪造、不绕过。留档请用隔离诊断模式：\n"
                "      --diagnostic-dir DIR --allow-untrusted-diagnostic\n")
        elif code == EXIT_ARBITER_MISSING:
            sys.stderr.write(
                "      avbtool 不可用（NOT-RUN）：无法做出 AVB 裁决，故拒绝发布。\n"
                "      用 --avbtool 指定官方 avbtool.py 的绝对路径。\n")
        elif code == EXIT_TRUST_FAIL:
            sys.stderr.write(
                "      AVB 自洽 PASS 但 TRUST=untrusted —— RELEASE BLOCKED。avbtool 未给\n"
                "      --key 时只用镜像内嵌公钥验证，只证明'镜像与自带公钥自洽'，不构成\n"
                "      设备信任链，不能作为正式发布依据。正式发布必须显式给出受信公钥：\n"
                "      --trusted-key <PEM 公钥>，且 avbtool verify_image --key 核验通过。\n"
                "      留档请用隔离诊断模式：\n"
                "      --diagnostic-dir DIR --allow-untrusted-diagnostic\n")
        return code

    publish_atomic(tmp_path, out_path)
    tmp_path = None

    if report_json_path:
        payload = report.to_dict()
        payload["published"] = True
        payload["path"] = out_path
        payload["out"] = out_path
        payload["out_sha256"] = sha256_file(out_path)
        try:
            write_json_atomic(report_json_path, payload)
        except OSError as e:
            # 镜像已原子发布成功；报告失败必须如实说明，不得回退成"未发布"
            sys.stderr.write(
                "\nWARNING [E_REPORT_WRITE] 镜像已发布到 %s（sha256=%s），"
                "但 --report-json 写入失败：%s\n"
                % (out_path, payload["out_sha256"], e))
            return EXIT_USAGE
        if not args.quiet:
            print("\nverify json  : %s" % report_json_path)

    print("published     : %s (%d B, sha256=%s)"
          % (out_path, os.path.getsize(out_path), sha256_file(out_path)))
    print("\n结论: 装配完成，结构 PASS + avbtool PASS + TRUST=trusted，已原子发布（exit=0）")
    return EXIT_OK


def _run_diagnostic(args, avb_verify, out_bytes, template, kernel,
                    new_vbmeta_offset, diag_dir, trusted_key,
                    stock_path, kernel_path):
    """隔离诊断：只写 untrusted 工件到调用者给定目录，始终非零退出。"""
    os.makedirs(diag_dir, exist_ok=True)
    img_path = os.path.join(diag_dir, "%s.untrusted.img" % args.diagnostic_name)
    json_path = os.path.join(diag_dir, "%s.untrusted.json" % args.diagnostic_name)

    # 诊断工件同样用原子写（同目录 mkstemp + replace），失败不留残片
    tmp_path = _write_temp(img_path, out_bytes)
    try:
        report = avb_verify.verify_image(tmp_path, partition=args.partition,
                                         trusted_key=trusted_key,
                                         avbtool=args.avbtool,
                                         stop_on_structure_fail=False)
    except BaseException:
        _unlink_quiet(tmp_path)
        raise
    publish_atomic(tmp_path, img_path)
    tmp_path = None

    payload = report.to_dict()
    payload.update({
        "untrusted": True,
        "diagnostic": True,
        "publish": False,
        "release_blocked": True,
        "avb_status": report.avb_status,
        "trust_status": report.trust_status,
        "note": ("隔离诊断工件：不可作为发布物，不可用于设备。"
                 "avbtool 裁决见 arbiter；嵌入公钥自洽 != 设备信任链。"),
        "image": {"path": img_path, "sha256": sha256_file(img_path),
                  "size": os.path.getsize(img_path)},
        "inputs": {"stock_boot": stock_path, "kernel": kernel_path,
                   "kernel_sha256": sha256_bytes(kernel),
                   "kernel_size": len(kernel)},
        "vbmeta": {"offset": template["vbmeta_offset"],
                   "size": template["vbmeta_size"],
                   "sha256": sha256_bytes(template["vbmeta"]),
                   "reused_from_template": True},
    })
    write_json_atomic(json_path, payload)

    if not args.quiet:
        print("")
        print(report.render(verbose=True))
    print("")
    print("UNTRUSTED DIAGNOSTIC (NOT A RELEASE)")
    print("  image       : %s (sha256=%s)" % (img_path, payload["image"]["sha256"]))
    print("  report      : %s" % json_path)
    print("  avb_status  : %s" % report.avb_status)
    print("  trust_status: %s" % report.trust_status)
    print("  结论: 诊断模式始终非零退出（exit=%d），未触碰任何正式输出。" % EXIT_AVB_FAIL)
    return EXIT_AVB_FAIL


if __name__ == "__main__":
    sys.exit(main())
