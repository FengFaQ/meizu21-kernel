/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * I54 cold07: DW9784 normal-upgrade request entry.
 *
 * This is the minimal composition point for the verified normal branch.  It
 * joins three already proven pieces and adds no policy of its own:
 *
 *   mz_dw9784_preflight()             04 read-only chip/version/checksum
 *                                     observation,
 *   mz_dw9784_plan_upgrade()          the verified normal-branch
 *                                     classification,
 *   mz_dw9784_execute_normal_upgrade() the verified write/verify/restore
 *                                     sequencer.
 *
 * The call runs preflight, then plan, then execute.  A negative preflight
 * result or any plan failure is returned unchanged and the backend is never
 * entered.  A successful plan action (including SKIP) is handed to execute
 * with the same ctrl pointer as the backend context.
 *
 * The caller owns the device lifecycle and holds ctrl's device lock for the
 * duration of the call; the caller may sleep.  This entry takes no lock of
 * its own and makes no locking assumption about the callee.  It issues no
 * register access, no firmware download and no hardware instruction beyond
 * what the composed leaves perform, and it registers no sysfs attribute.
 *
 * No EXPORT_SYMBOL; the symbol stays inside camera.ko.
 */
#ifndef _MZ_DW9784_UPGRADE_REQUEST_H_
#define _MZ_DW9784_UPGRADE_REQUEST_H_

#include <linux/types.h>

#include "mz_dw9784_upgrade_exec.h"

struct cam_ois_ctrl_t;

/*
 * Run the normal upgrade request against ctrl.
 *
 * Returns -EINVAL for a NULL ctrl.  Otherwise a negative preflight or plan
 * error is returned unchanged, and an unexpected positive preflight or plan
 * value is reported as -EIO.  Only an explicit zero releases a decision or
 * action, so a non-zero result never causes an output to be consumed.  On
 * success returns the execute (program/verify/restore) result.  A SKIP plan
 * completes successfully without touching the backend.
 */
int mz_dw9784_request_normal_upgrade(struct cam_ois_ctrl_t *ctrl,
				     const struct mz_dw9784_upgrade_ops *ops);

#endif /* _MZ_DW9784_UPGRADE_REQUEST_H_ */
