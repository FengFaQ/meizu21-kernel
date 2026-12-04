/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Minimal declaration set for the datarmnet MAP framing types.
 *
 * The published datarmnet-ext drop does not include the datarmnet "core"
 * tree (vendor/qcom/opensource/datarmnet/core), so this header is not part of
 * the vendor source.  Content is reconstructed from the ROM module itself and
 * verified by byte-identical code generation:
 *
 *  - ROM rmnet_perf_tether.ko, DATARMNET136e008d70 (cmd hook):
 *      .text+0xb2c  ldrb  w9,[x8]        ; map header byte 0
 *      .text+0xb38  orr   w9,w9,#0x80    ; cd_bit is bit 7 -> u8 pad_len:6,
 *                                        ; reserved_bit:1, cd_bit:1
 *      .text+0xb30  strh  w10,[x8,#0x2]  ; pkt_len at offset 2 -> 4-byte hdr
 *  - payload layout: alloc_skb(16), memset 16, rmnet_map_header (4) +
 *    rmnet_map_control_command_header (8) + control payload (4) = 16.
 *    The cmd header size of 8 follows from the writes at data+0xc/0xe being
 *    the first two u8 fields of the 4-byte control payload that starts at
 *    data + 4 + sizeof(cmd header).
 *
 * Only type declarations live here; no implementation is provided or faked.
 */
#ifndef _RMNET_MAP_H_
#define _RMNET_MAP_H_

#include <linux/types.h>
#include <linux/skbuff.h>
#include <linux/if_ether.h>
#include <linux/ip.h>
#include <linux/ipv6.h>
#include <linux/tcp.h>
#include <linux/byteorder/generic.h>

struct rmnet_map_header {
#if defined(__LITTLE_ENDIAN_BITFIELD)
	u8 pad_len:6;
	u8 reserved_bit:1;
	u8 cd_bit:1;
#elif defined(__BIG_ENDIAN_BITFIELD)
	u8 cd_bit:1;
	u8 reserved_bit:1;
	u8 pad_len:6;
#else
#error	"Please fix <asm/byteorder.h>"
#endif
	__be16 pkt_len;
}; /* NOT __packed: ROM stores pkt_len at +2 (4-byte header; __packed
    * would put it at +1 and shift the whole MAP payload by one byte) */

/* 8 bytes on aarch64 (command_name, bitfield byte, reserved2, data_len,
 * reserved3); only command_name is written by this module. */
struct rmnet_map_control_command_header {
	u8 command_name;
#if defined(__LITTLE_ENDIAN_BITFIELD)
	u8 cmd_type:2;
	u8 reserved:6;
#elif defined(__BIG_ENDIAN_BITFIELD)
	u8 reserved:6;
	u8 cmd_type:2;
#else
#error	"Please fix <asm/byteorder.h>"
#endif
	u8 reserved2;
	__be16 data_len;
	u8 reserved3[2];
};

#endif /* _RMNET_MAP_H_ */
