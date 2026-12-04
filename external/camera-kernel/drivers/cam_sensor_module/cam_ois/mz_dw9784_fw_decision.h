/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * mz_dw9784_fw_decision.h - offline DW9784 firmware preflight decision.
 *
 * Pure classifier for values that were already read elsewhere.  It does not
 * touch I2C/CCI, does not download, flash or force an update, and does not
 * change any device state.
 *
 * OEM reference: out/cold07-fw-target-identity/audit-v2.tsv
 *   chip identity : device-id read, compared against 0x9784
 *   checksum      : callee returns 5 iff bit0 of the reg-0x700d low byte is
 *                   set, otherwise 0.  rc0 is NOT an unconditional checksum
 *                   pass; a failed read is merely logged and also yields 0.
 *   version       : firmware version key compared against 0x0402
 *
 * ALREADY_TARGET classifies successful reads with matching chip and version
 * and a clear raw status bit 0. It does not verify the checksum value or
 * authorize a firmware upgrade.
 *
 * Target constants come from mz_dw9784_fw_identity.h and are not repeated
 * here.
 */
#ifndef MZ_DW9784_FW_DECISION_H
#define MZ_DW9784_FW_DECISION_H

#include <linux/build_bug.h>
#include <linux/types.h>

#include "mz_dw9784_fw_identity.h"

enum mz_dw9784_preflight_decision {
	MZ_DW9784_CHIP_MISMATCH = 0,
	MZ_DW9784_VERSION_DIFFERS = 1,
	MZ_DW9784_CHECKSUM_RECHECK = 2,
	MZ_DW9784_ALREADY_TARGET = 3,
};

/*
 * Compile-time contract:
 *  - the decision values are frozen (they may cross a module boundary);
 *  - both OEM identity constants fit the u16 probe arguments losslessly.
 */
static_assert(MZ_DW9784_CHIP_MISMATCH == 0 &&
	      MZ_DW9784_VERSION_DIFFERS == 1 &&
	      MZ_DW9784_CHECKSUM_RECHECK == 2 &&
	      MZ_DW9784_ALREADY_TARGET == 3,
	      "mz_dw9784_preflight_decision values are frozen");
static_assert(MZ_DW9784_CHIP_SAMPLE_ID <= 0xffffu,
	      "DW9784 chip sample id must fit the u16 chip argument");
static_assert(MZ_DW9784_FW_VERSION_KEY <= 0xffffu,
	      "DW9784 firmware version key must fit the u16 fw_version argument");

enum mz_dw9784_preflight_decision
mz_dw9784_fw_decide(u16 chip, u16 fw_version, u16 checksum_status);

#endif /* MZ_DW9784_FW_DECISION_H */
