// SPDX-License-Identifier: GPL-2.0-only
/*
 * mz_dw9784_fw_decision.c - offline DW9784 firmware preflight decision.
 *
 * Pure classifier for already-read probe values.  No I2C/CCI access, no
 * download, no flash, no force or "run update" branch, no device state
 * change.  Inputs are the preflight results; the return value is a
 * classification only.
 */

#include "mz_dw9784_fw_decision.h"

/* OEM checksum callee signals mismatch only through bit0 of the status. */
#define MZ_DW9784_CHECKSUM_STATUS_BIT	0x0001u

enum mz_dw9784_preflight_decision
mz_dw9784_fw_decide(u16 chip, u16 fw_version, u16 checksum_status)
{
	/* 1. Chip identity probe: any deviation from the sample id is fatal. */
	if (chip != (u16)MZ_DW9784_CHIP_SAMPLE_ID)
		return MZ_DW9784_CHIP_MISMATCH;

	/*
	 * 2. Checksum probe.  The OEM callee returns 5 exactly when bit0 is
	 * set, so bit0 set means the checksum side did not confirm the
	 * recorded target.
	 */
	if (checksum_status & MZ_DW9784_CHECKSUM_STATUS_BIT)
		return MZ_DW9784_CHECKSUM_RECHECK;

	/* 3. Firmware version key. */
	if (fw_version != (u16)MZ_DW9784_FW_VERSION_KEY)
		return MZ_DW9784_VERSION_DIFFERS;

	/* 4. Both read-only probes are clean and the version key matches. */
	return MZ_DW9784_ALREADY_TARGET;
}
