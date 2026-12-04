// SPDX-License-Identifier: GPL-2.0-only
/*
 * I54-07: real kernel-side "ois_reset" attribute.
 *
 * Stock provenance (read-only camera.ko, 6,201,496 B, sha256 bf00cb6a...):
 *   attr entry : meizu_ois_device_attrs[7] ".data+0x7f990", name
 *                "ois_reset", mode 0664, show .text+0x16333c,
 *                store .text+0x1633ac
 *   show       : report-only, sprintf(buf, "%d \n", GLOBAL cali_exec_result)
 *   store      : parsed value must be 1; drvdata (dev+0x98) non-NULL and
 *                not IS_ERR; cam_ois_state (ctrl+0xf84) must be 3; then
 *                WORD/WORD 0xd000=1 pre-write, 4000 us delay, GLOBAL
 *                dw9784_ois_reset @0x15f14c, GLOBAL result = 0, return count.
 *
 * The low-level reset is NOT reimplemented.  mz_ois_kernel_global_reset()
 * (02/src/cold07/mz_ois_kernel_control.c:221) is the recovered GLOBAL
 * dw9784_ois_reset; the single fixed pre-write goes through that file's
 * existing camera_i2c_write_bytes equivalent, mz_camera_i2c_write_bytes()
 * (02/src/cold07/mz_ois_kernel_control.c:160).
 *
 * Deliberate differences from the stock store are listed in the I54-07
 * report; the main one is the per-controller ois_mutex plus drvdata
 * re-check that serializes this call with cam_ois_shutdown().
 */

#include <linux/delay.h>
#include <linux/device.h>
#include <linux/err.h>
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/mm.h>
#include <linux/mutex.h>
#include <linux/spinlock.h>
#include <linux/stddef.h>
#include <linux/sysfs.h>
#include <linux/types.h>

#include "cam_ois_dev.h"
#include "cam_debug_util.h"
#include "mz_ois_kernel_control.h"
#include "mz_ois_reset_kernel.h"

/* Stock store's pre-reset write: camera_i2c_write_bytes(...,0xd000,1,1). */
#define MZ_OIS_RESET_REG_ENABLE		0xd000U
#define MZ_OIS_RESET_ENABLE_VALUE	1U

/* Stock store's pre-reset delay: __const_udelay(0x01062560) == 4000 us. */
#define MZ_OIS_RESET_FIRST_DELAY	0x01062560UL

/*
 * mz_camera_i2c_write_bytes() is declared module-internally in
 * mz_ois_kernel_control.h; its definition, allocation, camera_io_dev_write()
 * call, failure log and kfree stay in mz_ois_kernel_control.c and are not
 * copied here.
 */

/* Stock .data+0x7f518 image is 0xffffffff. */
int mz_ois_cali_exec_result = -1;

/*
 * meizu_ois_reset_show @0x16333c: pure report.  The stock callback never
 * loads dev or drvdata and never touches the controller, state, I2C or
 * delays; it only formats the GLOBAL signed result.  Keep that property.
 *
 * Stock uses sprintf(); this uses scnprintf() bounded by PAGE_SIZE.  The
 * longest stock output ("-2147483648 \n") is 13 bytes, so both produce the
 * same bytes for every value.
 */
static ssize_t mz_ois_reset_show(struct device *dev,
				 struct device_attribute *attr, char *buf)
{
	(void)dev;
	(void)attr;

	return scnprintf(buf, PAGE_SIZE, "%d \n",
			 READ_ONCE(mz_ois_cali_exec_result));
}

/*
 * meizu_ois_reset_store @0x1633ac.
 *
 * Accepted condition is the parsed value, not sscanf()'s return: a parse
 * failure leaves input at 0 and is rejected by the same test.  The
 * "ois enable %d is ok" log is emitted before the drvdata lookup, exactly
 * as in stock.  A negative pre-write result is logged but does not stop
 * the reset and does not change the return value.
 */
