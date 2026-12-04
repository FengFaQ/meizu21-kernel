// SPDX-License-Identifier: GPL-2.0-only
/*
 * I54-07: the stock OIS "sanity" write-back command.
 *
 * The two fixed stock transactions are the only device action here:
 *   success -> WORD addr 0x0000, BYTE value 1, size 1
 *   failure -> WORD addr 0x847f, BYTE value 0, size 1
 *
 * No controller struct layout, allocation or I2C plumbing is reproduced in
 * this file.  Both cases go through the verified helper
 * mz_camera_i2c_write_bytes() declared in mz_ois_kernel_control.h (real
 * declaration: ../../02/src/cold07-reset/mz_ois_kernel_control.h), which
 * owns the register array, the camera_io_dev_write() call and its logging.
 *
 * The caller validates ctrl and holds ctrl->ois_mutex; this leaf takes no
 * lock and returns the helper's result unchanged.
 */
#include <linux/types.h>

#include "cam_sensor_io.h"
#include "mz_ois_kernel_control.h"

#include "mz_ois_sanity_command.h"

/* Stock fixed registers for the two outcomes. */
#define MZ_OIS_SANITY_REG_PASS	0x0000U
#define MZ_OIS_SANITY_REG_FAIL	0x847fU

int mz_ois_sanity_command(struct cam_ois_ctrl_t *ctrl, bool failed)
{
	/*
	 * One WORD-address/BYTE-data write of size 1.  The address and value
	 * are the two proven stock constants; nothing else is selected here.
	 */
	return mz_camera_i2c_write_bytes(ctrl,
					 CAMERA_SENSOR_I2C_TYPE_WORD,
					 CAMERA_SENSOR_I2C_TYPE_BYTE,
					 failed ? MZ_OIS_SANITY_REG_FAIL
						: MZ_OIS_SANITY_REG_PASS,
					 failed ? 0U : 1U,
					 1U);
}
