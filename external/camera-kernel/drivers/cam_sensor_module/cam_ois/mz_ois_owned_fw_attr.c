// SPDX-License-Identifier: GPL-2.0-only
/*
 * I54 cold07: owned "fw_upgrade" attribute descriptor.
 *
 * This TU defines the embedded descriptor, its two sysfs callbacks, and the
 * bind/unbind helpers.  Init and bind never run on their own: this file has
 * no call site, so the current tree creates no attribute file.  Registration
 * and removal happen only in the explicit bind/unbind entries, which the
 * component caller serializes against each other.
 *
 * show() recovers the descriptor with container_of(), resolves the per-device
 * controller from drvdata, takes ctrl->ois_mutex, revalidates that drvdata
 * still points at the same controller, and then calls the already verified
 * mz_dw9784_fw_response() with this descriptor's ops table.  store() is fixed
 * to zero and starts no background work.
 *
 * Caller contract:
 *  - @entry is zero-filled before init/bind and stays valid until unbind
 *    has returned;
 *  - @entry->ops and the controller stay valid over the same interval;
 *  - the component caller serializes bind and unbind against each other;
 *  - the owner installs drvdata before sysfs can invoke show();
 *  - show/store may meet unbind after device_create_file() published the
 *    attribute; unbind itself waits for active access through
 *    device_remove_file(), holds no ctrl->ois_mutex, and only after it
 *    returns may the component shut down or release the controller;
 *  - there is no separate pre-unbind drain step.
 *
 * No lock is taken outside ctrl->ois_mutex, nothing is probed, no hardware
 * access is added beyond the callee, and no symbol is exported.
 */
#include <linux/device.h>
#include <linux/err.h>
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/mutex.h>
#include <linux/sysfs.h>
#include <linux/types.h>

#include "cam_ois_dev.h"

#include "mz_dw9784_fw_response.h"
#include "mz_dw9784_upgrade_exec.h"

#include "mz_ois_owned_fw_attr.h"

static ssize_t mz_ois_owned_fw_attr_show(struct device *dev,
					 struct device_attribute *attr,
					 char *buf)
{
	struct mz_ois_owned_fw_attr *entry;
	struct cam_ois_ctrl_t *ctrl;
	ssize_t rc;

	if (!dev || !attr || !buf)
		return -EINVAL;

	entry = container_of(attr, struct mz_ois_owned_fw_attr, attr);
	if (entry->owner != dev)
		return -ENODEV;
	if (!entry->ops)
		return -EINVAL;

	ctrl = dev_get_drvdata(dev);
	if (IS_ERR_OR_NULL(ctrl))
		return -ENODEV;

	mutex_lock(&ctrl->ois_mutex);

	/* The owner may have re-bound or cleared drvdata before we locked. */
	if (dev_get_drvdata(dev) != ctrl) {
		mutex_unlock(&ctrl->ois_mutex);
		return -ENODEV;
	}

	/* The callee takes no lock and may sleep; serialization is ours. */
	rc = mz_dw9784_fw_response(ctrl, entry->ops, buf);

	mutex_unlock(&ctrl->ois_mutex);
	return rc;
}

static ssize_t mz_ois_owned_fw_attr_store(struct device *dev,
					  struct device_attribute *attr,
					  const char *buf, size_t count)
{
	(void)dev;
	(void)attr;
	(void)buf;
	(void)count;

	/* Fixed acknowledge; starts no transfer and no background work. */
	return 0;
}

int mz_ois_owned_fw_attr_init(struct mz_ois_owned_fw_attr *entry,
			      const struct mz_dw9784_upgrade_ops *ops)
{
	if (!entry || !ops ||
	    !ops->prepare || !ops->program || !ops->verify ||
	    !ops->restore || !ops->recover_failed_attempt)
		return -EINVAL;

	entry->attr.attr.name = "fw_upgrade";
	entry->attr.attr.mode = 0664;
	entry->attr.show = mz_ois_owned_fw_attr_show;
	entry->attr.store = mz_ois_owned_fw_attr_store;
	entry->ops = ops;

	sysfs_attr_init(&entry->attr.attr);

	return 0;
}

int mz_ois_owned_fw_attr_bind(struct mz_ois_owned_fw_attr *entry,
			      struct device *dev,
			      const struct mz_dw9784_upgrade_ops *ops)
{
	struct cam_ois_ctrl_t *ctrl;
	int rc;

	if (!entry || !dev)
		return -EINVAL;

	ctrl = dev_get_drvdata(dev);
	if (IS_ERR_OR_NULL(ctrl))
		return -ENODEV;

	if (entry->owner)
		return -EBUSY;

	rc = mz_ois_owned_fw_attr_init(entry, ops);
	if (rc)
		return rc;

	entry->owner = dev;

	rc = device_create_file(dev, &entry->attr);
	if (rc) {
		/* Drop only our record; leave unrelated attributes alone. */
		entry->owner = NULL;
		entry->ops = NULL;
	}

	return rc;
}

void mz_ois_owned_fw_attr_unbind(struct mz_ois_owned_fw_attr *entry)
{
	if (!entry || !entry->owner)
		return;

	device_remove_file(entry->owner, &entry->attr);

	/* Dropping the record before removal returned could race show(). */
	entry->owner = NULL;
	entry->ops = NULL;
}
