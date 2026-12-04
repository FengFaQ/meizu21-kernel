/* SPDX-License-Identifier: GPL-2.0 */
#ifndef MZ_DW9784_GYRO_RESULT_H
#define MZ_DW9784_GYRO_RESULT_H

#include <linux/types.h>

struct mz_dw9784_gyro_result {
	int rc;
	bool update_state;
	int state;
	bool store_required;
};

struct mz_dw9784_gyro_result mz_dw9784_gyro_classify(u32 status);

#endif /* MZ_DW9784_GYRO_RESULT_H */
