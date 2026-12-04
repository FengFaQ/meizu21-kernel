// SPDX-License-Identifier: GPL-2.0-only
/*
 * "oisEnable" show() helper for the CCI/io_master_info path.
 *
 * Stock behaviour (camera.ko, oisEnable_show +0x1636e0..0x16374c):
 *   value = 0;
 *   rc = camera_io_dev_read(&ctrl->io_master_info, 0x7010, &value,
 *                           CAMERA_SENSOR_I2C_TYPE_WORD,
 *                           CAMERA_SENSOR_I2C_TYPE_WORD, false);
 *   <log rc and value>
 *   sprintf(buf, "oisEnable = %d\n", value == 0x1000);
 *
 * The runtime rc only goes to the log.  A non-zero rc does not force the
 * value, and only the exact 0x1000 value reports 1.
 */
#include <linux/sysfs.h>

#include "cam_ois_dev.h"
#include "cam_sensor_io.h"
#include "cam_debug_util.h"

#include "mz_ois_enable_cci.h"

ssize_t mz_ois_enable_cci_show(struct cam_ois_ctrl_t *ctrl, char *buf)
{
	u32 value = 0;
	int rc;

	if (!ctrl || !buf)
		return -EINVAL;

	/*
	 * ctrl is kept alive by the sysfs attribute owner and callers are
	 * serialized there; this helper takes no shared table and adds no
	 * new lock.
	 */
	rc = camera_io_dev_read(&ctrl->io_master_info, 0x7010, &value,
				CAMERA_SENSOR_I2C_TYPE_WORD,
				CAMERA_SENSOR_I2C_TYPE_WORD, false);
	if (rc)
		CAM_ERR(CAM_OIS, "oisEnable read failed rc=%d", rc);

	return sysfs_emit(buf, "oisEnable = %d\n", value == 0x1000);
}
