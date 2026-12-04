// SPDX-License-Identifier: GPL-2.0-only
/*
 * I54 cold07: DW9784 normal-branch upgrade classification.
 *
 * Pure mapping from the 04 preflight decision to an upgrade action.  It
 * reads no register, writes no register, takes no lock, registers no
 * device and changes no hardware state.  The normal write path is joined
 * separately and carries its own verification and lock constraints.
 *
 * No OEM force path, no hardware instruction and no sysfs leaf is added
 * here.
 *
 * No EXPORT_SYMBOL; the symbol stays inside camera.ko.
 */
#include <linux/errno.h>

#include "mz_dw9784_upgrade_plan.h"

int mz_dw9784_plan_upgrade(int probe_rc,
			   enum mz_dw9784_preflight_decision decision,
			   enum mz_dw9784_upgrade_action *action)
{
	enum mz_dw9784_upgrade_action next;

	/* A failed preflight is returned unchanged and never reclassified. */
	if (probe_rc < 0)
		return probe_rc;

	/*
	 * The preflight publishes 0 only.  A positive value cannot come from
	 * it, and a NULL action is an empty output slot; both are caller
	 * errors and *action stays untouched.
	 */
	if (probe_rc > 0 || !action)
		return -EINVAL;

	switch (decision) {
	case MZ_DW9784_ALREADY_TARGET:
		next = MZ_DW9784_UPGRADE_SKIP;
		break;
	case MZ_DW9784_VERSION_DIFFERS:
		next = MZ_DW9784_UPGRADE_PROGRAM_VERIFY;
		break;
	/*
	 * Well-formed but not a normal upgrade: the checksum needs another
	 * read and a mismatching chip is not the target device.  Both fail
	 * without publishing an action.
	 */
	case MZ_DW9784_CHECKSUM_RECHECK:
		return -EBADMSG;
	case MZ_DW9784_CHIP_MISMATCH:
		return -ENODEV;
	default:
		/* Value outside the frozen preflight contract. */
		return -EINVAL;
	}

	*action = next;
	return 0;
}
