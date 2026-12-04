// SPDX-License-Identifier: GPL-2.0-only
/*
 * I54 cold07: DW9784 OIS calibration store, final stage.
 *
 * Fixed write/verify sequence, as recovered:
 *   0x7012 <- 0x000a, wait 0xa000
 *   0xfd00 <- 0x5252, delay 1 ms
 *   0x700f <- 0x5959, delay 1 ms
 *   0x7011 <- 0x0001, delay 40 ms
 *   wait 0xa001
 * On success run the global reset and return 0; any wait failure returns -1.
 * A failed write is reported with CAM_ERR and does not change the sequence.
 */

#include <linux/delay.h>

#include "cam_ois_dev.h"
#include "cam_sensor_io.h"
#include "cam_debug_util.h"
#include "mz_ois_kernel_control.h"
#include "mz_dw9784_wait_kernel.h"
#include "mz_dw9784_cal_store.h"

static void mz_dw9784_cal_write(struct cam_ois_ctrl_t *ctrl,
				u32 reg, u32 val)
{
	int rc;

	rc = mz_camera_i2c_write_bytes(ctrl,
				       CAMERA_SENSOR_I2C_TYPE_WORD,
				       CAMERA_SENSOR_I2C_TYPE_WORD,
				       reg, val, 1);
	if (rc < 0)
		CAM_ERR(CAM_OIS,
			"mz_dw9784_cal_store: write 0x%04x=0x%04x failed rc:%d",
			reg, val, rc);
}

int mz_dw9784_cal_store(struct cam_ois_ctrl_t *ctrl)
{
	struct camera_io_master *io = &ctrl->io_master_info;
	unsigned int i;

	mz_dw9784_cal_write(ctrl, 0x7012, 0x000a);
	if (mz_dw9784_wait_check_register(io, 0xa000))
		return -1;

	mz_dw9784_cal_write(ctrl, 0xfd00, 0x5252);
	udelay(1000);

	mz_dw9784_cal_write(ctrl, 0x700f, 0x5959);
	udelay(1000);

	mz_dw9784_cal_write(ctrl, 0x7011, 0x0001);
	for (i = 0; i < 40; i++)
		udelay(1000);

	if (mz_dw9784_wait_check_register(io, 0xa001))
		return -1;

	mz_ois_kernel_global_reset(ctrl);
	return 0;
}
