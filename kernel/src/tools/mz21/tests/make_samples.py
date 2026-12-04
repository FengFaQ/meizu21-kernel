#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""make_samples.py — 生成 boot/AVB 正样品与负样品（全部合成、离线）。

*** 警告 / WARNING ***
本文件内嵌的 RSA-2048 私钥 **只用于生成合成测试样本**，是公开的测试密钥，
不是任何真实厂商/设备密钥，也不用于、不能用于签名任何真实镜像。
`avb_verify.py` 与 `make-boot-img.py` 均不含私钥、不做签名。

R1 说明：AVB 载荷裁决已交给官方 avbtool，样品期望值随之调整：
  * 摘要/签名/树相关失败由 avbtool 输出归类（A_HASH_MISMATCH / V_SIGNATURE / A_HASHTREE_FAIL）；
  * `neg_bad_digest_field` 原先断言 V_DIGEST_FIELD（自研摘要比对），现由 avbtool 归为 V_SIGNATURE；
  * `neg_pubkey_n0inv` 原先断言 V_PUBKEY_N0INV（自研 n0inv 校验，已删除），现由 avbtool 归为 V_SIGNATURE；
  * `neg_flags` 原先断言 V_FLAGS FAIL，avbtool 不因此失败 -> 现为 WARN、整体 PASS；
  * 覆盖范围（A_COVERAGE_GAP）仍是本地结构算术，因为它不由 avbtool 判定。

