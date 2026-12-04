// SPDX-License-Identifier: GPL-2.0-only
/*
 * "oisEnable" sysfs attribute (CCI/io_master_info path).
 *
 * Registration/ownership follows the batch pattern in
 * src/cold07-selfstore/mz_ois_kernel_cali_data.c: record only after
 * device_create_file() succeeds, and unbind removes only a recorded device.
 *
 * show() resolves the controller from the same device, revalidates it under
 * ctrl->ois_mutex (drvdata unchanged and CCI_MASTER still in use), then calls
 * the already-built mz_ois_enable_cci_show() helper.  A missing controller
 * reports the stock "no controller" result, oisEnable = 0.
 */
#include <linux/device.h>
#include <linux/err.h>
#include <linux/errno.h>
#include <linux/mutex.h>
#include <linux/spinlock.h>
#include <linux/sysfs.h>
#include <linux/types.h>

#include "cam_ois_dev.h"

/* Real camera header: cam_print_log prototype and CAM_PRINT_BOTH/CAM_OIS. */
#include "cam_debug_util.h"

#include "mz_ois_enable_cci.h"
#include "mz_ois_enable_cci_attr.h"

/*
 * The audited stock attribute does not carry the create-failure line
 * immediate and this lane does not re-derive it.  Use 0 so the callsite name
 * plus the event text identify the branch.
 */
#define MZ_OIS_ENABLE_CCI_ATTR_LINE_EVENT	0

/*
 * Ownership record for the one attribute this layer creates.  bind records
 * the device only after device_create_file() succeeds, and unbind removes
 * only a recorded device.
 */
#define MZ_OIS_ENABLE_CCI_ATTR_SLOTS	8
static DEFINE_SPINLOCK(mz_ois_enable_cci_attr_lock);
static struct device *mz_ois_enable_cci_attr_dev[MZ_OIS_ENABLE_CCI_ATTR_SLOTS];

static bool mz_ois_enable_cci_attr_claim(struct device *dev)
{
	unsigned long flags;
	int i;

	spin_lock_irqsave(&mz_ois_enable_cci_attr_lock, flags);
	for (i = 0; i < MZ_OIS_ENABLE_CCI_ATTR_SLOTS; i++) {
		if (mz_ois_enable_cci_attr_dev[i] == dev) {
			spin_unlock_irqrestore(&mz_ois_enable_cci_attr_lock,
					       flags);
			return true;
		}
	}
	for (i = 0; i < MZ_OIS_ENABLE_CCI_ATTR_SLOTS; i++) {
		if (!mz_ois_enable_cci_attr_dev[i]) {
			mz_ois_enable_cci_attr_dev[i] = dev;
			spin_unlock_irqrestore(&mz_ois_enable_cci_attr_lock,
					       flags);
			return true;
		}
	}
	spin_unlock_irqrestore(&mz_ois_enable_cci_attr_lock, flags);
	return false;
}

static bool mz_ois_enable_cci_attr_release(struct device *dev)
{
	unsigned long flags;
	int i;

	spin_lock_irqsave(&mz_ois_enable_cci_attr_lock, flags);
	for (i = 0; i < MZ_OIS_ENABLE_CCI_ATTR_SLOTS; i++) {
		if (mz_ois_enable_cci_attr_dev[i] == dev) {
			mz_ois_enable_cci_attr_dev[i] = NULL;
			spin_unlock_irqrestore(&mz_ois_enable_cci_attr_lock,
					       flags);
			return true;
		}
	}
	spin_unlock_irqrestore(&mz_ois_enable_cci_attr_lock, flags);
	return false;
}

static ssize_t mz_ois_enable_cci_attr_show(struct device *dev,
					   struct device_attribute *attr,
					   char *buf);

/* Stock meizu_ois_device_attrs[9]: name "oisEnable", mode 0664, store NULL. */
static DEVICE_ATTR(oisEnable, MZ_OIS_ENABLE_CCI_ATTR_MODE,
		   mz_ois_enable_cci_attr_show, NULL);

static ssize_t mz_ois_enable_cci_attr_show(struct device *dev,
					   struct device_attribute *attr,
					   char *buf)
{
	struct cam_ois_ctrl_t *o_ctrl;
	ssize_t rc;

	(void)attr;

	if (!buf)
		return -EINVAL;

	/* Same device the driver data was installed on. */
	o_ctrl = dev ? dev_get_drvdata(dev) : NULL;
	if (IS_ERR_OR_NULL(o_ctrl))
		return sysfs_emit(buf, "oisEnable = 0\n");

	mutex_lock(&o_ctrl->ois_mutex);

	/* Recheck both the device binding and the real CCI path under lock. */
	if (dev_get_drvdata(dev) != o_ctrl ||
	    o_ctrl->io_master_info.master_type != CCI_MASTER) {
		mutex_unlock(&o_ctrl->ois_mutex);
		return sysfs_emit(buf, "oisEnable = 0\n");
	}

	/* The built helper takes no lock; serialization is ours. */
	rc = mz_ois_enable_cci_show(o_ctrl, buf);

	mutex_unlock(&o_ctrl->ois_mutex);
	return rc;
}

int mz_ois_enable_cci_bind(struct device *dev,
			   struct cam_ois_ctrl_t *o_ctrl, u32 selector)
{
	int rc;

	if (!dev || !o_ctrl)
		return -EINVAL;

	/* Refuse to publish an attribute whose drvdata is not this device's. */
	if (dev_get_drvdata(dev) != o_ctrl)
		return -EINVAL;

	/* DT cell-index 0 only, matching the stock create selector test. */
	if ((selector & 0xffffU) != 0)
		return 0;

	/* This attribute belongs to the CCI path; the actual master decides. */
	if (o_ctrl->io_master_info.master_type != CCI_MASTER)
		return 0;

	rc = device_create_file(dev, &dev_attr_oisEnable);
	if (rc) {
		cam_print_log(CAM_PRINT_BOTH, CAM_OIS, CAM_TYPE_ERR,
			      "mz_ois_enable_cci_bind",
			      MZ_OIS_ENABLE_CCI_ATTR_LINE_EVENT,
			      "device_create_file(oisEnable) failed %d", rc);
		return rc;
	}

	if (!mz_ois_enable_cci_attr_claim(dev)) {
		/* No ownership slot: undo our own creation. */
		device_remove_file(dev, &dev_attr_oisEnable);
		return -ENOSPC;
	}

	return 0;
}

/*
 * Called at the top of cam_ois_component_unbind(), outside the platform
 * free path and without ois_mutex, so device_remove_file() can drain
 * still-active callbacks.  A node created by someone else is never removed.
 */
void mz_ois_enable_cci_unbind(struct device *dev)
{
	if (!dev)
		return;

	if (mz_ois_enable_cci_attr_release(dev))
		device_remove_file(dev, &dev_attr_oisEnable);
}
