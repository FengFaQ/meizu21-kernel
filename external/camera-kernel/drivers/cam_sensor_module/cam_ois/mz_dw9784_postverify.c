// SPDX-License-Identifier: GPL-2.0-only
#include <linux/errno.h>

#include "mz_dw9784_checksum_probe.h"
#include "mz_dw9784_postverify.h"

int mz_dw9784_verify_programmed(void *context)
{
	struct mz_dw9784_checksum_sample sample;
	int ret;

	if (!context)
		return -EINVAL;

	ret = mz_dw9784_read_checksum_status(context, &sample);
	if (ret)
		return ret < 0 ? ret : -EIO;

	return (sample.status & 1u) ? -EBADMSG : 0;
}
