// SPDX-License-Identifier: GPL-2.0-only
/*
 * Pure formatter for the stock `reg_data` sysfs show output.
 *
 * See mz_ois_reg_data_format.h for the stock provenance and contract.
 * This translation unit is hardware-free: it only formats values that the
 * caller already observed.  It does not read or write a register, does not
 * derive register addresses, and is not wired into any attribute.
 */
#include "mz_ois_reg_data_format.h"

#include <linux/errno.h>
#include <linux/kernel.h>

int mz_ois_reg_data_format_line(char *buf, size_t capacity,
				unsigned int label, int read_result,
				unsigned int value, unsigned int second_value)
{
	int len;

	if (!buf)
		return -EINVAL;

	if (read_result < 0) {
		/* Stock show +0x1b4. */
		len = snprintf(buf, capacity, "read fail. reg_addr:0x%x.\n",
			       label);
	} else {
		/* Stock show +0xe4. */
		len = snprintf(buf, capacity,
			       "read success. reg_addr:0x%x, data:0x%x, 0x%x \n",
			       label, value, second_value);
	}

	if (len < 0)
		return -EINVAL;

	/*
	 * snprintf() returns the length the full line would need, so
	 * len >= capacity means the line (including its trailing NUL) did
	 * not fit.  capacity == 0 is covered by the same comparison.
	 */
	if ((size_t)len >= capacity)
		return -ENOSPC;

	return len;
}

int mz_ois_reg_data_format_report(char *buf, size_t capacity,
				  const struct mz_ois_reg_data_observation *samples,
				  size_t count)
{
	size_t used = 0;
	size_t i;
	int len;

	if (!buf || !samples)
		return -EINVAL;

	if (count != 4)
		return -EINVAL;

	for (i = 0; i < count; i++) {
		len = mz_ois_reg_data_format_line(buf + used, capacity - used,
						  samples[i].label,
						  samples[i].read_result,
						  samples[i].value,
						  samples[i].second_value);
		if (len < 0)
			return len;

		used += (size_t)len;
	}

	return (int)used;
}
