/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * I54 cold07 kernel-side DW9784 upgrade preflight.
 *
 * Only read-only evidence leaves are joined here; every register access is
 * owned by the proven 03 probes:
 *   fixed chip id            0x7000            mz_dw9784_read_chip_id()
 *   checksum value/status    0x700c/0x700d     mz_dw9784_read_checksum_status()
 *   firmware version pair    0x7001/0x7002     mz_dw9784_read_fw_versions()
 *
 * The final classification is the 04 pure function mz_dw9784_fw_decide();
 * this file adds no policy of its own.
 *
 * A mismatching chip is classified immediately from the chip read alone and
 * no checksum or version register is touched.  A matching chip needs both
 * remaining reads to succeed before the pure decision is evaluated.
 *
 * No firmware download, no write, no registration, no device state change.
 * The caller owns the lifecycle and holds ctrl->ois_mutex; this leaf takes
 * no lock and performs no locking of its own.
 *
 * No EXPORT_SYMBOL; the symbol stays inside camera.ko.
 */
#include <linux/errno.h>
#include <linux/types.h>

#include "mz_dw9784_fw_identity.h"
#include "mz_dw9784_fw_probe.h"
#include "mz_dw9784_checksum_probe.h"
#include "mz_dw9784_preflight.h"

int mz_dw9784_preflight(struct cam_ois_ctrl_t *ctrl,
			enum mz_dw9784_preflight_decision *decision)
{
	struct mz_dw9784_checksum_sample checksum = { 0, 0 };
	u16 chip_id = 0;
	u16 fw_version = 0;
	u16 fw_version_secondary = 0;
	int rc;

	if (!ctrl || !decision)
		return -EINVAL;

	/* Fixed chip-id read is always first. */
	rc = mz_dw9784_read_chip_id(ctrl, &chip_id);
	if (rc < 0)
		return rc;

	/*
	 * An unexpected chip ends the preflight here.  The pure decision is
	 * still the only classifier; with the chip mismatching it returns
	 * CHIP_MISMATCH regardless of the (unread) version and status slots.
	 */
	if (chip_id != MZ_DW9784_CHIP_SAMPLE_ID) {
		*decision = mz_dw9784_fw_decide(chip_id, 0, 0);
		return 0;
	}

	/* Checksum observation and status pair. */
	rc = mz_dw9784_read_checksum_status(ctrl, &checksum);
	if (rc < 0)
		return rc;

	/* Fixed firmware version pair; 0x7001 is the stock version slot. */
	rc = mz_dw9784_read_fw_versions(ctrl, &fw_version,
					&fw_version_secondary);
	if (rc < 0)
		return rc;

	*decision = mz_dw9784_fw_decide(chip_id, fw_version, checksum.status);
	return 0;
}
