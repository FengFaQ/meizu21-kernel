// SPDX-License-Identifier: GPL-2.0-only
/*
 * "ois_angle" sysfs attribute (M2461 OIS, cell-index 0, real CCI path).
 *
 * Registration/ownership follows the compiled batch pattern in
 * ../07/src/cold07-cali-attr/mz_ois_cali_attr.c: record the device only
 * after device_create_file() succeeds, and remove only a recorded device on
 * unbind.  A node created by someone else is never removed.
 *
 * show() is the stock literal-only callback and does no device I/O.
 *
 * store() resolves the controller from drvdata, revalidates it under
 * ctrl->ois_mutex (drvdata unchanged and CCI_MASTER still in use), then runs
 * the recovered stock ois_angle_store body mz_ois_angle_store().
 */
#include <linux/device.h>
#include <linux/err.h>
#include <linux/errno.h>
#include <linux/mutex.h>
#include <linux/spinlock.h>
#include <linux/sysfs.h>
#include <linux/types.h>

#include "cam_ois_dev.h"

#include "mz_ois_angle.h"
#include "mz_ois_angle_attr.h"

/*
 * Ownership record for the one attribute this layer creates.  bind records
 * the device only after device_create_file() succeeds, and unbind removes
 * only a recorded device.
 */
#define MZ_OIS_ANGLE_ATTR_SLOTS	8
static DEFINE_SPINLOCK(mz_ois_angle_attr_lock);
static struct device *mz_ois_angle_attr_dev[MZ_OIS_ANGLE_ATTR_SLOTS];

static bool mz_ois_angle_attr_claim(struct device *dev)
{
	unsigned long flags;
	int i;

	spin_lock_irqsave(&mz_ois_angle_attr_lock, flags);
	for (i = 0; i < MZ_OIS_ANGLE_ATTR_SLOTS; i++) {
		if (mz_ois_angle_attr_dev[i] == dev) {
			spin_unlock_irqrestore(&mz_ois_angle_attr_lock, flags);
			return true;
		}
	}
	for (i = 0; i < MZ_OIS_ANGLE_ATTR_SLOTS; i++) {
		if (!mz_ois_angle_attr_dev[i]) {
			mz_ois_angle_attr_dev[i] = dev;
			spin_unlock_irqrestore(&mz_ois_angle_attr_lock, flags);
			return true;
		}
	}
	spin_unlock_irqrestore(&mz_ois_angle_attr_lock, flags);
	return false;
}

static bool mz_ois_angle_attr_release(struct device *dev)
{
	unsigned long flags;
	int i;

	spin_lock_irqsave(&mz_ois_angle_attr_lock, flags);
	for (i = 0; i < MZ_OIS_ANGLE_ATTR_SLOTS; i++) {
		if (mz_ois_angle_attr_dev[i] == dev) {
			mz_ois_angle_attr_dev[i] = NULL;
			spin_unlock_irqrestore(&mz_ois_angle_attr_lock, flags);
			return true;
		}
	}
	spin_unlock_irqrestore(&mz_ois_angle_attr_lock, flags);
	return false;
}

static ssize_t mz_ois_angle_attr_show(struct device *dev,
				      struct device_attribute *attr,
				      char *buf);
static ssize_t mz_ois_angle_attr_store(struct device *dev,
				       struct device_attribute *attr,
				       const char *buf, size_t count);

/* Stock meizu_ois_device_attrs entry: name "ois_angle", mode 0664. */
static DEVICE_ATTR(ois_angle, MZ_OIS_ANGLE_ATTR_MODE,
		   mz_ois_angle_attr_show, mz_ois_angle_attr_store);

static ssize_t mz_ois_angle_attr_show(struct device *dev,
				      struct device_attribute *attr,
				      char *buf)
{
	(void)dev;
	(void)attr;

	/* Stock show: literal "adj_angle 0~2 \n", no device, no I/O. */
	return mz_ois_angle_show(buf);
}

static ssize_t mz_ois_angle_attr_store(struct device *dev,
				       struct device_attribute *attr,
				       const char *buf, size_t count)
{
	struct cam_ois_ctrl_t *o_ctrl;
	ssize_t rc;

	(void)attr;

	if (!dev || !buf)
		return -EINVAL;

	o_ctrl = dev_get_drvdata(dev);
	if (IS_ERR_OR_NULL(o_ctrl))
		return -EINVAL;

	mutex_lock(&o_ctrl->ois_mutex);

	/* Recheck both the device binding and the real CCI path under lock. */
	if (dev_get_drvdata(dev) != o_ctrl ||
	    o_ctrl->io_master_info.master_type != CCI_MASTER) {
		mutex_unlock(&o_ctrl->ois_mutex);
		return -EINVAL;
	}

	/* The recovered helper takes no lock; serialization is ours. */
	rc = mz_ois_angle_store(o_ctrl, buf, count);

	mutex_unlock(&o_ctrl->ois_mutex);
	return rc;
}

void mz_ois_angle_attr_bind(struct device *dev, unsigned int selector)
{
	struct cam_ois_ctrl_t *o_ctrl;
	int rc;

	if (!dev)
		return;

	o_ctrl = dev_get_drvdata(dev);
	if (IS_ERR_OR_NULL(o_ctrl))
		return;

	/* DT cell-index 0 only, matching the stock create selector test. */
	if ((selector & 0xffffU) != 0)
		return;

	/* This attribute belongs to the CCI path; the actual master decides. */
	if (o_ctrl->io_master_info.master_type != CCI_MASTER)
		return;

	rc = device_create_file(dev, &dev_attr_ois_angle);
	if (rc)
		return;

	if (!mz_ois_angle_attr_claim(dev)) {
		/* No ownership slot: undo our own creation. */
		device_remove_file(dev, &dev_attr_ois_angle);
		return;
	}
}

/*
 * Called at the top of cam_ois_component_unbind(), outside the platform
 * free path and without ois_mutex, so device_remove_file() can drain
 * still-active callbacks.  A node created by someone else is never removed.
 */
void mz_ois_angle_attr_unbind(struct device *dev)
{
	if (!dev)
		return;

	if (mz_ois_angle_attr_release(dev))
		device_remove_file(dev, &dev_attr_ois_angle);
}