产出：
  <outdir>/*.img, *.bin, *.pem, manifest.json
manifest.json 描述每个样本应由哪个工具、以什么参数、得到什么退出码与错误码。
"""

import argparse
import base64
import hashlib
import json
import os
import struct

# --------------------------------------------------------------------------
# TEST-ONLY RSA-2048 key（合成样本专用，禁止用于真实镜像）
# --------------------------------------------------------------------------
TEST_N = int(
    "b4af78de37add4d15e3ffd3517c95b46098a665c9c3523b0d4acc6c14d26cecd"
    "234c3cbc66b405d70bce15894f08acaa678076095161a30977bb38939f805c24f"
    "54c3e2f847e589d72d0874679f39b2e49b44395b1fb3afa3bded0e5db018488d"
    "8fb362594023d7de3c5e5cc1639e1dd30c3dcbd59690b434f5269cc04f0de743"
    "1a2ef35b0d745a51121691eb21992b8cdf98984504919916b279dcb765539afc"
    "5f9d773cfbae74d468bf618f96d554e281309bc0f8911450e4dc08d3b20be117"
    "eb01d04489d86cfa0b7ecf32dfccad1fd2515e154ea6ff46a8b78c13fd50d706"
    "b0b9520c374113f5bfc389ea7807561a46d05c1820276ab3d881efddb2aa34d", 16)
TEST_D = int(
    "fc902b0bb418b05ad8bbe95cc59b189295d377b20c47db53da74887ebb317bf1"
    "135e05a7f487bf82116648845e8d698de88f906f05eaccd2f72224bb75411f8c"
    "29b621569a8561a8f44cb84ab33ce9b592210037c749bdeefab1429f89ba5d60"
    "4cad19cafd5104536c87bbe7c349b586521bf5fa577895ddc88b1287b4805cf0"
    "fd6e047be4dbc257f5d479929658372fda4e49208198de26faaa493b0a20a962"
    "074003f5feeb40951a6b113580c05d5c6fc58213d7750dc8f1b7afebbd37cee5"
    "94efa8f8aa0b49c7c9e993bee89b59d341ef1016d3493cff09de075cee231323"
    "067e076dedf51973ec49634e49fb345bed65fcc3bbddd10796c3a702861689b", 16)
TEST_E = 65537
TEST_BITS = 2048

PAGE = 4096
BOOT_MAGIC = b"ANDROID!"
FOOTER_MAGIC = b"AVBf"
VBMETA_MAGIC = b"AVB0"
ALG_SHA256_RSA2048 = 1
SHA256_DIGEST_INFO = bytes.fromhex("3031300d060960864801650304020105000420")


def align_up(v, a=PAGE):
    return (v + a - 1) // a * a


def round_to_multiple(v, n):
    return (v + n - 1) // n * n


def sha256(data):
    return hashlib.sha256(data).digest()


# --------------------------------------------------------------------------
# AVB 结构构造
# --------------------------------------------------------------------------

def test_public_key_blob():
    n_bytes = TEST_BITS // 8
    n0inv = (-pow(TEST_N, -1, 1 << 32)) & 0xFFFFFFFF
    rr = pow(2, 2 * TEST_BITS, TEST_N)
    return (struct.pack(">II", TEST_BITS, n0inv)
            + TEST_N.to_bytes(n_bytes, "big")
            + rr.to_bytes(n_bytes, "big"))


def rsa_sign_digest(digest):
    k = (TEST_N.bit_length() + 7) // 8
    t = SHA256_DIGEST_INFO + digest
    em = b"\x00\x01" + b"\xff" * (k - len(t) - 3) + b"\x00" + t
    sig = pow(int.from_bytes(em, "big"), TEST_D, TEST_N)
    return sig.to_bytes(k, "big")


# --------------------------------------------------------------------------
# 仅供 --trusted-key 测试：把测试模数编码为 SPKI 公钥 PEM（无任何私钥材料）
# --------------------------------------------------------------------------

def _der_len(n):
    if n < 0x80:
        return bytes([n])
    b = n.to_bytes((n.bit_length() + 7) // 8, "big")
    return bytes([0x80 | len(b)]) + b


def _der_tlv(tag, body):
    return bytes([tag]) + _der_len(len(body)) + body


def _der_int(v):
    b = v.to_bytes((v.bit_length() + 7) // 8 or 1, "big")
    if b[0] & 0x80:
        b = b"\x00" + b
    return _der_tlv(0x02, b)


def rsa_public_key_pem(modulus, exponent=65537):
    """返回 PEM 编码的 RSA 公钥（SubjectPublicKeyInfo）。"""
    rsa_pub = _der_tlv(0x30, _der_int(modulus) + _der_int(exponent))
    # AlgorithmIdentifier: OID rsaEncryption + NULL
    alg = _der_tlv(0x30, bytes.fromhex("06092a864886f70d010101") + b"\x05\x00")
    spki = _der_tlv(0x30, alg + _der_tlv(0x03, b"\x00" + rsa_pub))
    b64 = base64.b64encode(spki).decode("ascii")
    lines = [b64[i:i + 64] for i in range(0, len(b64), 64)]
    return ("-----BEGIN PUBLIC KEY-----\n" + "\n".join(lines)
            + "\n-----END PUBLIC KEY-----\n")


def hash_descriptor(partition, image_size, salt, digest, flags=0):
    name = partition.encode("utf-8")
    nbf = round_to_multiple(116 + len(name) + len(salt) + len(digest), 8)
    body = (struct.pack(">Q", image_size)
            + b"sha256".ljust(32, b"\x00")
            + struct.pack(">IIII", len(name), len(salt), len(digest), flags)
            + b"\x00" * 60
            + name + salt + digest)
    body += b"\x00" * (nbf - len(body))
    return struct.pack(">QQ", 2, nbf) + body


def hashtree_descriptor(partition, image_size, tree_offset, tree_size,
                        data_block, hash_block, salt, root_digest, flags=0):
    name = partition.encode("utf-8")
    nbf = round_to_multiple(164 + len(name) + len(salt) + len(root_digest), 8)
    body = (struct.pack(">IQQQ", 1, image_size, tree_offset, tree_size)
            + struct.pack(">III", data_block, hash_block, 0)
            + struct.pack(">QQ", 0, 0)
            + b"sha256".ljust(32, b"\x00")
            + struct.pack(">IIII", len(name), len(salt), len(root_digest), flags)
            + b"\x00" * 60
            + name + salt + root_digest)
    body += b"\x00" * (nbf - len(body))
    return struct.pack(">QQ", 1, nbf) + body


def property_descriptor(key, value):
    k = key.encode("utf-8")
    v = value.encode("utf-8")
    nbf = round_to_multiple(16 + len(k) + 1 + len(v) + 1, 8)
    body = struct.pack(">QQ", len(k), len(v)) + k + b"\x00" + v + b"\x00"
    body += b"\x00" * (nbf - len(body))
    return struct.pack(">QQ", 0, nbf) + body


def build_vbmeta(descriptors_blob, rollback_index, flags=0,
                 algorithm=ALG_SHA256_RSA2048, release=b"MZ21 p10 test-only"):
    """签名：digest = H(header256 || aux)，signature = RSA_PKCS1_v1_5(digest)。

    TEST 密钥为 RSA-2048，因此算法固定为 SHA256_RSA2048（sig=256B）。
    """
    pubkey = test_public_key_blob()
    hash_offset, hash_size = 0, 32
    sig_offset, sig_size = 32, 256          # RSA-2048
    auth_size = sig_offset + sig_size       # 288
    pubkey_offset = len(descriptors_blob)
    aux_size = len(descriptors_blob) + len(pubkey)

    def make_header():
        header = bytearray(256)
        header[0:4] = VBMETA_MAGIC
        struct.pack_into(">II", header, 4, 1, 0)             # required 1.0
        struct.pack_into(">QQ", header, 12, auth_size, aux_size)
        struct.pack_into(">I", header, 28, algorithm)
        struct.pack_into(">QQ", header, 32, hash_offset, hash_size)
        struct.pack_into(">QQ", header, 48, sig_offset, sig_size)
        struct.pack_into(">QQ", header, 64, pubkey_offset, len(pubkey))
        struct.pack_into(">QQ", header, 80, 0, 0)            # pubkey metadata
        struct.pack_into(">QQ", header, 96, 0, len(descriptors_blob))
        struct.pack_into(">Q", header, 112, rollback_index)
        struct.pack_into(">I", header, 120, flags)
        struct.pack_into(">I", header, 124, 0)
        header[128:128 + len(release)] = release
        return bytes(header)

    aux = descriptors_blob + pubkey
    digest = sha256(make_header() + aux)
    auth = bytearray(auth_size)
    auth[hash_offset:hash_offset + hash_size] = digest
    sig = rsa_sign_digest(digest)
    assert len(sig) == sig_size, "签名长度 %d != %d" % (len(sig), sig_size)
    auth[sig_offset:sig_offset + sig_size] = sig
    return make_header() + bytes(auth) + aux


def build_boot_header(kernel_size, ramdisk_size=0, header_version=4,
                      os_version=0x1C00017A, cmdline=b"", signature_size=0):
    header_size = 1584 if header_version == 4 else 1580
    header = bytearray(1584 if header_version == 4 else 1580)
    header[0:8] = BOOT_MAGIC
    struct.pack_into("<I", header, 8, kernel_size)
    struct.pack_into("<I", header, 12, ramdisk_size)
    struct.pack_into("<I", header, 16, os_version)
    struct.pack_into("<I", header, 20, header_size)
    struct.pack_into("<I", header, 40, header_version)
    if cmdline:
        header[44:44 + len(cmdline)] = cmdline
    if header_version == 4:
        struct.pack_into("<I", header, 1580, signature_size)
    return bytes(header)


def build_kernel(size=8192, seed=0x90):
    kernel = bytearray([seed] * size)
    kernel[0:2] = b"MZ"
    kernel[56:60] = b"ARMd"
    return bytes(kernel)


def footer(vbmeta_offset, vbmeta_size, total_size, original_image_size=None):
    if original_image_size is None:
        original_image_size = vbmeta_offset
    return struct.pack(">4sIIQQQ28s", FOOTER_MAGIC, 1, 0, original_image_size,
                       vbmeta_offset, vbmeta_size, b"\x00" * 28)


def build_image(kernel, layout="spec", partition="boot", salt=b"\x11" * 32,
                total_size=65536, descriptor="hash", flags=0,
                coverage_slack=0, rollback_index=1696464000, props=None):
    """装配合成 boot 镜像；返回 (bytes, meta)。"""
    header_version = 4
    header_size = 1584
    kernel_offset = header_size if layout == "spec" else PAGE
    header = build_boot_header(len(kernel), header_version=header_version)
    kernel_end = kernel_offset + len(kernel)
    prefix = bytearray(total_size)
    prefix[0:header_size] = header
    prefix[kernel_offset:kernel_offset + len(kernel)] = kernel
    # prefix 中 kernel 之后保持 0

    if descriptor == "hash":
        vbmeta_offset = align_up(kernel_end)
        image_size = vbmeta_offset - coverage_slack
        digest = sha256(salt + bytes(prefix[:image_size]))
        desc = hash_descriptor(partition, image_size, salt, digest, flags=0)
        tree_offset = tree_size = 0
    elif descriptor == "hashtree":
        image_size = align_up(kernel_end)
        root, tree = build_hashtree(bytes(prefix[:image_size]), 4096, salt)
        tree_offset = image_size
        tree_size = len(tree)
        if tree_offset + tree_size > total_size:
            raise AssertionError("hashtree 无处安放")
        prefix[tree_offset:tree_offset + tree_size] = tree
        vbmeta_offset = align_up(tree_offset + tree_size)
        desc = hashtree_descriptor(partition, image_size, tree_offset,
                                   tree_size, 4096, 4096, salt, root, flags=0)
    else:
        raise AssertionError(descriptor)

    descs = desc
    for key, value in (props or []):
        descs += property_descriptor(key, value)
    vbmeta = build_vbmeta(descs, rollback_index, flags=flags)
    if vbmeta_offset + len(vbmeta) > total_size - 64:
        raise AssertionError("vbmeta 放不下")

    image = bytearray(prefix)
    image[vbmeta_offset:vbmeta_offset + len(vbmeta)] = vbmeta
    image[total_size - 64:total_size] = footer(vbmeta_offset, len(vbmeta), total_size)
    return bytes(image), {
        "kernel_offset": kernel_offset,
        "kernel_size": len(kernel),
        "kernel_end": kernel_end,
        "vbmeta_offset": vbmeta_offset,
        "vbmeta_size": len(vbmeta),
        "image_size": image_size,
        "tree_offset": tree_offset,
        "tree_size": tree_size,
        "desc_size": len(descs),
        "total_size": total_size,
        "auth_size": 288,
        "sig_offset": 32,
    }


def build_hashtree(data, block_size, salt):
    """与 avbtool/AOSP 一致的 32-bit sha256 Merkle 树（digest_padding=0）。"""
    digest_size = 32
    level_sizes = []
    size = len(data)
    while size > block_size:
        num_blocks = (size + block_size - 1) // block_size
        level_sizes.append(round_to_multiple(num_blocks * digest_size, block_size))
        size = level_sizes[-1]
    level_offsets = []
    for n in range(len(level_sizes)):
        level_offsets.append(sum(level_sizes[n + 1:]))

    tree = bytearray(sum(level_sizes))
    src_size = len(data)
    level_num = 0
    level_output = b""
    while src_size > block_size:
        outs = []
        remaining = src_size
        while remaining > 0:
            if level_num == 0:
                start = len(data) - remaining
                chunk = data[start:start + min(remaining, block_size)]
            else:
                start = level_offsets[level_num - 1] + src_size - remaining
                chunk = bytes(tree[start:start + block_size])
            h = hashlib.sha256()
            h.update(salt)
            h.update(chunk)
            remaining -= len(chunk)
            if len(chunk) < block_size:
                h.update(b"\x00" * (block_size - len(chunk)))
            outs.append(h.digest())
        level_output = b"".join(outs)
        level_output += b"\x00" * (round_to_multiple(len(level_output), block_size)
                                   - len(level_output))
        off = level_offsets[level_num]
        tree[off:off + len(level_output)] = level_output
        src_size = len(level_output)
        level_num += 1
    h = hashlib.sha256()
    h.update(salt)
    h.update(level_output)
    return h.digest(), bytes(tree)


# --------------------------------------------------------------------------
# 样本生成
# --------------------------------------------------------------------------

SAMPLES = []


def emit(outdir, name, data, entry):
    path = os.path.join(outdir, name)
    with open(path, "wb") as f:
        f.write(data)
    entry = dict(entry)
    entry["file"] = name
    SAMPLES.append(entry)
    return path


def patch(data, offset, new_bytes):
    buf = bytearray(data)
    buf[offset:offset + len(new_bytes)] = new_bytes
    return bytes(buf)


def main(argv=None):
    ap = argparse.ArgumentParser(description="生成 boot/AVB 合成正负样品")
    ap.add_argument("--outdir", required=True)
    args = ap.parse_args(argv)
    outdir = os.path.abspath(args.outdir)
    os.makedirs(outdir, exist_ok=True)

    kernel = build_kernel(8192)
    kernel_other = build_kernel(8192, seed=0x91)

    # ---------- 正样品：spec 布局，hash descriptor，覆盖完整 ----------
    pos, meta = build_image(kernel, layout="spec",
                            props=[("com.android.build.boot.os_version", "14")])
    emit(outdir, "pos_spec_boot.img", pos, {
        "tool": "verify", "args": ["--partition", "boot"],
        "exit": 0, "must_contain": ["STRUCTURE  : PASS", "AVB_PAYLOAD: PASS"]})

    # ---------- 正样品：vendor 页对齐布局（本机型原厂实际布局） ----------
    pos_v, meta_v = build_image(kernel, layout="vendor")
    emit(outdir, "pos_vendor_boot.img", pos_v, {
        "tool": "verify", "args": ["--partition", "boot"],
        "exit": 0, "must_contain": ["S_LAYOUT_VENDOR", "AVB_PAYLOAD: PASS"]})

    # ---------- 正样品：hashtree descriptor ----------
    # R1：A_HASHTREE_OK（自研 Merkle 重建）已删除，裁决改由 avbtool；
    #     本地只保留 descriptor 结构解析（A_HASHTREE_DESCRIPTOR）。
    pos_h, meta_h = build_image(kernel, layout="spec", descriptor="hashtree")
    emit(outdir, "pos_hashtree_boot.img", pos_h, {
        "tool": "verify", "args": ["--partition", "boot"],
        "exit": 0, "must_contain": ["A_HASHTREE_DESCRIPTOR", "AVB_PAYLOAD: PASS"]})

    # ---------- 负样品：结构拒绝（exit 2） ----------
    emit(outdir, "rej_not_boot.img", b"\x00" * 65536, {
        "tool": "verify", "args": [], "exit": 2, "must_contain": ["REJECT [E_NOT_BOOT_IMAGE]"]})

    buf = bytearray(pos)
    struct.pack_into("<I", buf, 40, 2)
    emit(outdir, "rej_header_v2.img", bytes(buf), {
        "tool": "verify", "args": [], "exit": 2, "must_contain": ["REJECT [E_HEADER_VERSION]"]})

    buf = bytearray(pos)
    struct.pack_into("<I", buf, 20, 1580)
    emit(outdir, "rej_header_size.img", bytes(buf), {
        "tool": "verify", "args": [], "exit": 2, "must_contain": ["REJECT [E_HEADER_SIZE]"]})

    # 破坏 kernel 魔数，使两种布局都无法识别
    no_magic_kernel = patch(kernel, 0, b"\x00\x00")
    no_magic_kernel = patch(no_magic_kernel, 56, b"\x00\x00\x00\x00")
    bad_layout, _ = build_image(no_magic_kernel, layout="spec")
    emit(outdir, "rej_layout_unknown.img", bad_layout, {
        "tool": "verify", "args": [], "exit": 2, "must_contain": ["REJECT [E_LAYOUT_UNKNOWN]"]})

    buf = bytearray(pos)
    struct.pack_into(">4s", buf, meta["total_size"] - 64, b"XXXX")
    emit(outdir, "rej_footer_magic.img", bytes(buf), {
        "tool": "verify", "args": [], "exit": 2, "must_contain": ["REJECT [E_FOOTER_MAGIC]"]})

    buf = bytearray(pos)
    struct.pack_into(">II", buf, meta["total_size"] - 60, 2, 0)
    emit(outdir, "rej_footer_version.img", bytes(buf), {
        "tool": "verify", "args": [], "exit": 2, "must_contain": ["REJECT [E_FOOTER_VERSION]"]})

    buf = bytearray(pos)
    struct.pack_into(">Q", buf, meta["total_size"] - 36, 0)
    emit(outdir, "rej_footer_size_zero.img", bytes(buf), {
        "tool": "verify", "args": [], "exit": 2, "must_contain": ["REJECT [E_FOOTER_SIZE]"]})

    buf = bytearray(pos)
    struct.pack_into(">Q", buf, meta["total_size"] - 44, meta["vbmeta_offset"] + 1)
    struct.pack_into(">Q", buf, meta["total_size"] - 52, meta["vbmeta_offset"] + 1)
    emit(outdir, "rej_footer_align.img", bytes(buf), {
        "tool": "verify", "args": [], "exit": 2, "must_contain": ["REJECT [E_FOOTER_ALIGN]"]})

    buf = bytearray(pos)
    buf[meta["vbmeta_offset"]:meta["vbmeta_offset"] + 4] = b"XXXX"
    emit(outdir, "rej_vbmeta_magic.img", bytes(buf), {
        "tool": "verify", "args": [], "exit": 2, "must_contain": ["REJECT [E_VBMETA_MAGIC]"]})

    buf = bytearray(pos)
    struct.pack_into(">I", buf, meta["vbmeta_offset"] + 4, 2)
    emit(outdir, "rej_vbmeta_required.img", bytes(buf), {
        "tool": "verify", "args": [], "exit": 2, "must_contain": ["REJECT [E_VBMETA_REQUIRED_VERSION]"]})

    # 把第一个 descriptor 的 num_bytes_following 改到越界
    buf = bytearray(pos)
    desc_off = meta["vbmeta_offset"] + 256 + meta["auth_size"]
    struct.pack_into(">Q", buf, desc_off + 8, 0xFFFF)
    emit(outdir, "rej_desc_overflow.img", bytes(buf), {
        "tool": "verify", "args": [], "exit": 2, "must_contain": ["REJECT [E_DESC_MALFORMED]"]})

    buf = bytearray(pos)
    struct.pack_into(">Q", buf, desc_off, 9)
    emit(outdir, "rej_desc_unknown_tag.img", bytes(buf), {
        "tool": "verify", "args": [], "exit": 2, "must_contain": ["REJECT [E_DESC_UNKNOWN_TAG]"]})

    # ---------- 负样品：AVB 载荷失败（exit 1，失败码由 avbtool 归类） ----------
    tampered = patch(pos, meta["kernel_offset"] + 0x100, b"\xde\xad\xbe\xef")
    emit(outdir, "neg_hash_mismatch.img", tampered, {
        "tool": "verify", "args": ["--partition", "boot"], "exit": 1,
        "must_contain": ["A_HASH_MISMATCH", "AVB_PAYLOAD: FAIL"]})

    buf = bytearray(pos)
    sig_abs = meta["vbmeta_offset"] + 256 + meta["sig_offset"]
    buf[sig_abs + 10] ^= 0xFF
    emit(outdir, "neg_bad_signature.img", bytes(buf), {
        "tool": "verify", "args": [], "exit": 1,
        "must_contain": ["V_SIGNATURE", "AVB_PAYLOAD: FAIL"]})

    # R1：V_DIGEST_FIELD 的自研比对已删除；auth 块 hash 字段被改动后，avbtool 的签名裁决即失败
    buf = bytearray(pos)
    buf[meta["vbmeta_offset"] + 256] ^= 0xFF
    emit(outdir, "neg_bad_digest_field.img", bytes(buf), {
        "tool": "verify", "args": [], "exit": 1,
        "must_contain": ["V_SIGNATURE"]})

    # R1：vbmeta flags 非零 avbtool 不判失败 -> 本地降级为 WARN，整体 PASS
    neg_flags, _ = build_image(kernel, layout="spec", flags=1)
    emit(outdir, "neg_flags.img", neg_flags, {
        "tool": "verify", "args": [], "exit": 0,
        "must_contain": ["V_FLAGS", "AVB_PAYLOAD: PASS"]})

    neg_gap, meta_gap = build_image(kernel, layout="spec", coverage_slack=4096)
    emit(outdir, "neg_coverage_gap.img", neg_gap, {
        "tool": "verify", "args": ["--partition", "boot"], "exit": 1,
        "must_contain": ["A_COVERAGE_GAP", "AVB_PAYLOAD: FAIL"]})

    neg_part, _ = build_image(kernel, layout="spec", partition="vendor_boot")
    emit(outdir, "neg_partition_mismatch.img", neg_part, {
        "tool": "verify", "args": ["--partition", "boot"], "exit": 1,
        "must_contain": ["A_PARTITION_MISMATCH"]})

    # R1：V_PUBKEY_N0INV（自研 n0inv 校验）已删除；公钥 blob 被改坏后 avbtool 归为签名失败
    buf = bytearray(pos)
    pubkey_abs = meta["vbmeta_offset"] + 256 + meta["auth_size"] + meta["desc_size"]
    struct.pack_into(">I", buf, pubkey_abs + 4, 0x12345678)
    emit(outdir, "neg_pubkey_n0inv.img", bytes(buf), {
        "tool": "verify", "args": [], "exit": 1,
        "must_contain": ["V_SIGNATURE"]})

    tampered_h = patch(pos_h, meta_h["kernel_offset"] + 0x40, b"\x00\x00\x00\x00")
    emit(outdir, "neg_hashtree_tampered.img", tampered_h, {
        "tool": "verify", "args": ["--partition", "boot"], "exit": 1,
        "must_contain": ["A_HASHTREE_FAIL"]})

    # kernel_size 撑到 vbmeta 区域（段重叠）
    buf = bytearray(pos)
    struct.pack_into("<I", buf, 8, meta["image_size"] + 4096)
    emit(outdir, "neg_kernel_overlap.img", bytes(buf), {
        "tool": "verify", "args": [], "exit": 1,
        "must_contain": ["S_SECTION_OVERLAP"]})

    # ---------- 打包器门禁样品 ----------
    tpl = pos
    emit(outdir, "tpl_ok.img", tpl, {"tool": "none"})
    emit(outdir, "kernel_ok.bin", kernel_other, {"tool": "none"})
    emit(outdir, "kernel_same.bin", kernel, {"tool": "none"})
    emit(outdir, "kernel_bad.bin", b"\x00" * 4096, {"tool": "none"})
    emit(outdir, "kernel_big.bin", build_kernel(60000), {"tool": "none"})
    buf = bytearray(pos)
    buf[12:16] = struct.pack("<I", 4096)
    emit(outdir, "tpl_ramdisk.img", bytes(buf), {
        "tool": "pack", "kernel": "kernel_ok.bin", "exit": 2,
        "must_contain": ["REJECT [E_RAMDISK_UNSUPPORTED]"]})

    buf = bytearray(pos)
    struct.pack_into("<I", buf, 1580, 4096)
    emit(outdir, "tpl_bootsig.img", bytes(buf), {
        "tool": "pack", "kernel": "kernel_ok.bin", "exit": 2,
        "must_contain": ["REJECT [E_BOOT_SIGNATURE_UNSUPPORTED]"]})

    buf = bytearray(pos)
    struct.pack_into("<I", buf, 40, 2)
    emit(outdir, "tpl_header_v2.img", bytes(buf), {
        "tool": "pack", "kernel": "kernel_ok.bin", "exit": 2,
        "must_contain": ["REJECT [E_HEADER_VERSION]"]})

    buf = bytearray(pos)
    struct.pack_into(">4s", buf, meta["total_size"] - 64, b"XXXX")
    emit(outdir, "tpl_footer_magic.img", bytes(buf), {
        "tool": "pack", "kernel": "kernel_ok.bin", "exit": 2,
        "must_contain": ["REJECT [E_FOOTER_MAGIC]"]})

    buf = bytearray(pos)
    struct.pack_into(">II", buf, meta["total_size"] - 60, 2, 0)
    emit(outdir, "tpl_footer_version.img", bytes(buf), {
        "tool": "pack", "kernel": "kernel_ok.bin", "exit": 2,
        "must_contain": ["REJECT [E_FOOTER_VERSION]"]})

    buf = bytearray(pos)
    struct.pack_into(">Q", buf, meta["total_size"] - 36, 0)
    emit(outdir, "tpl_footer_size_zero.img", bytes(buf), {
        "tool": "pack", "kernel": "kernel_ok.bin", "exit": 2,
        "must_contain": ["REJECT [E_FOOTER_SIZE]"]})

    buf = bytearray(pos)
    struct.pack_into(">Q", buf, meta["total_size"] - 44, meta["vbmeta_offset"] + 1)
    emit(outdir, "tpl_footer_align.img", bytes(buf), {
        "tool": "pack", "kernel": "kernel_ok.bin", "exit": 2,
        "must_contain": ["REJECT [E_FOOTER_ALIGN]"]})

    buf = bytearray(pos)
    struct.pack_into("<I", buf, 8, meta["image_size"] + 4096)
    emit(outdir, "tpl_overlap.img", bytes(buf), {
        "tool": "pack", "kernel": "kernel_ok.bin", "exit": 2,
        "must_contain": ["REJECT [E_TEMPLATE_OVERLAP]"]})

    emit(outdir, "tpl_layout_bad.img", bad_layout, {
        "tool": "pack", "kernel": "kernel_ok.bin", "exit": 2,
        "must_contain": ["REJECT [E_LAYOUT_UNKNOWN]"]})

    tpl_part, _ = build_image(kernel, layout="spec", partition="vendor_boot")
    emit(outdir, "tpl_partition_vendor_boot.img", tpl_part, {
        "tool": "pack", "kernel": "kernel_ok.bin", "exit": 2,
        "must_contain": ["REJECT [E_TEMPLATE_PARTITION]"]})

    emit(outdir, "tpl_coverage_gap.img", neg_gap, {
        "tool": "pack", "kernel": "kernel_ok.bin", "exit": 2,
        "must_contain": ["REJECT [E_TEMPLATE_COVERAGE]"]})

    # 装配正/负向：同内核重打包 → AVB PASS；正式发布还要求 TRUST=trusted，
    # 即必须显式给 --trusted-key（合成样品的 PEM 由本测试密钥生成）。
    emit(outdir, "pack_noop", b"", {
        "tool": "pack", "template": "tpl_ok.img", "kernel": "kernel_same.bin",
        "trusted_key": "test_avb_pub.pem",
        "exit": 0,
        "must_contain": ["AVB 载荷验证通过", "TRUST      : trusted", "已原子发布"]})
    emit(outdir, "pack_noop_untrusted", b"", {
        "tool": "pack", "template": "tpl_ok.img", "kernel": "kernel_same.bin",
        "exit": 6,
        "must_contain": ["RELEASE BLOCKED", "TRUST=untrusted", "--trusted-key",
                         "未发布"]})
    emit(outdir, "pack_changed_kernel", b"", {
        "tool": "pack", "template": "tpl_ok.img", "kernel": "kernel_ok.bin",
        "exit": 3,
        "must_contain": ["RELEASE BLOCKED", "A_HASH_MISMATCH", "未发布"]})
    emit(outdir, "pack_kernel_bad", b"", {
        "tool": "pack", "template": "tpl_ok.img", "kernel": "kernel_bad.bin",
        "exit": 2, "must_contain": ["REJECT [E_KERNEL_NOT_IMAGE]"]})
    emit(outdir, "pack_kernel_big", b"", {
        "tool": "pack", "template": "tpl_ok.img", "kernel": "kernel_big.bin",
        "exit": 2, "must_contain": ["REJECT [E_KERNEL_TOO_BIG]"]})

    # ---------- --trusted-key 测试用的公钥 PEM（仅公钥，无任何私钥材料） ----------
    pem = rsa_public_key_pem(TEST_N)
    with open(os.path.join(outdir, "test_avb_pub.pem"), "w") as f:
        f.write(pem)
    wrong_modulus = (TEST_N ^ (1 << 1001)) | 1
    with open(os.path.join(outdir, "test_avb_pub_wrong.pem"), "w") as f:
        f.write(rsa_public_key_pem(wrong_modulus))

    manifest = {
        "note": "全部样本为合成数据；内嵌 RSA 私钥为公开测试密钥，仅用于生成样品。",
        "test_key_bits": TEST_BITS,
        "test_key_modulus_sha256": hashlib.sha256(str(TEST_N).encode()).hexdigest(),
        "trusted_key_pem": "test_avb_pub.pem",
        "trusted_key_pem_wrong": "test_avb_pub_wrong.pem",
        "samples": SAMPLES,
    }
    with open(os.path.join(outdir, "manifest.json"), "w") as f:
        json.dump(manifest, f, indent=2, ensure_ascii=False)
    print("wrote %d samples + manifest.json -> %s" % (len(SAMPLES), outdir))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
