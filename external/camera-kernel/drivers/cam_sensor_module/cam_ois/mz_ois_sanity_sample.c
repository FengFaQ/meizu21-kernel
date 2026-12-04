/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * I54-06 kernel-side implementation of the stock fixed-sample read.
 *
 * Behaviour taken from the proven stock disassembly at
 * out/reworkCold07VerifyFourAndCaliState/objdump-operands.log
 * (sanity_show 0x162bbc..0x162c04):
 *   read 0x843f with WORD address and WORD data, is_probing = true;
 *   return the first negative result immediately;
 *   read 0x84bf the same way;
 *   return the second negative result immediately;
 *   otherwise publish (s16)low half of each u32 slot and return 0.
 *
 * Only these two fixed addresses exist in this TU.  There is no generic
 * register helper, no persistence, no write and no hardware action beyond
 * the two real camera_io_dev_read() calls the stock loop makes.
 *
 * The caller validates its arguments and holds ctrl->ois_mutex; this leaf
 * deliberately takes no lock and registers nothing.
 *
 * No EXPORT_SYMBOL; this symbol stays inside camera.ko.
 */
#include <linux/errno.h>
#include <linux/types.h>

#include "cam_ois_dev.h"
#include "cam_sensor_io.h"

#include "mz_ois_sanity_sample.h"

/* Stock fixed axis registers (0x162bc4 and 0x162be4). */
#define MZ_OIS_SANITY_REG_X	0x843fU
#define MZ_OIS_SANITY_REG_Y	0x84bfU

int mz_ois_sanity_read_sample(struct cam_ois_ctrl_t *ctrl, s16 *x, s16 *y)
{
	u32 sample_x = 0;
	u32 sample_y = 0;
	int rc;

	if (!ctrl || !x || !y)
		return -EINVAL;

	/* 0x162bbc: x axis first, u32 output, WORD/WORD, probing. */
	rc = camera_io_dev_read(&ctrl->io_master_info, MZ_OIS_SANITY_REG_X,
				&sample_x, CAMERA_SENSOR_I2C_TYPE_WORD,
				CAMERA_SENSOR_I2C_TYPE_WORD, true);
	if (rc < 0)
		return rc;

	/* 0x162be4: y axis only after the first read succeeded. */
	rc = camera_io_dev_read(&ctrl->io_master_info, MZ_OIS_SANITY_REG_Y,
				&sample_y, CAMERA_SENSOR_I2C_TYPE_WORD,
				CAMERA_SENSOR_I2C_TYPE_WORD, true);
	if (rc < 0)
		return rc;

	/* 0x162c00/0x162c04: sign-extended low half of each WORD slot. */
	*x = (s16)sample_x;
	*y = (s16)sample_y;

	return 0;
}
