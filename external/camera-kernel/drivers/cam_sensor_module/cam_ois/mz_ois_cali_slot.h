/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Meizu 21 (M2461) OIS calibration data slot boundary.
 *
 * The stock camera stack stores calibration in partition "camera" as
 * 0x6400-byte slots: metadata in slot <camera index>, payload in data slot
 * <camera index + 10>.  OIS is camera 0, so its payload is data slot 10.
 *
 * This header exposes only the payload read.  There is deliberately no
 * camera-index or slot argument: the slot is fixed in the implementation so
 * a caller cannot mistake it for meizu_cam_partition_read(camera_id, ...),
 * which takes a raw slot number.
 */

#ifndef _MZ_OIS_CALI_SLOT_H_
#define _MZ_OIS_CALI_SLOT_H_

#include <linux/types.h>

/* Exact payload length read by the stock OIS calibration caller. */
#define MZ_OIS_CALI_DATA_SIZE	0x200U

/*
 * mz_ois_cali_slot_read - read the OIS calibration payload.
 * @buf: destination buffer, must be non-NULL.
 * @len: must be exactly MZ_OIS_CALI_DATA_SIZE; any other length is rejected
 *       with -EINVAL before the partition is touched.
 *
 * The read is always from data slot 10 of the "camera" partition.  The call
 * may sleep and must not be made from atomic context.
 *
 * Return: 0 on success, negative errno on failure.
 */
int mz_ois_cali_slot_read(void *buf, size_t len);

#endif /* _MZ_OIS_CALI_SLOT_H_ */
