/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * I54-06 kernel-side implementation of the stock "cali_data" sysfs node.
 *
 * Behaviour comes from the already-audited host model, not a new
 * disassembly:
 *   src/cold03/ois_cali_data_replay.c/.h
 * Registration/ownership follows 02/src/cold07/mz_ois_kernel_xy.c and the
 * real 02 kernel headers (cam_ois_dev.h, cam_debug_util.h), so this layer is
 * injected next to the 02/xy layers with no shared table and no new exported
 * symbol.
 *
 * Fixed behaviour kept from the stock/host model:
 *   show:  read the 4-byte signed eeprom_result and emit exactly "%d\n".
 *          The stock debug branch only logs two s16 gyro offsets; those
 *          globals also have no recovered writer and do not affect the
 *          returned text, so it is deliberately omitted here.
 *   store: the stock body parses "%d\n", logs the input, and unconditionally
 *          returns -EINVAL.  The parsed value is unused and no cache is
 *          written; this implementation returns -EINVAL directly and never
 *          treats buf as a format string.
 *   cache: eeprom_result is a TU-private s32 initialized to the stock .data
 *          initial value -1 and read once through READ_ONCE by the typed
 *          getter.  The stock image has no write relocation for the object,
 *          so no writer is added here either.
 *
 * No calibration, no device/I2C access, no runtime symbol lookup, no
 * EXPORT_SYMBOL.
 */
#include <linux/compiler.h>
#include <linux/device.h>
#include <linux/err.h>
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/spinlock.h>
#include <linux/sysfs.h>
#include <linux/types.h>

#include "cam_ois_dev.h"

/* Real camera header: cam_print_log prototype and CAM_PRINT_BOTH/CAM_OIS. */
#include "cam_debug_util.h"
#include "mz_ois_kernel_cali_data.h"

/*
 * The audited host model does not carry the stock cam_print_log line
 * immediate for the bind site and this lane does not re-derive it.  Use 0 so
 * the callsite name plus the event text identify the branch.
 */
#define MZ_OIS_CALI_DATA_LINE_EVENT	0

/*
 * Ownership record for the one attribute this layer creates.  Separate from
 * the 02/xy tables: the layers must coexist without sharing state.  bind
 * records the device only after device_create_file() succeeds, and unbind
 * removes only a recorded device.
 */
#define MZ_OIS_CALI_DATA_ATTR_SLOTS	8
static DEFINE_SPINLOCK(mz_ois_cali_data_attr_lock);
static struct device *mz_ois_cali_data_attr_dev[MZ_OIS_CALI_DATA_ATTR_SLOTS];

static bool mz_ois_cali_data_attr_claim(struct device *dev)
{
	unsigned long flags;
	int i;

	spin_lock_irqsave(&mz_ois_cali_data_attr_lock, flags);
	for (i = 0; i < MZ_OIS_CALI_DATA_ATTR_SLOTS; i++) {
		if (mz_ois_cali_data_attr_dev[i] == dev) {
			spin_unlock_irqrestore(&mz_ois_cali_data_attr_lock,
					       flags);
			return true;
		}
	}
	for (i = 0; i < MZ_OIS_CALI_DATA_ATTR_SLOTS; i++) {
		if (!mz_ois_cali_data_attr_dev[i]) {
			mz_ois_cali_data_attr_dev[i] = dev;
			spin_unlock_irqrestore(&mz_ois_cali_data_attr_lock,
					       flags);
			return true;
		}
	}
	spin_unlock_irqrestore(&mz_ois_cali_data_attr_lock, flags);
	return false;
}

static bool mz_ois_cali_data_attr_release(struct device *dev)
{
	unsigned long flags;
	int i;

	spin_lock_irqsave(&mz_ois_cali_data_attr_lock, flags);
	for (i = 0; i < MZ_OIS_CALI_DATA_ATTR_SLOTS; i++) {
		if (mz_ois_cali_data_attr_dev[i] == dev) {
			mz_ois_cali_data_attr_dev[i] = NULL;
			spin_unlock_irqrestore(&mz_ois_cali_data_attr_lock,
					       flags);
			return true;
		}
	}
	spin_unlock_irqrestore(&mz_ois_cali_data_attr_lock, flags);
	return false;
}

