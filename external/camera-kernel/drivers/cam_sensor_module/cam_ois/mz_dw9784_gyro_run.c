/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * I54-02: DW9784 gyro readback stage.
 *
 * Completes the stock gyro sequence after the 07 prepare half: read the
 * fixed measurement words 0x7180/0x7181/0x7195 (WORD address, WORD data,
 * probing), classify the last word with the 10 result helper, publish the
 * classified state, and hand persistence to the 06 store half when asked.
 *
 * A failed read records -5/-6/-7 (in read order) in the existing shared
 * mz_ois_cali_exec_result and returns the raw error unchanged.
 */

#include <linux/types.h>
#include <linux/compiler.h>

#include "cam_ois_dev.h"
#include "cam_sensor_io.h"
#include "cam_debug_util.h"
#include "mz_ois_reset_kernel.h"
#include "mz_dw9784_gyro_run.h"
#include "mz_dw9784_gyro_stage.h"
#include "mz_dw9784_gyro_result.h"
#include "mz_dw9784_cal_store.h"

int mz_dw9784_gyro_run(struct cam_ois_ctrl_t *ctrl)
{
	struct camera_io_master *io;
	struct mz_dw9784_gyro_result result;
	u32 first = 0;
	u32 second = 0;
	u32 last = 0;
	int rc;

	rc = mz_dw9784_gyro_prepare(ctrl);
	if (rc != 0)
		return rc;

	io = &ctrl->io_master_info;

	rc = camera_io_dev_read(io, 0x7180, &first,
				CAMERA_SENSOR_I2C_TYPE_WORD,
				CAMERA_SENSOR_I2C_TYPE_WORD, true);
	if (rc < 0) {
		WRITE_ONCE(mz_ois_cali_exec_result, -5);
		return rc;
	}
	CAM_ERR(CAM_OIS, "[dw9784_gyro_ofs_calibration]x gyro offset: 0x%04X(%d)",
		first, (s16)first);

	rc = camera_io_dev_read(io, 0x7181, &second,
				CAMERA_SENSOR_I2C_TYPE_WORD,
				CAMERA_SENSOR_I2C_TYPE_WORD, true);
	if (rc < 0) {
		WRITE_ONCE(mz_ois_cali_exec_result, -6);
		return rc;
	}
	CAM_ERR(CAM_OIS, "[dw9784_gyro_ofs_calibration]y gyro offset: 0x%04X(%d)",
		second, (s16)second);

	rc = camera_io_dev_read(io, 0x7195, &last,
				CAMERA_SENSOR_I2C_TYPE_WORD,
				CAMERA_SENSOR_I2C_TYPE_WORD, true);
	if (rc < 0) {
		WRITE_ONCE(mz_ois_cali_exec_result, -7);
		return rc;
	}
	CAM_ERR(CAM_OIS, "[dw9784_gyro_ofs_calibration]gyro_status: 0x%04X",
		last);

	result = mz_dw9784_gyro_classify(last);

	if (result.update_state)
		WRITE_ONCE(mz_ois_cali_exec_result, result.state);

	if (result.store_required) {
		rc = mz_dw9784_cal_store(ctrl);
		WRITE_ONCE(mz_ois_cali_exec_result, 0);
		return rc;
	}

	return result.rc;
}
