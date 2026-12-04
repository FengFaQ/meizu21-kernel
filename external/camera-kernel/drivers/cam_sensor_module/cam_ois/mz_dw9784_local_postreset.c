// SPDX-License-Identifier: GPL-2.0-only
/*
 * I54-07: kernel-side model of the stock camera.ko LOCAL DW9784 post-write
 * normal reset @ .text+0x163f18 (564 bytes).
 *
 * Facts fixed by the stock disassembly / offline delay accounting
 * (out/cold07-fw-lifecycle/coordinator-local-reset-delay-units.tsv):
 *   write 1 : 0xd002 = 1        WORD/WORD, size 1
 *   delay 1 : __const_udelay(0x01062560) == 4295 * 4000 == 4000 us
 *   write 2 : 0xd001 = 1        WORD/WORD, size 1
 *   settle  : 25 x __const_udelay(0x00418958) == 25 x 1000 us
 *   write 3 : 0xebf1 = 0x56fa   WORD/WORD, size 1
 *
 * The stock body does not branch around the remaining fixed steps when one
 * write fails; it finishes the sequence.  This file keeps that behaviour
 * and, unlike the GLOBAL reset helper, remembers the first negative write
 * result so a future upper layer can refuse a false success.  A positive
 * result from the write helper (which normally returns 0 or a negative
 * errno) is mapped to -EIO.
 *
 * Only this ordinary sensor reset is modelled: no firmware transfer, no
 * stock signature, no device tree and no device access.
 */

#include <linux/delay.h>
#include <linux/errno.h>
#include <linux/types.h>

#include "cam_ois_dev.h"
#include "mz_ois_kernel_control.h"

#include "mz_dw9784_local_postreset.h"

/* Fixed stock LOCAL register/value pairs. */
#define MZ_DW9784_LOCAL_REG_D002	0xd002U
#define MZ_DW9784_LOCAL_REG_D001	0xd001U
#define MZ_DW9784_LOCAL_REG_EBF1	0xebf1U
#define MZ_DW9784_LOCAL_ENABLE_VALUE	1U
#define MZ_DW9784_LOCAL_EBF1_VALUE	0x56faU

/* Real microseconds; stock encodes them as 4000*4295 and 1000*4295. */
#define MZ_DW9784_LOCAL_FIRST_DELAY_US	4000U
#define MZ_DW9784_LOCAL_SETTLE_DELAY_US	1000U
#define MZ_DW9784_LOCAL_SETTLE_STEPS	25U

/* One fixed WORD/WORD, size-1 write through the verified helper. */
static int mz_dw9784_local_write(struct cam_ois_ctrl_t *ctrl,
				 u32 reg, u32 value)
{
	return mz_camera_i2c_write_bytes(ctrl,
					 CAMERA_SENSOR_I2C_TYPE_WORD,
					 CAMERA_SENSOR_I2C_TYPE_WORD,
					 reg, value, 1U);
}

/* Keep the first negative error; note any anomalous positive result. */
static void mz_dw9784_local_note(int rc, int *first_error, bool *saw_positive)
{
	if (rc < 0) {
		if (!*first_error)
			*first_error = rc;
	} else if (rc > 0) {
		*saw_positive = true;
	}
}

int mz_dw9784_local_postreset(struct cam_ois_ctrl_t *ctrl)
{
	int first_error = 0;
	bool saw_positive = false;
	unsigned int i;
	int rc;

	if (!ctrl)
		return -EINVAL;

	/* 0xd002 = 1, then the one 4000 us settle. */
	rc = mz_dw9784_local_write(ctrl, MZ_DW9784_LOCAL_REG_D002,
				   MZ_DW9784_LOCAL_ENABLE_VALUE);
	mz_dw9784_local_note(rc, &first_error, &saw_positive);
	udelay(MZ_DW9784_LOCAL_FIRST_DELAY_US);

	/* 0xd001 = 1, then the 25 x 1000 us settle. */
	rc = mz_dw9784_local_write(ctrl, MZ_DW9784_LOCAL_REG_D001,
				   MZ_DW9784_LOCAL_ENABLE_VALUE);
	mz_dw9784_local_note(rc, &first_error, &saw_positive);
	for (i = 0; i < MZ_DW9784_LOCAL_SETTLE_STEPS; i++)
		udelay(MZ_DW9784_LOCAL_SETTLE_DELAY_US);

	/* 0xebf1 = 0x56fa. */
	rc = mz_dw9784_local_write(ctrl, MZ_DW9784_LOCAL_REG_EBF1,
				   MZ_DW9784_LOCAL_EBF1_VALUE);
	mz_dw9784_local_note(rc, &first_error, &saw_positive);

	if (first_error)
		return first_error;
	if (saw_positive)
		return -EIO;
	return 0;
}
