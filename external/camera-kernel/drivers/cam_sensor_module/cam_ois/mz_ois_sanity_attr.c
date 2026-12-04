// SPDX-License-Identifier: GPL-2.0-only
/*
 * "sanity" sysfs attribute (M2461 OIS, cell-index 0, real CCI path).
 *
 * Registration/ownership follows the sibling ois_angle layer in
 * ../01/src/cold07-ois-angle-attr/mz_ois_angle_attr.c: record the device
 * only after device_create_file() succeeds, and remove only a recorded
 * device on unbind.  A node created by someone else is never removed.
 *
 * Both callbacks resolve the controller from drvdata and revalidate it under
 * ctrl->ois_mutex (drvdata unchanged and CCI_MASTER still in use), because
 * unbind drains through device_remove_file() and the controller may already
 * be going away.
 *
 * The settings object is module-lifetime state shared by the two callbacks:
 * store() updates it through mz_ois_sanity_parse(), show() hands it to
 * mz_ois_sanity_show_core().  Serialization is ois_mutex; this layer
 * performs no device I/O of its own.
 */
#include <linux/device.h>
#include <linux/err.h>
#include <linux/errno.h>
#include <linux/mutex.h>
#include <linux/spinlock.h>
#include <linux/sysfs.h>
#include <linux/types.h>

#include "cam_ois_dev.h"

#include "mz_ois_sanity_parse.h"
#include "mz_ois_sanity_show_core.h"
#include "mz_ois_sanity_attr.h"

/*
 * OEM factory defaults for the three persistent fields.  Seeded once, for
 * the module lifetime, and updated in place by store(); the OEM globals
 * behave the same way across the life of a loaded camera.ko.
 */
static struct mz_ois_sanity_settings mz_ois_sanity_attr_settings =
	MZ_OIS_SANITY_DEFAULTS;

/*
 * Ownership record for the one attribute this layer creates.  bind records
 * the device only after device_create_file() succeeds, and unbind removes
 * only a recorded device.
 */
#define MZ_OIS_SANITY_ATTR_SLOTS	8
static DEFINE_SPINLOCK(mz_ois_sanity_attr_lock);
static struct device *mz_ois_sanity_attr_dev[MZ_OIS_SANITY_ATTR_SLOTS];

static bool mz_ois_sanity_attr_claim(struct device *dev)
{
	unsigned long flags;
	int i;

	spin_lock_irqsave(&mz_ois_sanity_attr_lock, flags);
	for (i = 0; i < MZ_OIS_SANITY_ATTR_SLOTS; i++) {
		if (mz_ois_sanity_attr_dev[i] == dev) {
			spin_unlock_irqrestore(&mz_ois_sanity_attr_lock, flags);
			return true;
		}
	}
	for (i = 0; i < MZ_OIS_SANITY_ATTR_SLOTS; i++) {
		if (!mz_ois_sanity_attr_dev[i]) {
			mz_ois_sanity_attr_dev[i] = dev;
			spin_unlock_irqrestore(&mz_ois_sanity_attr_lock, flags);
			return true;
		}
	}
	spin_unlock_irqrestore(&mz_ois_sanity_attr_lock, flags);
	return false;
}

static bool mz_ois_sanity_attr_release(struct device *dev)
{
	unsigned long flags;
	int i;

	spin_lock_irqsave(&mz_ois_sanity_attr_lock, flags);
	for (i = 0; i < MZ_OIS_SANITY_ATTR_SLOTS; i++) {
		if (mz_ois_sanity_attr_dev[i] == dev) {
			mz_ois_sanity_attr_dev[i] = NULL;
			spin_unlock_irqrestore(&mz_ois_sanity_attr_lock, flags);
			return true;
		}
	}
	spin_unlock_irqrestore(&mz_ois_sanity_attr_lock, flags);
	return false;
}

static ssize_t mz_ois_sanity_attr_show(struct device *dev,
				       struct device_attribute *attr,
				       char *buf);
static ssize_t mz_ois_sanity_attr_store(struct device *dev,
					struct device_attribute *attr,
					const char *buf, size_t count);

/* Stock meizu_ois_device_attrs entry: name "sanity", mode 0664. */
static DEVICE_ATTR(sanity, MZ_OIS_SANITY_ATTR_MODE,
		   mz_ois_sanity_attr_show, mz_ois_sanity_attr_store);

static ssize_t mz_ois_sanity_attr_show(struct device *dev,
				       struct device_attribute *attr,
				       char *buf)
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

	/* The show core owns all device I/O and takes the shared settings. */
	rc = mz_ois_sanity_show_core(o_ctrl, &mz_ois_sanity_attr_settings, buf);

	mutex_unlock(&o_ctrl->ois_mutex);
	return rc;
}

static ssize_t mz_ois_sanity_attr_store(struct device *dev,
					struct device_attribute *attr,
					const char *buf, size_t count)
{
	struct cam_ois_ctrl_t *o_ctrl;
	size_t parsed;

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

	/* Update the shared state; the parser returns the byte count. */
	parsed = mz_ois_sanity_parse(&mz_ois_sanity_attr_settings, buf, count);

	mutex_unlock(&o_ctrl->ois_mutex);
	return (ssize_t)parsed;
}

void mz_ois_sanity_attr_bind(struct device *dev, unsigned int selector)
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

	rc = device_create_file(dev, &dev_attr_sanity);
	if (rc)
		return;

	if (!mz_ois_sanity_attr_claim(dev)) {
		/* No ownership slot: undo our own creation. */
		device_remove_file(dev, &dev_attr_sanity);
		return;
	}
}

/*
 * Called at the top of cam_ois_component_unbind(), outside the platform
 * free path and without ois_mutex, so device_remove_file() can drain
 * still-active callbacks.  A node created by someone else is never removed.
 */
void mz_ois_sanity_attr_unbind(struct device *dev)
{
	if (!dev)
		return;

	if (mz_ois_sanity_attr_release(dev))
		device_remove_file(dev, &dev_attr_sanity);
}
