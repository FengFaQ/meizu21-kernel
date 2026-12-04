// SPDX-License-Identifier: GPL-2.0-only
/*
 * Pure in-memory visitor over the stock DW9784 normal payload.
 *
 * See mz_dw9784_payload_visit.h for the full contract.  This translation unit
 * only walks a caller-owned read-only image and forwards each decoded word to
 * a callback.  All word geometry (byte offset and secondary selector) comes
 * from mz_dw9784_normal_payload_offset(), so no address, register, command, or
 * device state is represented here.
 */

#include <linux/errno.h>

#include "mz_dw9784_normal_payload.h"
#include "mz_dw9784_payload_visit.h"

int mz_dw9784_payload_visit(const u8 *image, size_t length,
			    mz_dw9784_payload_visit_fn callback,
			    void *context)
{
	size_t words;
	size_t i;

	/*
	 * Validate the whole call before touching the image.  NULL image or
	 * callback and every non-stock length are rejected as -EINVAL, and no
	 * callback runs for a rejected call.
	 */
	if (!image || !callback)
		return -EINVAL;
	if (length != MZ_DW9784_PAYLOAD_VISIT_BYTES)
		return -EINVAL;

	words = length / 2;

	for (i = 0; i < words; i++) {
		size_t offset;
		bool secondary;
		u16 value;
		int ret;

		/*
		 * The verified helper owns the offset math and the segment
		 * selector.  With the length already pinned to 20992 and
		 * i < 10496 it cannot fail, but any error is still propagated
		 * unchanged rather than masked.
		 */
		ret = mz_dw9784_normal_payload_offset(length, i, &offset,
						      &secondary);
		if (ret)
			return ret;

		/* Little-endian decode through the read-only image pointer. */
		value = (u16)(image[offset] | ((u16)image[offset + 1] << 8));

		ret = callback(context, i, value, secondary);
		if (ret < 0)
			return ret;
		if (ret > 0)
			return -EIO;
	}

	return 0;
}
