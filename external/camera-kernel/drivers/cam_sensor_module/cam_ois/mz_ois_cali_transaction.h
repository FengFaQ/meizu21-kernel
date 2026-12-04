/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Meizu 21 (M2461) DW9784 OIS calibration and sanity status write-back
 * transactions.
 *
 * Public entry points only: slot numbers, record lengths and buffers stay
 * private to mz_ois_cali_transaction.c.  A caller supplies the calibration
 * result or the sanity outcome and nothing else.
 */

#ifndef __MZ_OIS_CALI_SANITY_TRANSACTION_H
#define __MZ_OIS_CALI_SANITY_TRANSACTION_H

#include <linux/types.h>

/**
 * mz_ois_cali_status_write - write the DW9784 calibration status back
 * @result: result of the DW9784 gyro offset calibration
 *
 * Reads the camera-0 metadata slot, takes the record length from it, updates
 * the DW9784 status byte in the camera-0 data record and writes that record
 * back.  The transaction is serialised; this function performs no device
 * probing of its own.
 *
 * Return: 0 on success, -EINVAL for a rejected record length, -ENOMEM if the
 *         record buffer cannot be allocated, otherwise the first negative
 *         errno from the partition helpers.
 */
int mz_ois_cali_status_write(s32 result);

/**
 * mz_ois_sanity_status_write - write the OIS sanity outcome back
 * @failed: true to record a failed sanity check, false to record a pass
 *
 * Reads the camera-0 metadata slot, takes the record length from it, stores
 * the fixed flag value 1 (@failed true) or 0 (@failed false) in the sanity
 * byte at record offset 0x1c61 and writes that record back.  The transaction
 * shares the calibration status lock, so the two actions cannot lose each
 * other's read-modify-write update.
 *
 * Return: 0 on success, -EINVAL for a rejected record length, -ENOMEM if the
 *         record buffer cannot be allocated, otherwise the first negative
 *         errno from the partition helpers.
 */
int mz_ois_sanity_status_write(bool failed);

#endif /* __MZ_OIS_CALI_SANITY_TRANSACTION_H */
