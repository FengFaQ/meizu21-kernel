/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * I54-02: DW9784 gyro readback stage entry.
 *
 * Typed entry for the stock gyro sequence completed by
 * mz_dw9784_gyro_run.c. The body lives in the .c; callers only need the
 * controller type and this prototype.
 */
#ifndef _MZ_DW9784_GYRO_RUN_H_
#define _MZ_DW9784_GYRO_RUN_H_

struct cam_ois_ctrl_t;

int mz_dw9784_gyro_run(struct cam_ois_ctrl_t *ctrl);

#endif /* _MZ_DW9784_GYRO_RUN_H_ */
