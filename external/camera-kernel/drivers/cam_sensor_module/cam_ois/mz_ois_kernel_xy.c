// SPDX-License-Identifier: GPL-2.0-only
/*
 * I54-02 build variant of the I54-06 stock "ois_xy" sysfs node.
 *
 * Behaviour is taken from the already-audited host models, not a new
 * disassembly:
 *   05/out/cold03/ois-xy-show/ois_xy_show_logic.c  (show control flow)
 *   08/out/cold03/ois-xy-node/ois_xy_store_logic.c (store = return count)
 * Controller/registration shape follows 02/src/cold07/mz_ois_kernel_control.c
 * so the two layers can be injected next to each other with no shared table
 * and no new exported symbol.
 *
 * Fixed behaviour kept from the host model:
 *   show: write 0x80=1 (size 1, WORD/BYTE), read 0x0000 (WORD/BYTE) == 1,
 *         read 0xd000 (WORD/BYTE) == 1 or 0x13, then read 0x0082 and 0x0084
 *         (WORD/WORD).  The two gyro reads both run; a failed one is rendered
 *         as an error line and the callback still returns the byte count.
 *   store: the stock body is "mov x0, x3 / ret", so it returns count and
 *          reads no device, attribute, buffer, or controller state.
 *   state: the stock show refuses cam_ois_state <= CAM_OIS_ACQUIRE.
 *
 * Deliberate kernel-side hardening, same as the 02 layer: NULL/ERR drvdata
 * yields -EINVAL instead of dereferencing 0xcb8/0xf84, output is bounded with
 * sysfs_emit_at(), and show revalidates drvdata after taking ois_mutex.
 *
 * The show/store callbacks are static: only this TU references them.  The
 * bind/unbind hooks are the only cross-file symbols.
 *
 * No EXPORT_SYMBOL; these symbols stay inside camera.ko.
 */
#include <linux/device.h>
#include <linux/err.h>
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/mm.h>
#include <linux/mutex.h>
#include <linux/spinlock.h>
#include <linux/stddef.h>
#include <linux/string.h>
#include <linux/sysfs.h>
#include <linux/types.h>

#include "cam_ois_dev.h"

/* Real camera header: cam_print_log prototype and CAM_PRINT_BOTH/CAM_OIS. */
#include "cam_debug_util.h"
#include "mz_ois_kernel_xy.h"

/*
 * The two controller fields the audited host model reaches through an
 * adapter: drvdata+0xcb8 is the camera I/O handle and drvdata+0xf84 is the
 * state word.  Bind these offsets to named fields, as 02 does.
 */
_Static_assert(offsetof(struct cam_ois_ctrl_t, io_master_info) == 0xcb8,
	       "stock io_master_info offset mismatch");
_Static_assert(offsetof(struct cam_ois_ctrl_t, cam_ois_state) == 0xf84,
	       "stock cam_ois_state offset mismatch");

#define MZ_OIS_XY_REG_ENABLE	0x80U
#define MZ_OIS_XY_REG_ID0	0x0000U
#define MZ_OIS_XY_REG_ID_D000	0xd000U
#define MZ_OIS_XY_REG_GYRO_X	0x0082U
#define MZ_OIS_XY_REG_GYRO_Y	0x0084U
#define MZ_OIS_XY_FW_ALT	0x13U

/*
 * The audited show model logs one event per stock cam_print_log site but
 * does not carry the stock line immediates, and this lane is not allowed to
 * re-derive them.  Use 0 as the line argument so the callsite name plus the
 * event text still identify the branch.  (Known 06 difference, retained.)
 */
#define MZ_OIS_XY_LINE_EVENT	0

/*
 * Ownership record for the one attribute this layer creates.  Separate from
 * the 02 ois_enable table: the header requires the two hooks to coexist
 * without sharing a table.  bind records the device only after
 * device_create_file() succeeds and unbind removes only a recorded device.
 */
