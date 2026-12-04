// SPDX-License-Identifier: GPL-2.0
#include <linux/bits.h>

#include "mz_dw9784_gyro_result.h"

struct mz_dw9784_gyro_result mz_dw9784_gyro_classify(u32 status)
{
	struct mz_dw9784_gyro_result result = { 0 };

	if (!(status & BIT(15))) {
		result.rc = 0xff;
		return result;
	}

	if (!(status & BIT(0))) {
		result.rc += 1;
		result.state = -8;
		result.update_state = true;
	}

	if (status & BIT(4)) {
		result.rc |= 0x10;
		result.state = -9;
		result.update_state = true;
	}

	if (!(status & BIT(1))) {
		result.rc += 2;
		result.state = -10;
		result.update_state = true;
	}

	if (status & BIT(5)) {
		result.rc |= 0x20;
		result.state = -11;
		result.update_state = true;
	}

	if (status & BIT(11))
		result.rc |= 0x800;

	result.store_required = (result.rc == 0);

	return result;
}