/*
 * Source-owned backing object for the stock 4-byte signed "eeprom_result".
 * The pinned initial value -1 is the stock camera.ko .data byte pattern
 * ffffffff; in the bounded image that object has one direct access (the ldr
 * at 0x1624ec in ois_cali_data_show) and no write relocation or exporter.
 * Install no writer: a synthetic publisher would misrepresent the stock
 * behaviour, and the node must keep reading this private object.
 */
static s32 mz_ois_eeprom_result = -1;

s32 mz_ois_cali_data_get_eeprom_result(void)
{
	return READ_ONCE(mz_ois_eeprom_result);
}

/* Stock meizu_ois_device_attrs entry @ .data+0x7f8f0: 0664. */
static DEVICE_ATTR(cali_data, MZ_OIS_CALI_DATA_ATTR_MODE,
		   mz_ois_cali_data_show, mz_ois_cali_data_store);

ssize_t mz_ois_cali_data_show(struct device *dev,
			      struct device_attribute *attr, char *buf)
{
	s32 result;

	(void)dev;
	(void)attr;

	if (!buf)
		return -EINVAL;

	/*
	 * Stock reads the 4-byte object without a lock.  Keep the same access
	 * shape: one typed getter call, no controller/I2C state, no
	 * calibration trigger.
	 */
	result = mz_ois_cali_data_get_eeprom_result();

	/* sysfs_emit bounds the write to the sysfs PAGE_SIZE buffer. */
	return sysfs_emit(buf, MZ_OIS_CALI_DATA_FORMAT, (int)result);
}

/*
 * Stock placeholder: sscanf("%d\n") into an unused stack int, log the
 * literal input, return -EINVAL.  The parse has no effect, so it is omitted;
 * the fixed -EINVAL is preserved and buf is never used as a format string.
 * No cache is written and no calibration is started.
 */
ssize_t mz_ois_cali_data_store(struct device *dev,
			       struct device_attribute *attr,
			       const char *buf, size_t count)
{
	(void)dev;
	(void)attr;
	(void)buf;
	(void)count;

	return -EINVAL;
}

int mz_ois_cali_data_connect_bind(struct device *dev,
				  struct cam_ois_ctrl_t *o_ctrl,
				  u32 selector)
{
	int rc;

	if (!dev || !o_ctrl)
		return -EINVAL;

	/* Refuse to publish an attribute whose drvdata is not this device's. */
	if (dev_get_drvdata(dev) != o_ctrl)
		return -EINVAL;

	/* Same stock filter as 02/xy: publish only when low16(selector) == 0. */
	if ((selector & 0xffffU) != 0)
		return 0;

	rc = device_create_file(dev, &dev_attr_cali_data);
	if (rc) {
		cam_print_log(CAM_PRINT_BOTH, CAM_OIS, CAM_TYPE_ERR,
			      "mz_ois_cali_data_connect_bind",
			      MZ_OIS_CALI_DATA_LINE_EVENT,
			      "device_create_file(cali_data) failed %d", rc);
		return rc;
	}

	if (!mz_ois_cali_data_attr_claim(dev)) {
		/* No ownership slot: undo our own creation. */
		device_remove_file(dev, &dev_attr_cali_data);
		return -ENOSPC;
	}

	return 0;
}

/*
 * Called at the top of cam_ois_component_unbind().  device_remove_file()
 * drains still-active callbacks; no lock is taken here because a callback
 * may hold one.  A node created by someone else is never removed.
 */
void mz_ois_cali_data_connect_unbind(struct device *dev)
{
	if (!dev)
		return;

	if (mz_ois_cali_data_attr_release(dev))
		device_remove_file(dev, &dev_attr_cali_data);
}
