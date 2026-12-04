/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * I54 cold07 kernel-side implementation of the stock fixed DW9784 probes.
 *
 * Behaviour taken from the proven stock disassembly at
 *   out/cold07-fw-qmi-vbat01/10-chip_id_chk.dis  (dw9784_chip_id_chk)
 *   out/cold07-fw-qmi-vbat01/11-fw_ver_chk.dis   (dw9784_fw_ver_chk)
 *
 *   0x164170: read 0x7000 with WORD address and WORD data, probing = true;
 *   0x1643f8: read 0x7001 the same way;
 *   0x164458: read 0x7002 the same way, attempted even if the first failed;
 *   success publishes only the low 16 bits of each u32 slot.
 *
 * The stock functions log a failed read and continue with the slot value.
 * These precheck primitives keep the error instead: the first negative
 * camera_io_dev_read() result is returned and no value is published, so a
 * caller must stop selection or upgrade rather than trust a stale slot.
 *
 * Only these three fixed addresses exist in this TU.  There is no generic
 * register helper and no write.
 *
 * The caller validates its arguments and holds ctrl->ois_mutex; this leaf
 * deliberately takes no lock and registers nothing.
 *
 * No EXPORT_SYMBOL; these symbols stay inside camera.ko.
 */
#include <linux/errno.h>
#include <linux/types.h>

#include "cam_ois_dev.h"
#include "cam_sensor_io.h"
#include "cam_debug_util.h"

#include "mz_dw9784_fw_probe.h"

/* Stock fixed precheck registers. */
#define MZ_DW9784_REG_CHIP_ID		0x7000U
#define MZ_DW9784_REG_FW_VER_PRIMARY	0x7001U
#define MZ_DW9784_REG_FW_VER_SECONDARY	0x7002U

int mz_dw9784_read_chip_id(struct cam_ois_ctrl_t *ctrl, u16 *id)
{
	u32 value = 0;
	int rc;

	if (!ctrl || !id)
		return -EINVAL;

	/* 0x164170: u32 output, WORD/WORD, probing. */
	rc = camera_io_dev_read(&ctrl->io_master_info, MZ_DW9784_REG_CHIP_ID,
				&value, CAMERA_SENSOR_I2C_TYPE_WORD,
				CAMERA_SENSOR_I2C_TYPE_WORD, true);
	if (rc < 0) {
		CAM_ERR(CAM_OIS,
			"mz_dw9784_read_chip_id: read 0x%04x failed rc:%d",
			MZ_DW9784_REG_CHIP_ID, rc);
		return rc;
	}

	*id = (u16)value;
	return 0;
}

int mz_dw9784_read_fw_versions(struct cam_ois_ctrl_t *ctrl, u16 *primary,
			       u16 *secondary)
{
	u32 primary_value = 0;
	u32 secondary_value = 0;
	int primary_rc;
	int secondary_rc;
	int rc;

	if (!ctrl || !primary || !secondary)
		return -EINVAL;

	/* 0x1643f8: first fixed version read. */
	primary_rc = camera_io_dev_read(&ctrl->io_master_info,
					MZ_DW9784_REG_FW_VER_PRIMARY,
					&primary_value,
					CAMERA_SENSOR_I2C_TYPE_WORD,
					CAMERA_SENSOR_I2C_TYPE_WORD, true);

	/* 0x164458: stock attempts the second read regardless of the first. */
	secondary_rc = camera_io_dev_read(&ctrl->io_master_info,
					  MZ_DW9784_REG_FW_VER_SECONDARY,
					  &secondary_value,
					  CAMERA_SENSOR_I2C_TYPE_WORD,
					  CAMERA_SENSOR_I2C_TYPE_WORD, true);

	if (primary_rc < 0)
		rc = primary_rc;
	else
		rc = secondary_rc;

	if (rc < 0) {
		CAM_ERR(CAM_OIS,
			"mz_dw9784_read_fw_versions: 0x%04x rc:%d, 0x%04x rc:%d",
			MZ_DW9784_REG_FW_VER_PRIMARY, primary_rc,
			MZ_DW9784_REG_FW_VER_SECONDARY, secondary_rc);
		return rc;
	}

	*primary = (u16)primary_value;
	*secondary = (u16)secondary_value;
	return 0;
}