#define MZ_OIS_XY_ATTR_SLOTS	8
static DEFINE_SPINLOCK(mz_ois_xy_attr_lock);
static struct device *mz_ois_xy_attr_dev[MZ_OIS_XY_ATTR_SLOTS];

static bool mz_ois_xy_attr_claim(struct device *dev)
{
	unsigned long flags;
	int i;

	spin_lock_irqsave(&mz_ois_xy_attr_lock, flags);
	for (i = 0; i < MZ_OIS_XY_ATTR_SLOTS; i++) {
		if (mz_ois_xy_attr_dev[i] == dev) {
			spin_unlock_irqrestore(&mz_ois_xy_attr_lock, flags);
			return true;
		}
	}
	for (i = 0; i < MZ_OIS_XY_ATTR_SLOTS; i++) {
		if (!mz_ois_xy_attr_dev[i]) {
			mz_ois_xy_attr_dev[i] = dev;
			spin_unlock_irqrestore(&mz_ois_xy_attr_lock, flags);
			return true;
		}
	}
	spin_unlock_irqrestore(&mz_ois_xy_attr_lock, flags);
	return false;
}

static bool mz_ois_xy_attr_release(struct device *dev)
{
	unsigned long flags;
	int i;

	spin_lock_irqsave(&mz_ois_xy_attr_lock, flags);
	for (i = 0; i < MZ_OIS_XY_ATTR_SLOTS; i++) {
		if (mz_ois_xy_attr_dev[i] == dev) {
			mz_ois_xy_attr_dev[i] = NULL;
			spin_unlock_irqrestore(&mz_ois_xy_attr_lock, flags);
			return true;
		}
	}
	spin_unlock_irqrestore(&mz_ois_xy_attr_lock, flags);
	return false;
}

static ssize_t mz_ois_xy_show(struct device *dev, struct device_attribute *attr,
			      char *buf);
static ssize_t mz_ois_xy_store(struct device *dev,
			       struct device_attribute *attr,
			       const char *buf, size_t count);

/* Stock meizu_ois_device_attrs[0]: name "ois_xy", mode 0664. */
static DEVICE_ATTR(ois_xy, 0664, mz_ois_xy_show, mz_ois_xy_store);

