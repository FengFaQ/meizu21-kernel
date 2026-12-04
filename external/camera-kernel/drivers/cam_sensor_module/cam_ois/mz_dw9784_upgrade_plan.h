/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * I54 cold07: DW9784 normal-branch upgrade classification.
 *
 * This is the classification half of the Meizu original normal upgrade
 * branch that is already verified.  It consumes the outcome of the 04
 * read-only preflight decision and turns the two usable normal results
 * into an upgrade action:
 *
 *   ALREADY_TARGET   -> SKIP            (nothing to program)
 *   VERSION_DIFFERS  -> PROGRAM_VERIFY  (hand to the verified write path)
 *
 * The remaining preflight results do not describe a normal upgrade and are
 * rejected, even though they are well formed:
 *
 *   CHECKSUM_RECHECK -> -EBADMSG
 *   CHIP_MISMATCH    -> -ENODEV
 *
 * Anything else is an unverified producer value and yields -EINVAL.
 *
 * No I2C/CCI access, no download, no flash, no force path, no sysfs and no
 * hardware instruction.  The write path has its own verification and lock
 * constraints; the caller owns the device lifecycle and holds
 * ctrl->ois_mutex across preflight and this call.
 *
 * No EXPORT_SYMBOL; the symbol stays inside camera.ko.
 */
#ifndef _MZ_DW9784_UPGRADE_PLAN_H_
#define _MZ_DW9784_UPGRADE_PLAN_H_

#include <linux/errno.h>
#include <linux/types.h>

#include "mz_dw9784_fw_decision.h"

enum mz_dw9784_upgrade_action {
	MZ_DW9784_UPGRADE_SKIP = 0,
	MZ_DW9784_UPGRADE_PROGRAM_VERIFY = 1,
};

/*
 * These values are part of the module-internal contract with the write
 * path; keep them frozen.
 */
static_assert(MZ_DW9784_UPGRADE_SKIP == 0 &&
	      MZ_DW9784_UPGRADE_PROGRAM_VERIFY == 1,
	      "mz_dw9784_upgrade_action values are frozen");

/*
 * Map a completed preflight (probe_rc == 0) to an upgrade action.
 *
 * On success stores the action through *action and returns 0.  A negative
 * probe_rc is returned unchanged.  A positive probe_rc (the preflight only
 * publishes 0), a NULL action (empty output slot) or an unknown decision
 * returns -EINVAL.  Every failure leaves *action untouched.
 */
int mz_dw9784_plan_upgrade(int probe_rc,
			   enum mz_dw9784_preflight_decision decision,
			   enum mz_dw9784_upgrade_action *action);

#endif /* _MZ_DW9784_UPGRADE_PLAN_H_ */
