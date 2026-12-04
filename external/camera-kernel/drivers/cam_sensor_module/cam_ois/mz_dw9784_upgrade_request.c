// SPDX-License-Identifier: GPL-2.0-only
/*
 * I54 cold07: DW9784 normal-upgrade request entry.
 *
 * Minimal composition of the verified read-only preflight, the verified
 * normal-branch plan and the verified normal upgrade executor.  There is no
 * additional probing, no bypass, no force path and no hardware adaptation
 * here; every decision and every device access belongs to a composed leaf.
 *
 * Ordering is fixed: preflight, then plan, then execute.  A negative
 * preflight result or a plan failure is propagated untouched and execute is
 * not called.  A non-zero result is never consumed: only an explicit zero
 * publishes a decision or action, and an unexpected positive value is
 * reported as -EIO.  The ctrl pointer doubles as the executor's backend
 * context.
 *
 * The caller holds ctrl's device lock and may sleep; this entry neither
 * takes a lock nor assumes anything about the callee's locking.
 *
 * No EXPORT_SYMBOL; the symbol stays inside camera.ko.
 */
#include <linux/errno.h>

#include "mz_dw9784_preflight.h"
#include "mz_dw9784_upgrade_plan.h"
#include "mz_dw9784_upgrade_request.h"

int mz_dw9784_request_normal_upgrade(struct cam_ois_ctrl_t *ctrl,
				     const struct mz_dw9784_upgrade_ops *ops)
{
	enum mz_dw9784_preflight_decision decision;
	enum mz_dw9784_upgrade_action action;
	int rc;

	if (!ctrl)
		return -EINVAL;

	/* Read-only observation first; only zero may publish a decision. */
	rc = mz_dw9784_preflight(ctrl, &decision);
	if (rc)
		return rc > 0 ? -EIO : rc;

	/* Verified normal-branch classification; only zero publishes action. */
	rc = mz_dw9784_plan_upgrade(rc, decision, &action);
	if (rc)
		return rc > 0 ? -EIO : rc;

	/* The backend runs only for a planned action; ctrl is its context. */
	return mz_dw9784_execute_normal_upgrade(action, ops, ctrl);
}
