/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * I54 cold07: DW9784 OIS calibration store, final stage.
 *
 * Module-internal entry point; the symbol stays inside camera.ko.
 */
#ifndef _MZ_DW9784_CAL_STORE_H_
#define _MZ_DW9784_CAL_STORE_H_

struct cam_ois_ctrl_t;

int mz_dw9784_cal_store(struct cam_ois_ctrl_t *ctrl);

#endif /* _MZ_DW9784_CAL_STORE_H_ */
