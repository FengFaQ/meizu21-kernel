// SPDX-License-Identifier: GPL-2.0-only
/*
 * I54-02 stock OIS calibration-status show body.
 *
 * Stock provenance (read-only camera.ko bf00cb6a..., 6,201,496 B):
 *   ois_cali_show @ .text+0x162144 (348 bytes)
 *   relocations:
 *     0x162158/0x162164  debug_mdl / debug_priority   (log gating only)
 *     0x162188           vzalloc
 *     0x16218c/0x1621b0  GLOBAL cali_exec_result (.data+0x7f518)
 *     0x1621a4           read_data_form_partition @0x18b040
 *     0x1621b4           vfree
 *     0x162218           .rodata.str1.1+0x1aa02 == "%d\n"
 *     0x162228           sprintf
 *
 * read_data_form_partition @0x18b040 computes slot = camera_index + 0xa
 * before sd_partition_rw(), so the OIS payload (camera 0) is data slot 10.
 * The reconstructed meizu_cam_partition_read(index, ...) takes that raw slot
 * number; calling it with 0 would read the camera metadata slot.  The read
 * therefore goes through the dedicated mz_ois_cali_slot_read() helper from
 * 05/src/cold07-cali-slot, which fixes the data slot.  Do not substitute the
 * generic partition helper here.
 *
 * This is the pure show body only.  It is NOT the I54-06 "cali_data"
 * self-store attribute (ois_cali_data_show/store) and does not touch it.
 * It is also not registered as a device_attribute here: this slice hands
 * over only a typed helper for a later bind/integration step.
 *
 * The shared result storage is the already-linked GLOBAL
 *
 *     int mz_ois_cali_exec_result;
 *
 * defined exactly once in 02/src/cold07-reset/mz_ois_reset_kernel.c (the
 * recovered stock .data+0x7f518).  This slice references that same object
 * through mz_ois_reset_kernel.h; it does not define a second copy.
 */

#include <linux/compiler.h>
#include <linux/err.h>
#include <linux/errno.h>
#include <linux/sysfs.h>
#include <linux/types.h>
#include <linux/vmalloc.h>

#include "mz_ois_cali_slot.h"
#include "mz_ois_cali_status_read.h"
#include "mz_ois_reset_kernel.h"

/*
 * ois_cali_show @0x162144: validate the bound controller, read one stock
 * calibration page, publish the byte at offset 0x2c, then emit the prior
 * (or freshly read) shared result.
 *
 * The stock body ignores read_data_form_partition()'s return value; that is
 * reproduced here.  A failed vzalloc() is non-fatal: the previous shared
 * result is kept and emitted.
 */
ssize_t mz_ois_cali_status_read(struct cam_ois_ctrl_t *o_ctrl, char *buf)
{
	void *buffer;
	u8 result;

	if (IS_ERR_OR_NULL(o_ctrl) || !buf)
		return -EINVAL;

	buffer = vzalloc(MZ_OIS_CALI_STATUS_ALLOC_SIZE);
	if (buffer) {
		/* Fixed read-only payload slot; rc intentionally not tested. */
		(void)mz_ois_cali_slot_read(buffer, MZ_OIS_CALI_DATA_SIZE);

		result = *((u8 *)buffer + MZ_OIS_CALI_STATUS_RESULT_OFFSET);
		WRITE_ONCE(mz_ois_cali_exec_result, result);
		vfree(buffer);
	}

	return sysfs_emit(buf, "%d\n", READ_ONCE(mz_ois_cali_exec_result));
}
