// SPDX-License-Identifier: GPL-2.0-only
/*
 * Read-only "reg_data" sysfs attribute for the DW9784 OIS controller.
 *
 * See mz_ois_reg_data_attr.h for the stock provenance and the caller
 * contract.  This translation unit only wires an attribute descriptor to a
 * driver-supplied read callback and to the verified pure formatter; it holds
 * no controller type, no bus details and no register writes.
 */

#include <linux/device.h>
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/mm.h>
#include <linux/mutex.h>
#include <linux/sysfs.h>
#include <linux/types.h>

#include "mz_ois_reg_data_format.h"

#include "mz_ois_reg_data_attr.h"

/* Stock show stages exactly these four labels, in this order. */
static const u32 mz_ois_reg_data_order[MZ_OIS_REG_DATA_COUNT] = {
	0x7000u, 0x7001u, 0x7110u, 0x7140u,
};

static ssize_t mz_ois_reg_data_show(struct device *dev,
				    struct device_attribute *attr,
				    char *buf)
{
	struct mz_ois_reg_data_attr *entry;
	struct mz_ois_reg_data_observation samples[MZ_OIS_REG_DATA_COUNT];
	const struct mz_ois_reg_data_ops *ops;
	void *context;
	int rc;
	int i;

	if (!dev || !attr || !buf)
		return -EINVAL;

	entry = container_of(attr, struct mz_ois_reg_data_attr, attr);

	/* Unbound/never-initialised descriptor: do not touch the lock. */
	if (!entry->owner)
		return -ENODEV;

	mutex_lock(&entry->lock);

	/* Revalidate after locking: unbind clears these under the same lock. */
	if (!entry->bound || entry->owner != dev || !entry->ops ||
	    !entry->ops->read) {
		mutex_unlock(&entry->lock);
		return -ENODEV;
	}

	ops = entry->ops;
	context = entry->context;

	for (i = 0; i < MZ_OIS_REG_DATA_COUNT; i++) {
		u32 value = 0;
		int read_rc;

		read_rc = ops->read(context, mz_ois_reg_data_order[i],
				    &value);

		samples[i].label = mz_ois_reg_data_order[i];
		samples[i].read_result = read_rc;
		samples[i].value = (read_rc < 0) ? 0u : value;
		/* Stock read length is 2, so the second value stays zero. */
		samples[i].second_value = 0u;
	}

	rc = mz_ois_reg_data_format_report(buf, PAGE_SIZE, samples,
					   MZ_OIS_REG_DATA_COUNT);

	mutex_unlock(&entry->lock);
	return rc;
}

int mz_ois_reg_data_attr_bind(struct mz_ois_reg_data_attr *entry,
			      struct device *dev,
			      const struct mz_ois_reg_data_ops *ops,
			      void *context)
{
	int rc;

	if (!entry || !dev || !ops || !ops->read)
		return -EINVAL;

	if (entry->bound)
		return -EBUSY;

	mutex_init(&entry->lock);

	entry->attr.attr.name = MZ_OIS_REG_DATA_ATTR_NAME;
	entry->attr.attr.mode = MZ_OIS_REG_DATA_ATTR_MODE;
	entry->attr.show = mz_ois_reg_data_show;
	entry->attr.store = NULL;
	sysfs_attr_init(&entry->attr.attr);

	entry->ops = ops;
	entry->context = context;
	entry->owner = dev;
	entry->bound = true;

	rc = device_create_file(dev, &entry->attr);
	if (rc) {
		entry->ops = NULL;
		entry->context = NULL;
		entry->owner = NULL;
		entry->bound = false;
	}

	return rc;
}

void mz_ois_reg_data_attr_unbind(struct mz_ois_reg_data_attr *entry)
{
	if (!entry)
		return;

	/* Never bound, already unbound, or a failed bind: nothing to drain. */
	if (!entry->owner)
		return;

	/*
	 * device_remove_file() waits for active show() calls to return.  It is
	 * called without the descriptor lock, because a running show() may
	 * hold it; the drain is what makes the clear below safe.
	 */
	device_remove_file(entry->owner, &entry->attr);

	mutex_lock(&entry->lock);
	entry->bound = false;
	entry->owner = NULL;
	entry->ops = NULL;
	entry->context = NULL;
	mutex_unlock(&entry->lock);
}