static ssize_t mz_ois_xy_show(struct device *dev, struct device_attribute *attr,
			      char *buf)
{
	struct cam_ois_ctrl_t *o_ctrl;
	struct cam_sensor_i2c_reg_array reg = {
		.reg_addr = MZ_OIS_XY_REG_ENABLE,
		.reg_data = 1,
		.delay = 0,
		.data_mask = 0,
	};
	struct cam_sensor_i2c_reg_setting setting = {
		.reg_setting = &reg,
		.size = 1,
		.addr_type = CAMERA_SENSOR_I2C_TYPE_WORD,
		.data_type = CAMERA_SENSOR_I2C_TYPE_BYTE,
		.delay = 0,
		.read_buff = NULL,
		.read_buff_len = 0,
	};
	u32 id0 = 0;
	u32 fw = 0;
	u32 gyro_x = 0;
	u32 gyro_y = 0;
	int state;
	int x_rc;
	int y_rc;
	int rc;
	int len = 0;

	(void)attr;

	if (!dev || !buf)
		return -EINVAL;

	o_ctrl = dev_get_drvdata(dev);
	if (IS_ERR_OR_NULL(o_ctrl)) {
		/* Stock logs o_ctrl: 0x%p is err! and returns -EINVAL. */
		cam_print_log(CAM_PRINT_BOTH, CAM_OIS, CAM_TYPE_ERR,
			      "mz_ois_xy_show", MZ_OIS_XY_LINE_EVENT,
			      "o_ctrl is NULL or err");
		return -EINVAL;
	}

	mutex_lock(&o_ctrl->ois_mutex);
	if (dev_get_drvdata(dev) != o_ctrl) {
		mutex_unlock(&o_ctrl->ois_mutex);
		return -ENODEV;
	}

	state = (int)o_ctrl->cam_ois_state;
	if (state <= (int)CAM_OIS_ACQUIRE) {
		(void)sysfs_emit(buf, "Not in right state(%d) to control OIS\n",
				 state);
		mutex_unlock(&o_ctrl->ois_mutex);
		cam_print_log(CAM_PRINT_BOTH, CAM_OIS, CAM_TYPE_ERR,
			      "mz_ois_xy_show", MZ_OIS_XY_LINE_EVENT,
			      "ois state %d is err!", state);
		/* Stock returns -EINVAL even when the text fits. */
		return -EINVAL;
	}

	rc = camera_io_dev_write(&o_ctrl->io_master_info, &setting);
	if (rc < 0) {
		mutex_unlock(&o_ctrl->ois_mutex);
		cam_print_log(CAM_PRINT_BOTH, CAM_OIS, CAM_TYPE_ERR,
			      "mz_ois_xy_show", MZ_OIS_XY_LINE_EVENT,
			      "write reg:0x%x fail. return:%d.",
			      MZ_OIS_XY_REG_ENABLE, rc);
		return -EPERM;
	}

	rc = camera_io_dev_read(&o_ctrl->io_master_info, MZ_OIS_XY_REG_ID0,
				&id0, CAMERA_SENSOR_I2C_TYPE_WORD,
				CAMERA_SENSOR_I2C_TYPE_BYTE, true);
	if (rc < 0) {
		mutex_unlock(&o_ctrl->ois_mutex);
		cam_print_log(CAM_PRINT_BOTH, CAM_OIS, CAM_TYPE_ERR,
			      "mz_ois_xy_show", MZ_OIS_XY_LINE_EVENT,
			      "read reg:0x%x fail. return:%d.",
			      MZ_OIS_XY_REG_ID0, rc);
		return -EPERM;
	}
	if (id0 != 1U) {
		mutex_unlock(&o_ctrl->ois_mutex);
		cam_print_log(CAM_PRINT_BOTH, CAM_OIS, CAM_TYPE_ERR,
			      "mz_ois_xy_show", MZ_OIS_XY_LINE_EVENT,
			      "read reg:0x%x = 0x%x, expect 1.",
			      MZ_OIS_XY_REG_ID0, id0);
		return -ENOENT;
	}

	rc = camera_io_dev_read(&o_ctrl->io_master_info,
				MZ_OIS_XY_REG_ID_D000, &fw,
				CAMERA_SENSOR_I2C_TYPE_WORD,
				CAMERA_SENSOR_I2C_TYPE_BYTE, true);
	if (rc < 0) {
		mutex_unlock(&o_ctrl->ois_mutex);
		cam_print_log(CAM_PRINT_BOTH, CAM_OIS, CAM_TYPE_ERR,
			      "mz_ois_xy_show", MZ_OIS_XY_LINE_EVENT,
			      "read reg:0x%x fail. return:%d.",
			      MZ_OIS_XY_REG_ID_D000, rc);
		return -EPERM;
	}
	if (fw != 1U && fw != MZ_OIS_XY_FW_ALT) {
		mutex_unlock(&o_ctrl->ois_mutex);
		cam_print_log(CAM_PRINT_BOTH, CAM_OIS, CAM_TYPE_ERR,
			      "mz_ois_xy_show", MZ_OIS_XY_LINE_EVENT,
			      "read reg:0x%x = 0x%x, expect 1 or 0x%x.",
			      MZ_OIS_XY_REG_ID_D000, fw, MZ_OIS_XY_FW_ALT);
		return -EPERM;
	}

	/* Both reads execute regardless of the other's failure.  Formatting is
	 * deferred until after unlock so no output depends on lock hold time. */
	x_rc = camera_io_dev_read(&o_ctrl->io_master_info,
				  MZ_OIS_XY_REG_GYRO_X, &gyro_x,
				  CAMERA_SENSOR_I2C_TYPE_WORD,
				  CAMERA_SENSOR_I2C_TYPE_WORD, true);
	y_rc = camera_io_dev_read(&o_ctrl->io_master_info,
				  MZ_OIS_XY_REG_GYRO_Y, &gyro_y,
				  CAMERA_SENSOR_I2C_TYPE_WORD,
				  CAMERA_SENSOR_I2C_TYPE_WORD, true);
	mutex_unlock(&o_ctrl->ois_mutex);

	if (x_rc < 0)
		cam_print_log(CAM_PRINT_BOTH, CAM_OIS, CAM_TYPE_ERR,
			      "mz_ois_xy_show", MZ_OIS_XY_LINE_EVENT,
			      "read reg:0x%x fail. return:%d.",
			      MZ_OIS_XY_REG_GYRO_X, x_rc);
	if (y_rc < 0)
		cam_print_log(CAM_PRINT_BOTH, CAM_OIS, CAM_TYPE_ERR,
			      "mz_ois_xy_show", MZ_OIS_XY_LINE_EVENT,
			      "read reg:0x%x fail. return:%d.",
			      MZ_OIS_XY_REG_GYRO_Y, y_rc);

	if (x_rc < 0) {
		if (len < PAGE_SIZE)
			len += sysfs_emit_at(buf, len,
					     "gyro_data_x, reg:0x0082, i2c read error, rc:%d\n",
					     x_rc);
	} else {
		if (len < PAGE_SIZE)
			len += sysfs_emit_at(buf, len,
					     "gyro_data_x, reg:0x0082, reg_val:0x%x\n",
					     gyro_x);
	}

	if (y_rc < 0) {
		if (len < PAGE_SIZE)
			len += sysfs_emit_at(buf, len,
					     "gyro_data_y, reg:0x0084, i2c read error, rc:%d\n",
					     y_rc);
	} else {
		if (len < PAGE_SIZE)
			len += sysfs_emit_at(buf, len,
					     "gyro_data_y, reg:0x0084, reg_val:0x%x\n",
					     gyro_y);
	}

	return (ssize_t)len;
}

