/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * I54-07: real kernel-side model of the stock camera.ko leaf
 *   dw9784_wait_check_register @ .text+0x15f498
 *
 * Constants are taken verbatim from the recovered host model
 *   src/dw9784-wait-check-register/dw9784_wait_check_register.h
 * (sha256 0bc3420e02814184c5607e43b386a71512d6ad868c15181122eafdbff9c3ea3c,
 *  implementation .c sha256
 *  b86e5ab7f144d0eb21024726601482f338bbae922cd850520ada1337897a2680).
 *
 * The stock leaf polls the single fixed status word at 0x7010 with a
 * 2-byte bus read until it equals the caller's expected 32-bit value.  It
 * never writes the bus and never touches another register.
 *
 * Facts fixed by the stock disassembly (do not "improve" them):
 *   - read        : camera_io_dev_read(ctx+0xcb8, 0x7010, &value, 2, 2, 1),
 *                   WORD address type, WORD data type, is_probing = 1,
 *                   into a u32 zeroed once at 0x15f4e0.
 *   - compare     : full 32-bit carrier, no mask (0x15f4f0..0x15f4f8).
 *   - retry bound : w22 runs 0..0xc7; at 0xc7 the leaf times out before the
 *                   next delay (0x15f4fc/0x15f584).  With the initial read
 *                   that is 199 re-read rounds, 200 reads maximum.
 *   - delay unit  : 100 x __const_udelay(0x00418958).  On arm64
 *                   0x00418958 == 1000 * 0x10c7, i.e. the constant form of
 *                   udelay(1000) = 1 ms, so one round is ~100 ms and the
 *                   bound is ~19.9 s.
 *   - success     : value == expected -> return 0.
 *   - timeout     : 0x15f584 logs "[dw9784_wait_check_register]fail: 0x%04X"
 *                   then returns -1.
 *   - read error  : 0x15f540 logs "%s: read reg:0x%x fail. return:%d." and
 *                   falls through to 0x15f574, which returns 0.  The model
 *                   preserves that "read failure looks like success" quirk.
 */
#ifndef _MZ_DW9784_WAIT_KERNEL_H_
#define _MZ_DW9784_WAIT_KERNEL_H_

#include <linux/types.h>

struct camera_io_master;

/* The only register any proven call site passes (w1 = 0x7010). */
#define MZ_DW9784_WAIT_STATUS_REG	0x7010u

/* camera_io_dev_read(..., 2, 2, 1): two-byte status word, no mask. */
#define MZ_DW9784_WAIT_STATUS_WIDTH	2u

/* w22 == 0xc7 is the terminal poll index (0x15f4fc / 0x15f584). */
#define MZ_DW9784_WAIT_RETRY_LIMIT	0xc7u

/* Initial read + retries: 200 reads at most. */
#define MZ_DW9784_WAIT_MAX_READS	(MZ_DW9784_WAIT_RETRY_LIMIT + 1u)

/* Inner delay loop: mov x23, #-0x64 / adds / b.lo -> 100 iterations. */
#define MZ_DW9784_WAIT_DELAY_ITERS	100u

/* Each iteration is udelay(1000) == __const_udelay(0x00418958). */
#define MZ_DW9784_WAIT_DELAY_US		1000u
#define MZ_DW9784_WAIT_DELAY_XLOOPS	0x00418958u

/*
 * Poll MZ_DW9784_WAIT_STATUS_REG until the full 32-bit carrier equals
 * @expected.
 *
 * return  0  match, or a failed camera_io_dev_read() (stock read-error path)
 * return -1  no match after MZ_DW9784_WAIT_MAX_READS reads (stock timeout)
 *
 * @io must be the live controller's io_master_info (stock ctx+0xcb8); the
 * stock leaf never checks it.  A NULL guard is deliberately not added here:
 * this is a straight source adaptation, and every proven caller is inside
 * the bound OIS controller.
 */
int mz_dw9784_wait_check_register(struct camera_io_master *io, u32 expected);

#endif /* _MZ_DW9784_WAIT_KERNEL_H_ */
