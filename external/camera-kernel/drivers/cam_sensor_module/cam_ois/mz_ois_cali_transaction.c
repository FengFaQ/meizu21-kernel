// SPDX-License-Identifier: GPL-2.0-only
/*
 * Meizu 21 (M2461) DW9784 OIS calibration and sanity status write-back
 * transactions.
 *
 * The stock store path reads the camera-0 metadata slot (slot 0, 0x83 bytes),
 * takes the record length from the little-endian halfword at meta + 0x81,
 * reads that many bytes from the camera-0 data slot (slot 10), patches the
 * status byte in the record and writes the same length back.  The calibration
 * status byte is at record offset 0x2c; the sanity flag is the one-byte value
 * at record offset 0x1c61.
 *
 * Both transactions run through the same private read-modify-write helper and
 * therefore hold the same mutex: a stale read of one action can never be
 * written back over the other action's update.  Only the calibration result
 * or the sanity outcome is accepted; slot numbers, lengths and buffers are
 * fixed here and are never taken from callers.  This file performs no device
 * probing and no writes at rest: the helpers it calls own the actual
 * partition I/O.
 */

#include <asm/unaligned.h>
#include <linux/mutex.h>
#include <linux/vmalloc.h>
#include <linux/errno.h>

#include "mz_ois_cali_transaction.h"
#include "meizu_cam.h"
#include "dw9784_cali_status.h"

/* Camera 0: metadata in slot 0, record payload in data slot 0 + 10. */
#define MZ_OIS_CALI_META_SLOT		0U
#define MZ_OIS_CALI_META_SIZE		0x83U
#define MZ_OIS_CALI_META_LEN_OFFSET	0x81U
#define MZ_OIS_CALI_DATA_SLOT		10U

/* Record length bounds: wide enough for the status byte, no larger than a
 * full camera partition slot.
 */
#define MZ_OIS_CALI_RECORD_MIN_LEN	0x2dU
#define MZ_OIS_CALI_RECORD_MAX_LEN	0x6400U

/* Sanity flag byte in the same camera-0 data record. */
#define MZ_OIS_SANITY_FLAG_OFFSET	0x1c61U
#define MZ_OIS_SANITY_RECORD_MIN_LEN	(MZ_OIS_SANITY_FLAG_OFFSET + 1U)

/*
 * Shared by every camera-0 OIS record read-modify-write.  Hoisted out of
 * mz_ois_cali_status_write() so the sanity transaction uses the exact same
 * lock as the calibration transaction.
 */
static DEFINE_MUTEX(mz_ois_cali_status_lock);

typedef int (*mz_ois_record_update_fn)(u8 *record, size_t len, s32 value);

static int mz_ois_status_rmw(u16 min_len, mz_ois_record_update_fn update,
			     s32 value)
{
	u8 meta[MZ_OIS_CALI_META_SIZE];
	u8 *record = NULL;
	u16 len;
	int rc;

	mutex_lock(&mz_ois_cali_status_lock);

	rc = meizu_cam_partition_read(MZ_OIS_CALI_META_SLOT, meta,
				      sizeof(meta));
	if (rc)
		goto out_unlock;

	len = get_unaligned_le16(meta + MZ_OIS_CALI_META_LEN_OFFSET);
	if (len < min_len || len > MZ_OIS_CALI_RECORD_MAX_LEN) {
		rc = -EINVAL;
		goto out_unlock;
	}

	record = vzalloc(len);
	if (!record) {
		rc = -ENOMEM;
		goto out_unlock;
	}

	rc = meizu_cam_partition_read(MZ_OIS_CALI_DATA_SLOT, record, len);
	if (rc)
		goto out_free;

	rc = update(record, len, value);
	if (rc)
		goto out_free;

	rc = meizu_cam_partition_write(MZ_OIS_CALI_DATA_SLOT, record, len);

out_free:
	vfree(record);
out_unlock:
	mutex_unlock(&mz_ois_cali_status_lock);

	return rc;
}

static int mz_ois_sanity_record_update(u8 *record, size_t len, s32 failed)
{
	if (len < MZ_OIS_SANITY_RECORD_MIN_LEN)
		return -EINVAL;

	/* One-byte flag: fixed 1 for a failed check, fixed 0 for a pass. */
	record[MZ_OIS_SANITY_FLAG_OFFSET] = failed ? 1U : 0U;

	return 0;
}

int mz_ois_cali_status_write(s32 result)
{
	return mz_ois_status_rmw(MZ_OIS_CALI_RECORD_MIN_LEN,
				 dw9784_cali_status_record_update, result);
}

int mz_ois_sanity_status_write(bool failed)
{
	return mz_ois_status_rmw(MZ_OIS_SANITY_RECORD_MIN_LEN,
				 mz_ois_sanity_record_update, failed ? 1 : 0);
}
