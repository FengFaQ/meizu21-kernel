// SPDX-License-Identifier: GPL-2.0-only
/*
 * I54-07: real kernel-side model of stock camera.ko
 *   dw9784_wait_check_register @ .text+0x15f498.
 *
 * Constants and branch order come from the recovered host model
 *   src/dw9784-wait-check-register/dw9784_wait_check_register.c
 * (sha256 b86e5ab7f144d0eb21024726601482f338bbae922cd850520ada1337897a2680)
 * and its header.  This file is the in-kernel adaptation: the dependency
 * surface is reduced to the vendor primitive that the stock leaf itself
 * calls, camera_io_dev_read() from cam_sensor_io.h, plus udelay().
 *
 * The stock leaf neither writes the bus nor allocates anything.  The
 * original executes kfree(NULL) at 0x15f574 (mov x0, xzr; bl kfree), a
 * no-op that is not reproduced.
 */

#include <linux/delay.h>
#include <linux/types.h>

#include "cam_debug_util.h"
#include "cam_sensor_io.h"
#include "mz_dw9784_wait_kernel.h"

int mz_dw9784_wait_check_register(struct camera_io_master *io, u32 expected)
{
	u32 value = 0;
	unsigned int retry = 0;
	unsigned int i;
	int rc;

	/*
	 * 0x15f4b8..0x15f4e4: w19 = 0x7010, local u32 zeroed, then
	 * camera_io_dev_read(ctx+0xcb8, 0x7010, &value, 2, 2, 1).
	 * The bus transfer width is WORD (2 bytes); the carrier the real
	 * API fills is a u32 (&value).
	 */
	rc = camera_io_dev_read(io, MZ_DW9784_WAIT_STATUS_REG, &value,
				CAMERA_SENSOR_I2C_TYPE_WORD,
				CAMERA_SENSOR_I2C_TYPE_WORD, true);
	if (rc < 0) {
		/*
		 * 0x15f4e8 tbnz w0,#31 -> 0x15f540 read-error log, which then
		 * falls through to 0x15f574 `mov w0, wzr`.
		 */
		CAM_ERR(CAM_OIS, "%s: read reg:0x%x fail. return:%d.",
			"dw9784_wait_check_register",
			MZ_DW9784_WAIT_STATUS_REG, rc);
		return 0;
	}

	for (;;) {
		/*
		 * 0x15f4f0 ldur w6,[x29,#-0xc]; 0x15f4f4 cmp w6,w20;
		 * 0x15f4f8 b.eq -> success.  Full 32-bit word compare,
		 * no mask.
		 */
		if (value == expected)
			return 0;

		/* 0x15f4fc cmp w22,#0xc7; 0x15f500 b.eq -> timeout. */
		if (retry == MZ_DW9784_WAIT_RETRY_LIMIT) {
			/* 0x15f584 log, then 0x15f5a8 mov w0,#-0x1. */
			CAM_ERR(CAM_OIS,
				"[dw9784_wait_check_register]fail: 0x%04X",
				value);
			return -1;
		}

		/*
		 * 0x15f504 mov x23,#-0x64; 0x15f508..0x15f510 load
		 * 0x00418958 and call __const_udelay; 0x15f514 adds;
		 * 0x15f518 b.lo -> 100 iterations.  On arm64 the constant
		 * form of udelay(1000) is __const_udelay(1000 * 0x10c7),
		 * i.e. exactly 0x00418958.
		 */
		for (i = 0; i < MZ_DW9784_WAIT_DELAY_ITERS; i++)
			udelay(MZ_DW9784_WAIT_DELAY_US);

		/*
		 * 0x15f534 add w22,w22,#1; 0x15f538 bl camera_io_dev_read;
		 * 0x15f53c tbz w0,#31 -> back to the compare, else read
		 * error.  The re-read reuses the same zero-based u32 slot.
		 */
		retry++;
		rc = camera_io_dev_read(io, MZ_DW9784_WAIT_STATUS_REG,
					&value,
					CAMERA_SENSOR_I2C_TYPE_WORD,
					CAMERA_SENSOR_I2C_TYPE_WORD, true);
		if (rc < 0) {
			CAM_ERR(CAM_OIS,
				"%s: read reg:0x%x fail. return:%d.",
				"dw9784_wait_check_register",
				MZ_DW9784_WAIT_STATUS_REG, rc);
			return 0;
		}
	}
}
