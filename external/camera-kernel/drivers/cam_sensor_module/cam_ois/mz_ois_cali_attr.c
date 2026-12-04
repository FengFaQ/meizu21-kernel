// SPDX-License-Identifier: GPL-2.0-only
/*
 * "cali" sysfs attribute (M2461 OIS, cell-index 0, real CCI path).
 *
 * Registration/ownership follows the compiled batch pattern in
 * ../02/src/cold07-cci-attr/mz_ois_enable_cci_attr.c: record the device only
 * after device_create_file() succeeds, and remove only a recorded device on
 * unbind.  A node created by someone else is never removed.
 *
 * show() resolves the controller from the device, revalidates it under
 * ctrl->ois_mutex (drvdata unchanged and CCI_MASTER still in use), then calls
 * the recovered stock ois_cali_show body mz_ois_cali_status_read().
 *
 * store() accepts only a first byte of '1', performs the same validation and
 * lock, then runs the stock order: global reset, DW9784 gyro offset readback,
 * and the calibration-status write-back transaction.  A failure of that last
 * transaction publishes -15 in the shared result and fails the write.  Every
 * path releases ois_mutex.
 */
#include <linux/compiler.h>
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

#include "mz_ois_cali_status_read.h"
#include "mz_ois_kernel_control.h"
#include "mz_ois_reset_kernel.h"
#include "mz_dw9784_gyro_run.h"
#include "mz_ois_cali_transaction.h"
#include "mz_ois_cali_attr.h"

/*
 * The audited stock attribute does not carry the create-failure line
 * immediate and this lane does not re-derive it.  Use 0 so the callsite name
 * plus the event text identify the branch.
 */
#define MZ_OIS_CALI_ATTR_LINE_EVENT	0

/*
 * Ownership record for the one attribute this layer creates.  bind records
 * the device only after device_create_file() succeeds, and unbind removes
 * only a recorded device.
 */
#define MZ_OIS_CALI_ATTR_SLOTS	8
static DEFINE_SPINLOCK(mz_ois_cali_attr_lock);
static struct device *mz_ois_cali_attr_dev[MZ_OIS_CALI_ATTR_SLOTS];

static bool mz_ois_cali_attr_claim(struct device *dev)
{
	unsigned long flags;
	int i;

	spin_lock_irqsave(&mz_ois_cali_attr_lock, flags);
	for (i = 0; i < MZ_OIS_CALI_ATTR_SLOTS; i++) {
		if (mz_ois_cali_attr_dev[i] == dev) {
			spin_unlock_irqrestore(&mz_ois_cali_attr_lock, flags);
			return true;
		}
	}
	for (i = 0; i < MZ_OIS_CALI_ATTR_SLOTS; i++) {
		if (!mz_ois_cali_attr_dev[i]) {
			mz_ois_cali_attr_dev[i] = dev;
			spin_unlock_irqrestore(&mz_ois_cali_attr_lock, flags);
			return true;
		}
	}
	spin_unlock_irqrestore(&mz_ois_cali_attr_lock, flags);
	return false;
}

static bool mz_ois_cali_attr_release(struct device *dev)
{
	unsigned long flags;
	int i;

	spin_lock_irqsave(&mz_ois_cali_attr_lock, flags);
	for (i = 0; i < MZ_OIS_CALI_ATTR_SLOTS; i++) {
		if (mz_ois_cali_attr_dev[i] == dev) {
			mz_ois_cali_attr_dev[i] = NULL;
			spin_unlock_irqrestore(&mz_ois_cali_attr_lock, flags);
			return true;
		}
	}
	spin_unlock_irqrestore(&mz_ois_cali_attr_lock, flags);
	return false;
}

static ssize_t mz_ois_cali_attr_show(struct device *dev,
				     struct device_attribute *attr,
				     char *buf);
static ssize_t mz_ois_cali_attr_store(struct device *dev,
				      struct device_attribute *attr,
				      const char *buf, size_t count);

/* Stock meizu_ois_device_attrs entry: name "cali", mode 0664. */
static DEVICE_ATTR(cali, MZ_OIS_CALI_ATTR_MODE,
		   mz_ois_cali_attr_show, mz_ois_cali_attr_store);

static ssize_t mz_ois_cali_attr_show(struct device *dev,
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
		return -EINVAL;

	mutex_lock(&o_ctrl->ois_mutex);

	/* Recheck both the device binding and the real CCI path under lock. */
	if (dev_get_drvdata(dev) != o_ctrl ||
	    o_ctrl->io_master_info.master_type != CCI_MASTER) {
		mutex_unlock(&o_ctrl->ois_mutex);
		return -EINVAL;
	}

	/* The recovered helper takes no lock; serialization is ours. */
	rc = mz_ois_cali_status_read(o_ctrl, buf);

	mutex_unlock(&o_ctrl->ois_mutex);
	return rc;
}

static ssize_t mz_ois_cali_attr_store(struct device *dev,
				      struct device_attribute *attr,
				      const char *buf, size_t count)
{
	struct cam_ois_ctrl_t *o_ctrl;
	int gyro_rc;
	int rc;

	(void)attr;

	/* Stock checks buf[0]; keep an explicit count guard as well. */
	if (!buf || !count || buf[0] != '1')
		return -EINVAL;

	o_ctrl = dev ? dev_get_drvdata(dev) : NULL;
	if (IS_ERR_OR_NULL(o_ctrl))
		return -EINVAL;

	mutex_lock(&o_ctrl->ois_mutex);

	if (dev_get_drvdata(dev) != o_ctrl ||
	    o_ctrl->io_master_info.master_type != CCI_MASTER) {
		mutex_unlock(&o_ctrl->ois_mutex);
		return -EINVAL;
	}

	/* Stock order: reset, gyro offset calibration, status write-back. */
	mz_ois_kernel_global_reset(o_ctrl);
	gyro_rc = mz_dw9784_gyro_run(o_ctrl);
	rc = mz_ois_cali_status_write(gyro_rc);

	if (rc) {
		/* Stock store's status-write failure result. */
		WRITE_ONCE(mz_ois_cali_exec_result, -15);
		mutex_unlock(&o_ctrl->ois_mutex);
		return -EINVAL;
	}

	mutex_unlock(&o_ctrl->ois_mutex);
	return count;
}

int mz_ois_cali_attr_bind(struct device *dev,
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

	rc = device_create_file(dev, &dev_attr_cali);
	if (rc) {
		cam_print_log(CAM_PRINT_BOTH, CAM_OIS, CAM_TYPE_ERR,
			      "mz_ois_cali_attr_bind",
			      MZ_OIS_CALI_ATTR_LINE_EVENT,
			      "device_create_file(cali) failed %d", rc);
		return rc;
	}

	if (!mz_ois_cali_attr_claim(dev)) {
		/* No ownership slot: undo our own creation. */
		device_remove_file(dev, &dev_attr_cali);
		return -ENOSPC;
	}

	return 0;
}

/*
 * Called at the top of cam_ois_component_unbind(), outside the platform
 * free path and without ois_mutex, so device_remove_file() can drain
 * still-active callbacks.  A node created by someone else is never removed.
 */
void mz_ois_cali_attr_unbind(struct device *dev)
{
	if (!dev)
		return;

	if (mz_ois_cali_attr_release(dev))
		device_remove_file(dev, &dev_attr_cali);
}
