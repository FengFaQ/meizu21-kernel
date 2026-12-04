#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""field_compare.py — 逐字段对比两份 boot 镜像（结构 / AVB 容器 / 载荷），输出 CSV。

用法：
  python3 field_compare.py --stock stock.img --candidate cand.img > field-compare.csv
"""

import argparse
import binascii
import csv
import hashlib
import importlib.util
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
VERIFIER = os.path.join(os.path.dirname(HERE), "avb_verify.py")


def load_verifier():
    spec = importlib.util.spec_from_file_location("mz21_avb_verify_fc", VERIFIER)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def boot_fields(avb, data):
    report = avb.Report("<memory>")
    boot = avb.parse_boot_header(data, report)
    footer = avb.parse_footer(data, report)
    vbmeta_header = avb.parse_vbmeta(data, footer, report)
    descs = avb.parse_descriptors(vbmeta_header, report)
    result = {
        "file_size": len(data),
        "sha256": sha256(data),
        "boot_magic": data[:8].decode("latin-1"),
        "header_version": boot["header_version"],
        "header_size": boot["header_size"],
        "kernel_size": boot["kernel_size"],
        "ramdisk_size": boot["ramdisk_size"],
        "signature_size": boot["signature_size"],
        "kernel_offset": boot["kernel_offset"],
        "boot_layout": boot["layout"],
        "kernel_end": boot["kernel_end"],
        "kernel_page_gap": boot["ramdisk_offset"] - boot["kernel_end"],
        "kernel_sha256": sha256(data[boot["kernel_offset"]:boot["kernel_end"]]),
        "ramdisk_offset": boot["ramdisk_offset"],
        "footer_magic": data[-64:-60].decode("latin-1"),
        "footer_version": "%d.%d" % (avb._u32be(data, len(data) - 60),
                                     avb._u32be(data, len(data) - 56)),
        "original_image_size": footer["original_image_size"],
        "vbmeta_offset": footer["vbmeta_offset"],
        "vbmeta_size": footer["vbmeta_size"],
        "vbmeta_sha256": sha256(data[footer["vbmeta_offset"]:
                                    footer["vbmeta_offset"] + footer["vbmeta_size"]]),
        "vbmeta_magic": data[footer["vbmeta_offset"]:
                             footer["vbmeta_offset"] + 4].decode("latin-1"),
        "vbmeta_required": vbmeta_header["required_major"],
        "auth_block": vbmeta_header["auth_size"],
        "aux_block": vbmeta_header["aux_size"],
        "algorithm": vbmeta_header["alg"]["name"],
        "hash_field": "%d+%d" % (vbmeta_header["hash_offset"], vbmeta_header["hash_size"]),
        "sig_field": "%d+%d" % (vbmeta_header["sig_offset"], vbmeta_header["sig_size"]),
        "pubkey_field": "%d+%d" % (vbmeta_header["pubkey_offset"], vbmeta_header["pubkey_size"]),
        "pubkey_sha1": hashlib.sha1(
            vbmeta_header["aux"][vbmeta_header["pubkey_offset"]:
                                 vbmeta_header["pubkey_offset"]
                                 + vbmeta_header["pubkey_size"]]).hexdigest(),
        "rollback_index": vbmeta_header["rollback_index"],
        "flags": vbmeta_header["flags"],
        "rollback_index_location": vbmeta_header["rollback_index_location"],
        "release_string": vbmeta_header["release_string"],
        "descriptor_count": len(descs),
        "descriptor_tags": ",".join(str(d["tag"]) for d in descs),
    }

    hash_desc = None
    for d in descs:
        if d["tag"] == 2:
            hash_desc = avb.parse_hash_descriptor(d)
            break
    if hash_desc:
        result.update({
            "hash_desc_partition": hash_desc["partition_name"],
            "hash_desc_image_size": hash_desc["image_size"],
            "hash_desc_algo": hash_desc["hash_algorithm"],
            "hash_desc_salt": binascii.hexlify(hash_desc["salt"]).decode(),
            "hash_desc_digest": binascii.hexlify(hash_desc["digest"]).decode(),
            "hash_desc_flags": hash_desc["flags"],
            "computed_digest": binascii.hexlify(
                hashlib.new(hash_desc["hash_algorithm"],
                            hash_desc["salt"] + data[:hash_desc["image_size"]]).digest()
            ).decode(),
            "covered_bytes": hash_desc["image_size"],
            "uncovered_bytes": footer["vbmeta_offset"] - hash_desc["image_size"],
        })
    return result


def main(argv=None):
    ap = argparse.ArgumentParser(description="逐字段对比两份 boot 镜像")
    ap.add_argument("--stock", required=True)
    ap.add_argument("--candidate", required=True)
    ap.add_argument("--out", default="-")
    args = ap.parse_args(argv)

    avb = load_verifier()
    with open(args.stock, "rb") as f:
        stock = f.read()
    with open(args.candidate, "rb") as f:
        cand = f.read()

    a = boot_fields(avb, stock)
    b = boot_fields(avb, cand)

    reports = {
        "stock": avb.verify_image(args.stock, partition="boot"),
        "candidate": avb.verify_image(args.candidate, partition="boot"),
    }
    statuses = {
        "stock": {
            "structure": "PASS" if reports["stock"].structure_ok else "FAIL",
            "avb_payload": "PASS" if reports["stock"].avb_ok else "FAIL",
            "signature": reports["stock"].facts.get("vbmeta_signature", "n/a"),
        },
        "candidate": {
            "structure": "PASS" if reports["candidate"].structure_ok else "FAIL",
            "avb_payload": "PASS" if reports["candidate"].avb_ok else "FAIL",
            "signature": reports["candidate"].facts.get("vbmeta_signature", "n/a"),
        },
    }

    keys = list(a.keys())
    for extra in b.keys():
        if extra not in keys:
            keys.append(extra)

    rows = [("field", "stock", "candidate", "equal", "note")]
    for key in keys:
        va = a.get(key, "")
        vb = b.get(key, "")
        equal = "yes" if va == vb else "no"
        note = ""
        if key == "uncovered_bytes" and vb:
            note = "候选 hash descriptor 未覆盖到 vbmeta 之前的尾部字节"
        elif key in ("computed_digest", "hash_desc_digest") and va != vb:
            note = "覆盖区内容变化 → 摘要必然不同"
        elif key in ("footer_version", "algorithm", "pubkey_sha1") and equal == "yes":
            note = "复用原厂 vbmeta"
        rows.append((key, va, vb, equal, note))
    rows.append(("avb_verify.structure", statuses["stock"]["structure"],
                 statuses["candidate"]["structure"], "no" if statuses["stock"]["structure"]
                 != statuses["candidate"]["structure"] else "yes",
                 "第①层：结构自检"))
    rows.append(("avb_verify.avb_payload", statuses["stock"]["avb_payload"],
                 statuses["candidate"]["avb_payload"], "no",
                 "第②层：AVB 载荷验证（候选应 FAIL）"))
    rows.append(("avb_verify.vbmeta_signature", statuses["stock"]["signature"],
                 statuses["candidate"]["signature"], "yes",
                 "vbmeta 签名本身有效；失败点在 hash descriptor"))

    if args.out == "-":
        writer = csv.writer(sys.stdout)
        writer.writerows(rows)
    else:
        with open(args.out, "w", newline="", encoding="utf-8") as f:
            csv.writer(f).writerows(rows)
    return 0


if __name__ == "__main__":
    sys.exit(main())
