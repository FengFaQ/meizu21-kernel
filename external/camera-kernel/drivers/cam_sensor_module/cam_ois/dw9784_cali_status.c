// SPDX-License-Identifier: GPL-2.0-only
/*
 * DW9784 OIS calibration status word in the camera data record.
 *
 * Pure in-memory record update.  The caller owns reading the record and its
 * length; this translation unit only replaces the status byte.
 */

#include <linux/errno.h>

#include "dw9784_cali_status.h"

static u8 dw9784_cali_status_byte(s32 result)
{
	u8 status = (u8)result;

	return status ? status : 1;
}

int dw9784_cali_status_record_update(u8 *record, size_t len, s32 result)
{
	if (!record)
		return -EINVAL;

	if (len < DW9784_CALI_STATUS_RECORD_MIN_LEN ||
	    len > DW9784_CALI_STATUS_RECORD_MAX_LEN)
		return -EINVAL;

	record[DW9784_CALI_STATUS_OFFSET] = dw9784_cali_status_byte(result);

	return 0;
}
