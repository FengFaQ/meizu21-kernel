/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * I54-07: the stock OIS "sanity" write-back command.
 *
 * Reuses the already-verified kernel helper instead of re-deriving the
 * controller layout: the single fixed I2C write is issued through
 * mz_camera_i2c_write_bytes(), whose real declaration lives in
 * ../../02/src/cold07-reset/mz_ois_kernel_control.h and which is staged
 * side by side with this pair at build time.
 *
 * The caller holds ctrl->ois_mutex for the duration of the call; this leaf
 * takes no lock, registers nothing and performs no probing.
 *
 * No EXPORT_SYMBOL: the symbol stays inside camera.ko.
 */
#ifndef _MZ_OIS_SANITY_COMMAND_H_
#define _MZ_OIS_SANITY_COMMAND_H_

#include <linux/types.h>

struct cam_ois_ctrl_t;

/*
 * Issue the one fixed stock command for the sanity outcome:
 *   failed == false -> WORD addr 0x0000, BYTE data 1
 *   failed == true  -> WORD addr 0x847f, BYTE data 0
 * Both are size 1.  Returns the helper's result unchanged.
 */
int mz_ois_sanity_command(struct cam_ois_ctrl_t *ctrl, bool failed);

#endif /* _MZ_OIS_SANITY_COMMAND_H_ */
