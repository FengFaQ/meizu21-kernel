// SPDX-License-Identifier: GPL-2.0-only
/*
 * I54-07: kernel-side model of the first half of the stock DW9784 gyro
 * sequence.
 *
 * This slice owns only the register/timing part:
 *   1. read 0x71e5 (WORD/WORD, probing) into a zeroed u32;
 *   2. if it is zero, write 0x1e back to 0x71e5;
 *   3. write 0x7012 = 6, then wait 1 ms;
 *   4. wait for 0x6000;
 *   5. write 0x7011 = 1, then wait 100 x 1 ms;
 *   6. wait for 0x6001.
 *
 * It does not arm a sensor, read the measurement, register a sysfs
 * attribute or touch any other hardware.  Returning 0 only means the
 * sequence timing finished; the caller reads the result separately.
 *
 * Non-fatal I2C write failures are recorded in the module-level
 * mz_ois_cali_exec_result (the existing signed status shared with the
 * ois_reset slice) and execution continues to preserve the stock timing.
 * The initial read error and the two position-wait failures are returned
 * directly.
 *
 * The write primitive is the already linkable module-internal
 * mz_camera_i2c_write_bytes(); the wait leaf is the recovered
 * mz_dw9784_wait_check_register(), whose fixed register is 0x7010 and
 * whose second argument is the expected value.
 */

#include <linux/compiler.h>
#include <linux/delay.h>
#include <linux/types.h>

#include "cam_ois_dev.h"
#include "cam_sensor_io.h"
#include "mz_dw9784_gyro_stage.h"
#include "mz_dw9784_wait_kernel.h"
#include "mz_ois_kernel_control.h"
#include "mz_ois_reset_kernel.h"

/* First read/id register and its "enable" payload. */
#define MZ_DW9784_GYRO_REG_ID		0x71e5U
#define MZ_DW9784_GYRO_ID_ENABLE	0x1eU

/* Sequence control register: 6 starts the timing run. */
#define MZ_DW9784_GYRO_REG_CTRL		0x7012U
#define MZ_DW9784_GYRO_CTRL_START	6U

/* Go register and the 100 ms settle after it. */
#define MZ_DW9784_GYRO_REG_GO		0x7011U
#define MZ_DW9784_GYRO_GO_VALUE		1U
#define MZ_DW9784_GYRO_GO_DELAY_ITERS	100U

/* Expected values fed to the recovered wait leaf. */
#define MZ_DW9784_GYRO_WAIT_FIRST	0x6000U
#define MZ_DW9784_GYRO_WAIT_SECOND	0x6001U

/* One stock step delay: udelay(1000). */
#define MZ_DW9784_GYRO_STEP_DELAY_US	1000U

/* Non-fatal write failure codes kept in mz_ois_cali_exec_result. */
#define MZ_DW9784_GYRO_STATUS_READ	(-1)
#define MZ_DW9784_GYRO_STATUS_ID	(-2)
#define MZ_DW9784_GYRO_STATUS_CTRL	(-3)
#define MZ_DW9784_GYRO_STATUS_GO	(-4)

int mz_dw9784_gyro_prepare(struct cam_ois_ctrl_t *ctrl)
{
	u32 value = 0;
	unsigned int i;
	int rc;

	/*
	 * Step 1: probe 0x71e5.  A failed read is the only error that
	 * aborts before any timing step.
	 */
	rc = camera_io_dev_read(&ctrl->io_master_info,
				MZ_DW9784_GYRO_REG_ID, &value,
				CAMERA_SENSOR_I2C_TYPE_WORD,
				CAMERA_SENSOR_I2C_TYPE_WORD, true);
	if (rc < 0) {
		WRITE_ONCE(mz_ois_cali_exec_result,
			   MZ_DW9784_GYRO_STATUS_READ);
		return rc;
	}

	/* Step 2: only a zero id needs the 0x1e enable write. */
	if (value == 0) {
		rc = mz_camera_i2c_write_bytes(ctrl,
					       CAMERA_SENSOR_I2C_TYPE_WORD,
					       CAMERA_SENSOR_I2C_TYPE_WORD,
					       MZ_DW9784_GYRO_REG_ID,
					       MZ_DW9784_GYRO_ID_ENABLE, 1);
		if (rc < 0)
			WRITE_ONCE(mz_ois_cali_exec_result,
				   MZ_DW9784_GYRO_STATUS_ID);
	}

	/*
	 * Step 3: start the controller and always spend the 1 ms, even
	 * when the write failed.
	 */
	rc = mz_camera_i2c_write_bytes(ctrl,
				       CAMERA_SENSOR_I2C_TYPE_WORD,
				       CAMERA_SENSOR_I2C_TYPE_WORD,
				       MZ_DW9784_GYRO_REG_CTRL,
				       MZ_DW9784_GYRO_CTRL_START, 1);
	udelay(MZ_DW9784_GYRO_STEP_DELAY_US);
	if (rc < 0)
		WRITE_ONCE(mz_ois_cali_exec_result,
			   MZ_DW9784_GYRO_STATUS_CTRL);

	/* Step 4: wait for the first position word. */
	if (mz_dw9784_wait_check_register(&ctrl->io_master_info,
					  MZ_DW9784_GYRO_WAIT_FIRST))
		return -1;

	/*
	 * Step 5: go, then always spend the full 100 x 1 ms settle even
	 * when the write failed.
	 */
	rc = mz_camera_i2c_write_bytes(ctrl,
				       CAMERA_SENSOR_I2C_TYPE_WORD,
				       CAMERA_SENSOR_I2C_TYPE_WORD,
				       MZ_DW9784_GYRO_REG_GO,
				       MZ_DW9784_GYRO_GO_VALUE, 1);
	for (i = 0; i < MZ_DW9784_GYRO_GO_DELAY_ITERS; i++)
		udelay(MZ_DW9784_GYRO_STEP_DELAY_US);
	if (rc < 0)
		WRITE_ONCE(mz_ois_cali_exec_result,
			   MZ_DW9784_GYRO_STATUS_GO);

	/* Step 6: wait for the second position word. */
	if (mz_dw9784_wait_check_register(&ctrl->io_master_info,
					  MZ_DW9784_GYRO_WAIT_SECOND))
		return -1;

	return 0;
}