/*
 * Stock ois_xy_store body: mov x0, x3 / ret.  No device, attribute, buffer,
 * or controller access, and therefore no lock and no unlockable state.
 */
static ssize_t mz_ois_xy_store(struct device *dev,
			       struct device_attribute *attr,
			       const char *buf, size_t count)
{
	(void)dev;
	(void)attr;
	(void)buf;
	return (ssize_t)count;
}

int mz_ois_xy_connect_bind(struct device *dev, struct cam_ois_ctrl_t *o_ctrl,
			   u32 selector)
{
	int rc;

	if (!dev || !o_ctrl)
		return -EINVAL;

	/* Refuse to publish an attribute whose drvdata is not this device's. */
	if (dev_get_drvdata(dev) != o_ctrl)
		return -EINVAL;

	/* Same stock filter as 02: publish only when low16(selector) == 0. */
	if ((selector & 0xffffU) != 0)
		return 0;

	rc = device_create_file(dev, &dev_attr_ois_xy);
	if (rc) {
		cam_print_log(CAM_PRINT_BOTH, CAM_OIS, CAM_TYPE_ERR,
			      "mz_ois_xy_connect_bind", MZ_OIS_XY_LINE_EVENT,
			      "device_create_file(ois_xy) failed %d", rc);
		return rc;
	}

	if (!mz_ois_xy_attr_claim(dev)) {
		/* No ownership slot: undo our own creation rather than leave an
		 * untracked node behind. */
		device_remove_file(dev, &dev_attr_ois_xy);
		return -ENOSPC;
	}

	return 0;
}

/*
 * Called at the top of cam_ois_component_unbind(), before the vendor
 * cam_ois_shutdown()/kfree() sequence.  device_remove_file() drains
 * still-active callbacks; ois_mutex is deliberately not taken here because a
 * callback may hold it.  A node created by someone else is never removed.
 */
void mz_ois_xy_connect_unbind(struct device *dev)
{
	if (!dev)
		return;

	if (mz_ois_xy_attr_release(dev))
		device_remove_file(dev, &dev_attr_ois_xy);
}