static ssize_t mz_ois_reset_store(struct device *dev,
				  struct device_attribute *attr,
				  const char *buf, size_t count)
{
	struct cam_ois_ctrl_t *o_ctrl;
	int input = 0;
	int rc;

	(void)attr;

	if (!dev || !buf)
		return -EINVAL;

	/* 0x1633f0: sscanf("%d\n"), return ignored. */
	(void)sscanf(buf, "%d\n", &input);

	/* 0x1633f4..0x1633fc: cmp #1; b.ne invalid. */
	if (input != 1) {
		CAM_ERR(CAM_OIS, "ois_reset: invalid input %d", input);
		return -EINVAL;
	}

	/* 0x163424: logged before the drvdata load. */
	CAM_INFO(CAM_OIS, "ois enable %d is ok", input);

	/* 0x163428: per-device controller, not a module-global pointer. */
	o_ctrl = dev_get_drvdata(dev);

	/* 0x163450/0x163454: NULL or IS_ERR -> -EINVAL. */
	if (!o_ctrl || IS_ERR(o_ctrl)) {
		CAM_ERR(CAM_OIS, "ois_reset: invalid controller %p", o_ctrl);
		return -EINVAL;
	}

	/*
	 * The stock store runs unlocked.  Hold the per-controller mutex so
	 * the state check, pre-write, delays and reset cannot interleave
	 * with cam_ois_shutdown(); re-check drvdata under the lock because
	 * unbind clears it.
	 */
	mutex_lock(&o_ctrl->ois_mutex);
	if (dev_get_drvdata(dev) != o_ctrl) {
		mutex_unlock(&o_ctrl->ois_mutex);
		return -ENODEV;
	}

	/* 0x16345c: cam_ois_state must be 3 (CAM_OIS_START). */
	if (o_ctrl->cam_ois_state != CAM_OIS_START) {
		CAM_ERR(CAM_OIS, "ois state %d is err!",
			o_ctrl->cam_ois_state);
		/* 0x16352c: GLOBAL result = -1, return -EIO. */
		WRITE_ONCE(mz_ois_cali_exec_result, -1);
		mutex_unlock(&o_ctrl->ois_mutex);
		return -EIO;
	}

	/*
	 * 0x163468: one WORD/WORD size-1 0xd000=1 pre-write through the
	 * GLOBAL helper.  Failure is logged only (see stock 0x163484).
	 */
	rc = mz_camera_i2c_write_bytes(o_ctrl,
				       CAMERA_SENSOR_I2C_TYPE_WORD,
				       CAMERA_SENSOR_I2C_TYPE_WORD,
				       MZ_OIS_RESET_REG_ENABLE,
				       MZ_OIS_RESET_ENABLE_VALUE, 1U);
	if (rc < 0)
		CAM_ERR(CAM_OIS, "ois_reset: pre-write 0x%x failed %d",
			MZ_OIS_RESET_REG_ENABLE, rc);

	/* 0x1634b0: 4000 us. */
	__const_udelay(MZ_OIS_RESET_FIRST_DELAY);

	/* 0x1634c0: GLOBAL dw9784_ois_reset @0x15f14c (LOCAL @0x163f18 is
	 * a different path and is not reachable from this attribute). */
	mz_ois_kernel_global_reset(o_ctrl);

	/* 0x1634c4: success clears the GLOBAL result. */
	WRITE_ONCE(mz_ois_cali_exec_result, 0);

	mutex_unlock(&o_ctrl->ois_mutex);

	/* 0x163574: return the original count. */
	return (ssize_t)count;
}

/* Stock meizu_ois_device_attrs[7]: "ois_reset", mode 0664. */
static DEVICE_ATTR(ois_reset, 0664, mz_ois_reset_show, mz_ois_reset_store);

/*
 * Creation record.  Mirrors the ownership discipline of the 02 connector:
 * a failed or skipped device_create_file() never leads to removing a node
 * this slice did not create.  The stock selector filter (low 16 bits of
 * soc_info.index clear) is applied by the bind hook, not here.
 */
#define MZ_OIS_RESET_ATTR_SLOTS	8
static DEFINE_SPINLOCK(mz_ois_reset_attr_lock);
static struct device *mz_ois_reset_attr_dev[MZ_OIS_RESET_ATTR_SLOTS];

static bool mz_ois_reset_attr_claim(struct device *dev)
{
	unsigned long flags;
	int i;

	spin_lock_irqsave(&mz_ois_reset_attr_lock, flags);
	for (i = 0; i < MZ_OIS_RESET_ATTR_SLOTS; i++) {
		if (mz_ois_reset_attr_dev[i] == dev) {
			spin_unlock_irqrestore(&mz_ois_reset_attr_lock, flags);
			return true;
		}
	}
	for (i = 0; i < MZ_OIS_RESET_ATTR_SLOTS; i++) {
		if (!mz_ois_reset_attr_dev[i]) {
			mz_ois_reset_attr_dev[i] = dev;
			spin_unlock_irqrestore(&mz_ois_reset_attr_lock, flags);
			return true;
		}
	}
	spin_unlock_irqrestore(&mz_ois_reset_attr_lock, flags);
	return false;
}

static bool mz_ois_reset_attr_release(struct device *dev)
{
	unsigned long flags;
	int i;

	spin_lock_irqsave(&mz_ois_reset_attr_lock, flags);
	for (i = 0; i < MZ_OIS_RESET_ATTR_SLOTS; i++) {
		if (mz_ois_reset_attr_dev[i] == dev) {
			mz_ois_reset_attr_dev[i] = NULL;
			spin_unlock_irqrestore(&mz_ois_reset_attr_lock, flags);
			return true;
		}
	}
	spin_unlock_irqrestore(&mz_ois_reset_attr_lock, flags);
	return false;
}

int mz_ois_reset_attr_create(struct device *dev)
{
	int rc;

	if (!dev)
		return -EINVAL;

	rc = device_create_file(dev, &dev_attr_ois_reset);
	if (rc)
		return rc;

	if (!mz_ois_reset_attr_claim(dev)) {
		device_remove_file(dev, &dev_attr_ois_reset);
		return -ENOSPC;
	}

	return 0;
}

void mz_ois_reset_attr_remove(struct device *dev)
{
	if (!dev)
		return;

	if (mz_ois_reset_attr_release(dev))
		device_remove_file(dev, &dev_attr_ois_reset);
}
