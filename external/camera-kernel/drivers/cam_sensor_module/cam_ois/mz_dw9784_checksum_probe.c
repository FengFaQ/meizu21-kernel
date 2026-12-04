/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * I54 cold07 kernel-side implementation of the stock fixed DW9784 firmware
 * checksum observation probe.
 *
 * Behaviour taken from the proven stock disassembly at
 *   05/out/reworkCold07FirmwareQmiVbat01/checksum-fw-chk-disasm.log
 *   dw9784_checksum_fw_chk @0x16421c in camera.ko
 *   (sha256 bf00cb6a38385c51ead95bf857198c12379b4ea06d24de6eb7894ba273ea70b5)
 *
 *   0x164244: read 0x700c, WORD address and WORD data, probing = true;
 *   0x1642a4: read 0x700d the same way, attempted even if the first failed;
 *   both reads land in real u32 stack slots, only the low 16 bits are used.
 *
 * The stock function logs a failed read and still uses the slot value, then
 * turns bit 0 of the status word into a 0/5 result.  This leaf is only an
 * observation primitive: it keeps the first negative error and publishes
 * nothing, and it makes no health, calibration or upgrade decision at all.
 *
 * Only these two fixed addresses exist in this TU.  There is no generic
 * register helper and no write.
 *
 * The caller validates its own inputs and holds ctrl->ois_mutex; this leaf
 * deliberately takes no lock and registers nothing.
 *
 * No EXPORT_SYMBOL; these symbols stay inside camera.ko.
 */
#include <linux/errno.h>
#include <linux/types.h>

#include "cam_ois_dev.h"
#include "cam_sensor_io.h"
#include "cam_debug_util.h"

#include "mz_dw9784_checksum_probe.h"

/* Stock fixed checksum observation registers. */
#define MZ_DW9784_REG_FW_CHECKSUM	0x700cU
#define MZ_DW9784_REG_FW_CHECK_STATUS	0x700dU

int mz_dw9784_read_checksum_status(struct cam_ois_ctrl_t *ctrl,
				   struct mz_dw9784_checksum_sample *sample)
{
	u32 value_word = 0;
	u32 status_word = 0;
	int value_rc;
	int status_rc;
	int rc;

	if (!ctrl || !sample)
		return -EINVAL;

	/* 0x164244: first fixed read, real u32 slot, WORD/WORD, probing. */
	value_rc = camera_io_dev_read(&ctrl->io_master_info,
				      MZ_DW9784_REG_FW_CHECKSUM,
				      &value_word,
				      CAMERA_SENSOR_I2C_TYPE_WORD,
				      CAMERA_SENSOR_I2C_TYPE_WORD, true);

	/* 0x1642a4: stock attempts the status read regardless of the first. */
	status_rc = camera_io_dev_read(&ctrl->io_master_info,
				       MZ_DW9784_REG_FW_CHECK_STATUS,
				       &status_word,
				       CAMERA_SENSOR_I2C_TYPE_WORD,
				       CAMERA_SENSOR_I2C_TYPE_WORD, true);

	/* Any negative result wins; the first failing read supplies the errno. */
	rc = (value_rc < 0) ? value_rc : status_rc;
	if (rc < 0) {
		CAM_ERR(CAM_OIS,
			"mz_dw9784_read_checksum_status: 0x%04x rc:%d, 0x%04x rc:%d",
			MZ_DW9784_REG_FW_CHECKSUM, value_rc,
			MZ_DW9784_REG_FW_CHECK_STATUS, status_rc);
		return rc;
	}

	/* Both reads succeeded: publish both low 16 bits together. */
	sample->value = (u16)value_word;
	sample->status = (u16)status_word;
	return 0;
}
