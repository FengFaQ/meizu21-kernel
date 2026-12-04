/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * I54 cold07: read-only DW9784 upgrade preflight.
 *
 * This leaf only composes already proven read-only pieces:
 *   - mz_dw9784_read_chip_id() / mz_dw9784_read_fw_versions()
 *     (03, fixed 0x7000/0x7001/0x7002 WORD/WORD reads),
 *   - mz_dw9784_read_checksum_status() (03, fixed 0x700c/0x700d reads),
 *   - mz_dw9784_fw_decide() (04, pure decision, no I/O).
 *
 * The target chip identity comes from the proven offline constant
 * MZ_DW9784_CHIP_SAMPLE_ID (04 mz_dw9784_fw_identity.h, stock 0x165cf8).
 *
 * Sequence:
 *   1. read the fixed chip-id register; any negative result is returned;
 *   2. if the chip id is not the target, call the pure decision once and
 *      publish CHIP_MISMATCH without any further register read;
 *   3. read the checksum observation/status pair; any negative result is
 *      returned;
 *   4. read the fixed firmware version pair; any negative result is
 *      returned (the 0x7001 slot is the version the stock precheck uses);
 *   5. call the pure decision and publish it.
 *
 * The decision output is written only after step 2 or step 5 succeeds; every
 * error path returns the errno directly and leaves *decision untouched.
 * There is no firmware download, no write, no device registration and no
 * hardware state change.  The caller validates the device lifecycle and
 * holds ctrl->ois_mutex for the duration of the call; this leaf takes no lock
 * of its own.
 *
 * No EXPORT_SYMBOL; the symbol stays inside camera.ko.
 */
#ifndef _MZ_DW9784_PREFLIGHT_H_
#define _MZ_DW9784_PREFLIGHT_H_

#include <linux/types.h>

#include "mz_dw9784_fw_decision.h"

struct cam_ois_ctrl_t;

/*
 * Run the read-only preflight.
 *
 * Returns 0 and publishes the pure decision only when the chip-id read
 * succeeded (a mismatching chip is itself a valid conclusion) or when all
 * required reads succeeded.  Returns the first negative probe errno without
 * publishing a decision otherwise.  Returns -EINVAL for a NULL ctrl or
 * decision.
 */
int mz_dw9784_preflight(struct cam_ois_ctrl_t *ctrl,
			enum mz_dw9784_preflight_decision *decision);

#endif /* _MZ_DW9784_PREFLIGHT_H_ */
