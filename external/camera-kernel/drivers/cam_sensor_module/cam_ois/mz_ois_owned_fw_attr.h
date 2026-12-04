/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * I54 cold07: owned "fw_upgrade" attribute descriptor (definition only).
 *
 * This header defines an embedded struct device_attribute, the operations
 * table pointer used at show time, and the owning device recorded at bind
 * time.  The bind/unbind helpers below are the only code that creates and
 * removes the sysfs file, and neither has a call site in the current tree.
 * Init still only constructs the descriptor.
 *
 * Caller contract:
 *  - @entry is caller-owned storage and must be zero-filled before init or
 *    bind;
 *  - @ops and the controller reachable from the owning device must remain
 *    valid until unbind has returned;
 *  - the component caller serializes bind and unbind against each other;
 *  - show/store may meet unbind after device_create_file() has published
 *    the attribute; unbind itself waits for active access through
 *    device_remove_file(), holds no ctrl->ois_mutex, and only after it
 *    returns may the component shut down or release the controller;
 *  - there is no separate pre-unbind drain step.
 *
 * No EXPORT_SYMBOL; the symbol stays inside camera.ko.
 */
#ifndef _MZ_OIS_OWNED_FW_ATTR_H_
#define _MZ_OIS_OWNED_FW_ATTR_H_

#include <linux/device.h>

struct mz_dw9784_upgrade_ops;

/*
 * Embedded descriptor.  show() recovers this container from the attribute
 * pointer passed by sysfs with container_of(), so the position of @attr
 * inside this struct is not constrained.
 */
struct mz_ois_owned_fw_attr {
	struct device_attribute attr;
	const struct mz_dw9784_upgrade_ops *ops;
	struct device *owner;	/* device the attribute is registered on */
};

/*
 * Initialize @entry as the owned "fw_upgrade" attribute, mode 0664, backed by
 * @ops.  The store callback accepts any input and reports zero; the show
 * callback resolves the controller from the device and runs the normal
 * firmware response path under ctrl->ois_mutex.
 *
 * Returns 0 on success, or -EINVAL when @entry or @ops is NULL or when any of
 * ops->prepare/program/verify/restore/recover_failed_attempt is NULL.  Does
 * not create the file, does not record an owner, and does not allocate.
 */
int mz_ois_owned_fw_attr_init(struct mz_ois_owned_fw_attr *entry,
			      const struct mz_dw9784_upgrade_ops *ops);

/*
 * Bind @entry to @dev: reject a NULL @entry/@dev or a @dev whose drvdata is
 * NULL or an ERR_PTR, reject an already bound @entry with -EBUSY, run
 * mz_ois_owned_fw_attr_init() with @ops, record @dev as owner, then call
 * device_create_file() for the embedded attribute.
 *
 * Returns the -EINVAL/-ENODEV/-EBUSY error above, the init error, or the
 * device_create_file() error.  When creation fails owner and ops are cleared
 * again; existing unrelated attributes are not touched.  Allocates nothing.
 * The component caller serializes bind and unbind against each other;
 * show/store may run as soon as device_create_file() publishes the file.
 */
int mz_ois_owned_fw_attr_bind(struct mz_ois_owned_fw_attr *entry,
			      struct device *dev,
			      const struct mz_dw9784_upgrade_ops *ops);

/*
 * Remove the embedded attribute from its owning device and only after
 * device_remove_file() has returned clear owner and ops.  No-op when @entry
 * is NULL or not bound.  device_remove_file() itself waits for active
 * show/store access; unbind holds no ctrl->ois_mutex, and only after it
 * returns may the component shut down or release the controller.  There is
 * no separate pre-unbind drain step.
 */
void mz_ois_owned_fw_attr_unbind(struct mz_ois_owned_fw_attr *entry);

#endif /* _MZ_OIS_OWNED_FW_ATTR_H_ */
