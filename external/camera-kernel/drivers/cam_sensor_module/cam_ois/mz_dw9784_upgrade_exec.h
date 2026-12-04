/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef MZ_DW9784_UPGRADE_EXEC_H
#define MZ_DW9784_UPGRADE_EXEC_H

#include <linux/types.h>

#include "mz_dw9784_upgrade_plan.h"

/*
 * Caller serializes operations in a sleepable device context. A failed
 * prepare must leave device state unchanged. After a successful prepare,
 * restore is called exactly once, including program or verification failure.
 * Callbacks return zero on success or negative errno.
 *
 * recover_failed_attempt is optional (may be NULL) and is independent of the
 * generic restore software cleanup: it runs once, only after a nonzero
 * program/verify result and before restore, receiving that error (a positive
 * result maps to -EIO).  No device action implements this slot yet.
 */
struct mz_dw9784_upgrade_ops {
	int (*prepare)(void *context);
	int (*program)(void *context, const u8 *image, size_t length);
	int (*verify)(void *context);
	int (*restore)(void *context);
	void (*recover_failed_attempt)(void *context, int status);
};

int mz_dw9784_execute_normal_upgrade(enum mz_dw9784_upgrade_action action,
				    const struct mz_dw9784_upgrade_ops *ops,
				    void *context);

#endif
