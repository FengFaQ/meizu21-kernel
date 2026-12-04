/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Read-only "reg_data" sysfs attribute for the DW9784 OIS controller.
 *
 * Stock provenance (read-only camera.ko bf00cb6a..., 6,201,496 B):
 *   meizu_ois_device_attrs[8], .data+0x7f9b0, name "reg_data", mode 0664,
 *   show .text+0x1602a8.  The stock show reads four WORD registers in a
 *   fixed order (0x7000, 0x7001, 0x7110, 0x7140) and formats one line per
 *   register through sprintf().
 *
 * This layer owns only the sysfs surface and the safety rules.  The actual
 * bus transaction is supplied by the driver through mz_ois_reg_data_ops, so
 * the same descriptor works for CCI, I2C and for the host unit test:
 *
 *   ops->read(context, reg, &value)  ->  0 on success, negative errno on
 *                                        failure; called with the descriptor
 *                                        lock held, in process context.
 *
 * Formatting is delegated to the already verified pure formatter
 * mz_ois_reg_data_format_report() (lane 07), which reproduces the stock
 * success/failure text and continues after an individual read failure.
 *
 * Safety rules added on top of stock:
 *  - mode 0444: the stock 0664 store path is intentionally not reproduced;
 *    this node is a read-only diagnostic.
 *  - every sysfs callback validates dev/attr/buf and the descriptor state.
 *  - a descriptor-local mutex serialises the four reads and the unbind
 *    transition.  Stock took no lock at all; this is a deliberate, strictly
 *    safer choice that also keeps the four reads of one show together.
 *  - unbind removes the file with device_remove_file(), which drains active
 *    callbacks, and only then clears ops/context/owner under the lock.  A
 *    show that loses the race returns -ENODEV without calling ops->read.
 *
 * No EXPORT_SYMBOL; the symbols stay inside camera.ko.
 */
#ifndef _MZ_OIS_REG_DATA_ATTR_H_
#define _MZ_OIS_REG_DATA_ATTR_H_

#include <linux/device.h>
#include <linux/mutex.h>
#include <linux/types.h>

/* Stock meizu_ois_device_attrs entry at .data+0x7f9b0, narrowed to 0444. */
#define MZ_OIS_REG_DATA_ATTR_NAME	"reg_data"
#define MZ_OIS_REG_DATA_ATTR_MODE	0444

/* Fixed stock show order: 0x7000, 0x7001, 0x7110, 0x7140. */
#define MZ_OIS_REG_DATA_COUNT		4

/*
 * Driver-supplied hardware read callback.
 *
 * @read: run one WORD read of @reg into @value.  Must not sleep any longer
 *        than the underlying bus read, must not take the descriptor lock
 *        (it is already held), and must return 0 or a negative errno.
 */
struct mz_ois_reg_data_ops {
	int (*read)(void *context, u32 reg, u32 *value);
};

/*
 * Caller-owned descriptor.  Zero-fill before the first bind.
 *
 * The position of @attr inside this struct is not constrained: show()
 * recovers the container with container_of().
 */
struct mz_ois_reg_data_attr {
	struct device_attribute attr;
	struct mutex lock;		/* serialises reads and unbind */
	const struct mz_ois_reg_data_ops *ops;
	void *context;			/* opaque driver/controller pointer */
	struct device *owner;		/* device the file is registered on */
	bool bound;
};

/*
 * Publish "reg_data" on @dev, mode 0444, using @ops with @context.
 *
 * Returns 0, -EINVAL for a NULL @entry/@dev/@ops or a missing @ops->read,
 * -EBUSY when @entry is already bound, or the device_create_file() error.
 * On creation failure the descriptor is rolled back to unbound and no
 * unrelated attribute is touched.  The component caller serialises bind and
 * unbind against each other.
 */
int mz_ois_reg_data_attr_bind(struct mz_ois_reg_data_attr *entry,
			      struct device *dev,
			      const struct mz_ois_reg_data_ops *ops,
			      void *context);

/*
 * Remove "reg_data" from its owner and clear the descriptor.
 *
 * NULL-safe and idempotent.  device_remove_file() drains active callbacks;
 * only after it returns are @ops/@context/@owner cleared, under the lock.
 * The caller must not free the controller/context before this returns.
 */
void mz_ois_reg_data_attr_unbind(struct mz_ois_reg_data_attr *entry);

#endif /* _MZ_OIS_REG_DATA_ATTR_H_ */
