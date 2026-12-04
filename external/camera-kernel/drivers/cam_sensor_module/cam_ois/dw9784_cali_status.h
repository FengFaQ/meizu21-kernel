/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * DW9784 OIS calibration status word in the camera data record.
 *
 * The vendor store path obtains the calibration result, reduces it to one
 * byte and writes that byte at offset 0x2c of the record it already read.
 * This header exposes only that in-memory record update, not the store path.
 */

#ifndef __DW9784_CALI_STATUS_H
#define __DW9784_CALI_STATUS_H

#include <linux/types.h>

/* Status byte within a camera data record. */
#define DW9784_CALI_STATUS_OFFSET		0x2c

/*
 * A record must contain the status byte.  The upper bound is the size of one
 * camera partition metadata slot (0x6400), which is also the largest record
 * length the partition helper can read or write.
 */
#define DW9784_CALI_STATUS_RECORD_MIN_LEN	(DW9784_CALI_STATUS_OFFSET + 1)
#define DW9784_CALI_STATUS_RECORD_MAX_LEN	0x6400

/**
 * dw9784_cali_status_record_update - store calibration status in a record
 * @record: in-memory camera data record, already read by the caller
 * @len: length of @record in bytes
 * @result: result of the DW9784 gyro offset calibration
 *
 * The result is reduced to its low byte, matching the vendor store path.
 * A zero low byte is recorded as 1 so that a successful status is never
 * indistinguishable from an absent one; every other byte of @record is left
 * unchanged.
 *
 * Context: any.  This function performs no I/O and does not sleep.
 * Return: 0 on success, -EINVAL if @record is NULL or @len is outside
 *         [DW9784_CALI_STATUS_RECORD_MIN_LEN, DW9784_CALI_STATUS_RECORD_MAX_LEN].
 */
int dw9784_cali_status_record_update(u8 *record, size_t len, s32 result);

#endif /* __DW9784_CALI_STATUS_H */
