/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * I54-07: stock camera.ko LOCAL DW9784 normal reset @ .text+0x163f18.
 *
 * This is the LOCAL variant (564 bytes) that the stock firmware-upgrade
 * post-write path calls before the checksum at 0x165170.  It is distinct
 * from the already-recovered GLOBAL dw9784_ois_reset @0x15f14c.
 *
 * The sequence is fixed and verified from the stock ELF and offline replay:
 *   0xd002 = 1, udelay(4000), 0xd001 = 1, 25 x udelay(1000),
 *   0xebf1 = 0x56fa, all WORD register / WORD data / size 1.
 * The stock operands 0x01062560 and 0x00418958 are the constant forms of
 * 4000 us and 1000 us (multiplied by 4295 on arm64), so this source uses
 * the real microsecond values.
 *
 * The caller owns the controller reference and ctrl->ois_mutex and invokes
 * this in process context.  This leaf takes no lock, performs no probing,
 * registers nothing and is not exported.
 */
#ifndef _MZ_DW9784_LOCAL_POSTRESET_H_
#define _MZ_DW9784_LOCAL_POSTRESET_H_

#include <linux/types.h>

struct cam_ois_ctrl_t;

/*
 * Run the fixed stock LOCAL post-write reset.
 *
 * Returns 0 when all three writes completed without error, the first
 * negative write error when any step failed, or -EIO if a helper returned
 * an unexpected positive value.  Every later fixed step is still executed
 * after a failed step, matching the stock body; the return value exists so
 * a future caller can refuse to report a success it did not observe.
 *
 * -EINVAL if @ctrl is NULL.
 */
int mz_dw9784_local_postreset(struct cam_ois_ctrl_t *ctrl);

#endif /* _MZ_DW9784_LOCAL_POSTRESET_H_ */
