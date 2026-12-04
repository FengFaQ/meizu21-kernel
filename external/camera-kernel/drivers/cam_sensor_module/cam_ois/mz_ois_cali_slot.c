// SPDX-License-Identifier: GPL-2.0-only
/*
 * Meizu 21 (M2461) OIS calibration data slot boundary.
 *
 * ROM camera.ko read_data_form_partition() 0x18b040 maps a camera index to a
 * partition slot before calling sd_partition_rw():
 *
 *     w8 = camera_index + 0xa
 *     if (w8 >= 0x41)
 *             return -EINVAL;
 *     sd_partition_rw("camera", 0, w8 * 0x6400, buf, len);
 *
 * The reconstructed meizu_cam_partition_read(index, buf, len) takes that raw
 * slot number, not a camera index.  For OIS (camera 0) the payload lives in
 * data slot 10, so calling meizu_cam_partition_read(0, ...) would read the
 * camera metadata slot instead.  This file names the slot once and always
 * passes the data slot down.
 */

#include <linux/errno.h>
#include <linux/types.h>

#include "mz_ois_cali_slot.h"

/* OIS is camera 0: data slot = camera index + MEIZU_CAM_DATA_SLOT_BASE(10). */
#define MZ_OIS_CALI_DATA_SLOT	10U

/* Implemented by the reconstructed Meizu camera extension (meizu_cam.c). */
int meizu_cam_partition_read(u32 index, void *buf, size_t len);

int mz_ois_cali_slot_read(void *buf, size_t len)
{
	if (!buf || len != MZ_OIS_CALI_DATA_SIZE)
		return -EINVAL;

	return meizu_cam_partition_read(MZ_OIS_CALI_DATA_SLOT, buf, len);
}
