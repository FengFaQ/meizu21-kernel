/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Isolated kernel-side adaptation candidate for the recovered GLOBAL
 * DW9784 OIS on/reset sequences, connected to the real cam_ois platform
 * component bind/unbind.
 *
 * This file is NOT production code.  It is compiled into camera.ko by a
 * build-time injection (candidate + 0001-connect-ois-enable.patch) after the
 * source-identity gate:
 * - no EXPORT_SYMBOL and no new external symbol;
 * - only the semantically proved stock "ois_enable" attribute is added;
 * - no sanity/cali/xy/oisEnable/reg_data attribute, no global self-test;
 * - uses the real public cam_ois_dev.h type and cam_sensor_io.h write/read;
 * - restores the GLOBAL camera_i2c_write_bytes helper's allocation, failure
 *   logging, kfree and negative-write logging locally;
 * - restores the GLOBAL on/reset trailing cam_print_log calls;
 * - keeps the stock call order, WORD/WORD width, size=1 and ignored helper
 *   return values.
 *
 * Stock evidence (read-only camera.ko bf00cb6a...):
 *   GLOBAL dw9784_ois_on    @ 0x15f320 (2 writes, 2 delays, 1 log)
 *   GLOBAL dw9784_ois_reset @ 0x15f14c (3 writes, 26 delays, 1 log)
 *   GLOBAL camera_i2c_write_bytes @ 0x15f040
 *   meizu_ois_enable_show   @ 0x1625dc (0xd000 read, status/value output)
 *   meizu_ois_enable_store  @ 0x162748 (0xd000 write, reset, 4 writes)
 *   dev_attr "ois_enable" mode 0664 from meizu_ois_device_attrs entry 3
 * The LOCAL dw9784_ois_reset @ 0x163f18 is a different path and is not used.
 */

#include <linux/delay.h>
#include <linux/device.h>
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/mm.h>
#include <linux/mutex.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/stddef.h>
#include <linux/sysfs.h>
#include <linux/types.h>

#include "cam_ois_dev.h"

/* Real camera header: cam_print_log prototype and CAM_PRINT_BOTH/CAM_OIS. */
#include "cam_debug_util.h"
#include "mz_ois_kernel_control.h"

_Static_assert(offsetof(struct cam_ois_ctrl_t, io_master_info) == 0xcb8,
	       "stock io_master_info offset mismatch");
_Static_assert(offsetof(struct cam_ois_ctrl_t, cam_ois_state) == 0xf84,
	       "stock cam_ois_state offset mismatch");
/*
 * Stock cam_ois_component_bind passes [x19+0x64] to meizu_create_ois_dev()
 * (04 lifecycle v2, 0x16190c/0x161968; 02 binding-flow names the field
 * index).  The real struct layout proves that named source:
 * soc_info @0x50 + cam_hw_soc_info.index @0x14 == 0x64.
 */
_Static_assert(offsetof(struct cam_ois_ctrl_t, soc_info) +
	       offsetof(struct cam_hw_soc_info, index) == 0x64,
	       "stock soc_info.index offset mismatch");

#define MZ_DW9784_DELAY_STEP		0x00418958UL
#define MZ_DW9784_RESET_FIRST_DELAY	0x01062560UL
#define MZ_DW9784_RESET_SETTLE_STEPS	25U

#define MZ_DW9784_REG_ENABLE		0xd000U
#define MZ_DW9784_REG_ON_7012		0x7012U
#define MZ_DW9784_REG_ON_7011		0x7011U
#define MZ_DW9784_REG_RESET_D002	0xd002U
#define MZ_DW9784_REG_RESET_D001	0xd001U
#define MZ_DW9784_REG_RESET_EBF1	0xebf1U
#define MZ_DW9784_RESET_EBF1_VALUE	0x56faU

#define MZ_OIS_STORE_LINE_STATE		714
#define MZ_OIS_STORE_LINE_INVALID	709
#define MZ_OIS_STORE_LINE_ALLOC		744
#define MZ_OIS_STORE_LINE_WRITE		756
#define MZ_OIS_STORE_LINE_ON		158
#define MZ_OIS_SHOW_LINE_FAIL		672
#define MZ_OIS_SHOW_LINE_OK		676

/*
 * Stock owns one module-wide "ois_enable_status" (GLOBAL 4-byte object).  The
 * status is shared while the controller itself is per device and is always
 * resolved through dev_get_drvdata(dev).  Keep the same split; the accesses
 * are READ_ONCE/WRITE_ONCE here.
 */
static int mz_ois_enable_status;

/*
 * Ownership record for the one attribute this layer creates.  bind records
 * the device only after device_create_file() succeeds; unbind removes the
 * file only when it finds that record.  A skipped selector, a failed create
 * (-EEXIST from an owner that published the same name, -ENOMEM, ...) or a
 * full table therefore never leads to deleting a node this layer did not
 * create.  The table is tiny: the stock low16==0 filter admits at most one
 * OIS device per socket, and MAX_CAMERAS bounds the rest.
 */
#define MZ_OIS_ATTR_SLOTS 8
static DEFINE_SPINLOCK(mz_ois_attr_lock);
static struct device *mz_ois_attr_dev[MZ_OIS_ATTR_SLOTS];

static bool mz_ois_attr_claim(struct device *dev)
{
	unsigned long flags;
	int i;

	spin_lock_irqsave(&mz_ois_attr_lock, flags);
	for (i = 0; i < MZ_OIS_ATTR_SLOTS; i++) {
		if (mz_ois_attr_dev[i] == dev) {
			spin_unlock_irqrestore(&mz_ois_attr_lock, flags);
			return true;
		}
	}
	for (i = 0; i < MZ_OIS_ATTR_SLOTS; i++) {
		if (!mz_ois_attr_dev[i]) {
			mz_ois_attr_dev[i] = dev;
			spin_unlock_irqrestore(&mz_ois_attr_lock, flags);
			return true;
		}
	}
	spin_unlock_irqrestore(&mz_ois_attr_lock, flags);
	return false;
}

static bool mz_ois_attr_release(struct device *dev)
{
	unsigned long flags;
	int i;

	spin_lock_irqsave(&mz_ois_attr_lock, flags);
	for (i = 0; i < MZ_OIS_ATTR_SLOTS; i++) {
		if (mz_ois_attr_dev[i] == dev) {
			mz_ois_attr_dev[i] = NULL;
			spin_unlock_irqrestore(&mz_ois_attr_lock, flags);
			return true;
		}
	}
	spin_unlock_irqrestore(&mz_ois_attr_lock, flags);
	return false;
}

static ssize_t mz_ois_enable_show(struct device *dev,
				  struct device_attribute *attr, char *buf);
static ssize_t mz_ois_enable_store(struct device *dev,
				   struct device_attribute *attr,
				   const char *buf, size_t count);

/* Stock meizu_ois_device_attrs[3]: name "ois_enable", mode 0664. */
static DEVICE_ATTR(ois_enable, 0664, mz_ois_enable_show, mz_ois_enable_store);

/*
 * Local equivalent of the stock GLOBAL camera_i2c_write_bytes helper.
 * Stock: __kmalloc(size * sizeof(struct cam_sensor_i2c_reg_array),
 *                  GFP_KERNEL | __GFP_ZERO)
 * It fills one WORD/WORD entry, calls camera_io_dev_write(), logs a negative
 * return with line 0x79, then kfree()s.  Allocation failure logs line 0x6d
 * and returns -ENOMEM (-0xc).  The caller ignores the return value.
 */
noinline int mz_camera_i2c_write_bytes(struct cam_ois_ctrl_t *o_ctrl,
				     u32 addr_type, u32 data_type,
				     u32 reg_addr, u32 reg_data, u32 size)
{
	struct cam_sensor_i2c_reg_array *i2c_array;
	struct cam_sensor_i2c_reg_setting setting = { 0 };
	int rc;

	i2c_array = __kmalloc(size * sizeof(*i2c_array),
			      GFP_KERNEL | __GFP_ZERO);
	if (!i2c_array) {
		cam_print_log(CAM_PRINT_BOTH, CAM_OIS, CAM_TYPE_ERR,
			      "camera_i2c_write_bytes", 0x6d,
			      "Failed in allocating i2c_array");
		return -ENOMEM;
	}

	i2c_array[0].reg_addr = reg_addr;
	i2c_array[0].reg_data = reg_data;
	i2c_array[0].delay = 0;
	i2c_array[0].data_mask = 0;

	setting.reg_setting = i2c_array;
	setting.size = size;
	setting.addr_type = addr_type;
	setting.data_type = data_type;
	setting.delay = 0;
	setting.read_buff = NULL;
	setting.read_buff_len = 0;

	rc = camera_io_dev_write(&o_ctrl->io_master_info, &setting);
	if (rc < 0)
		cam_print_log(CAM_PRINT_BOTH, CAM_OIS, CAM_TYPE_ERR,
			      "camera_i2c_write_bytes", 0x79,
			      "camera_io_dev_write failed %d", rc);

	kfree(i2c_array);
	return rc;
}

static void mz_dw9784_write_word(struct cam_ois_ctrl_t *o_ctrl,
				 u32 reg, u32 value)
{
	(void)mz_camera_i2c_write_bytes(o_ctrl,
					CAMERA_SENSOR_I2C_TYPE_WORD,
					CAMERA_SENSOR_I2C_TYPE_WORD,
					reg, value, 1U);
}

void mz_ois_kernel_global_on(struct cam_ois_ctrl_t *o_ctrl)
{
	mz_dw9784_write_word(o_ctrl, MZ_DW9784_REG_ON_7012, 1U);
	__const_udelay(MZ_DW9784_DELAY_STEP);

	mz_dw9784_write_word(o_ctrl, MZ_DW9784_REG_ON_7011, 0U);
	__const_udelay(MZ_DW9784_DELAY_STEP);

	cam_print_log(CAM_PRINT_BOTH, CAM_OIS, CAM_TYPE_ERR,
		      "dw9784_ois_on", 0x9e, "[dw9784_ois_on] finish");
}

void mz_ois_kernel_global_reset(struct cam_ois_ctrl_t *o_ctrl)
{
	unsigned int i;

	mz_dw9784_write_word(o_ctrl, MZ_DW9784_REG_RESET_D002, 1U);
	__const_udelay(MZ_DW9784_RESET_FIRST_DELAY);

	mz_dw9784_write_word(o_ctrl, MZ_DW9784_REG_RESET_D001, 1U);
	for (i = 0; i < MZ_DW9784_RESET_SETTLE_STEPS; i++)
		__const_udelay(MZ_DW9784_DELAY_STEP);

	mz_dw9784_write_word(o_ctrl, MZ_DW9784_REG_RESET_EBF1,
			     MZ_DW9784_RESET_EBF1_VALUE);

	cam_print_log(CAM_PRINT_BOTH, CAM_OIS, CAM_TYPE_ERR,
		      "dw9784_ois_reset", 0x90, "[dw9784_ois_reset] finish");
}

/*
 * Stock meizu_ois_enable_show @0x1625dc:
 *   ctrl = dev_get_drvdata(dev); val = 0;
 *   rc = camera_io_dev_read(&ctrl->io_master_info, 0xD000, &val,
 *                           WORD, WORD, 1);
 *   rc < 0: log line 0x2a0 and copy the fixed 24-byte failure text;
 *   rc >= 0: log line 0x2a4 "read reg:0x%x = 0x%x \n".
 *   Then 0 -> status 0 + store status; 0xffff -> status 1 + store status;
 *   other -> current status.  Append "%d\n" and
 *   "read . reg_val:0x%x.\n" with sprintf.
 *
 * The stock version has no NULL drvdata check (it would use 0xcb8 as an
 * address) and uses unbounded sprintf.  This version refuses a NULL controller
 * and bounds every append with scnprintf() to the sysfs PAGE_SIZE buffer.
 * This is the deliberate non-replication of the stock release race.
 */
static ssize_t mz_ois_enable_show(struct device *dev,
				  struct device_attribute *attr, char *buf)
{
	struct cam_ois_ctrl_t *o_ctrl;
	u32 val = 0;
	int status;
	int rc;
	size_t len = 0;

	if (!dev || !buf)
		return -EINVAL;

	o_ctrl = dev_get_drvdata(dev);
	if (!o_ctrl)
		return -ENODEV;

	mutex_lock(&o_ctrl->ois_mutex);
	if (dev_get_drvdata(dev) != o_ctrl) {
		mutex_unlock(&o_ctrl->ois_mutex);
		return -ENODEV;
	}

	rc = camera_io_dev_read(&o_ctrl->io_master_info,
				MZ_DW9784_REG_ENABLE, &val,
				CAMERA_SENSOR_I2C_TYPE_WORD,
				CAMERA_SENSOR_I2C_TYPE_WORD, 1);
	if (rc < 0) {
		cam_print_log(CAM_PRINT_BOTH, CAM_OIS, CAM_TYPE_ERR,
			      "meizu_ois_enable_show", MZ_OIS_SHOW_LINE_FAIL,
			      "read reg:0x%x fail. return:%d.\n",
			      MZ_DW9784_REG_ENABLE, rc);
		len = scnprintf(buf, PAGE_SIZE, "%s",
				"read reg:0xD000 fail.:.\n");
	} else {
		cam_print_log(CAM_PRINT_BOTH, CAM_OIS, CAM_TYPE_ERR,
			      "meizu_ois_enable_show", MZ_OIS_SHOW_LINE_OK,
			      "read reg:0x%x = 0x%x \n",
			      MZ_DW9784_REG_ENABLE, val);
	}

	if (val == 0) {
		status = 0;
		WRITE_ONCE(mz_ois_enable_status, status);
	} else if (val == 0xffff) {
		status = 1;
		WRITE_ONCE(mz_ois_enable_status, status);
	} else {
		status = READ_ONCE(mz_ois_enable_status);
	}

	mutex_unlock(&o_ctrl->ois_mutex);

	if (len < PAGE_SIZE)
		len += scnprintf(buf + len, PAGE_SIZE - len, "%d\n", status);
	if (len < PAGE_SIZE)
		len += scnprintf(buf + len, PAGE_SIZE - len,
				 "read . reg_val:0x%x.\n", val);
	return len;
}

/*
 * Stock meizu_ois_enable_store @0x162748:
 *   (void)sscanf(buf, "%d\n", &input);
 *   ctrl = dev_get_drvdata(dev); NULL -> log 0x2c5, return -EINVAL;
 *   state != CAM_OIS_START -> log 0x2ca but continue;
 *   input == 0: one WORD/WORD 0xD000=0 write via camera_io_dev_write,
 *               log 0x2f4 on failure, status 0, kfree;
 *   input != 0: camera_i2c_write_bytes(0xD000, 1, size 1), status 1,
 *               GLOBAL dw9784_ois_reset, then 0x7012=1 / 0x7011=1 /
 *               0x7012=1 / 0x7011=0 with 0x418958 delays, log 0x9e;
 *   status = (input != 0); status store; _printk.
 *
 * This version additionally holds the per-controller ois_mutex across the
 * controller access and the state read; the vendor accessors run unlocked.
 * That serializes store/show and the final shared status write against
 * cam_ois_shutdown (which takes the same mutex in unbind).
 */
static ssize_t mz_ois_enable_store(struct device *dev,
				   struct device_attribute *attr,
				   const char *buf, size_t count)
{
	struct cam_ois_ctrl_t *o_ctrl;
	int input = 0;
	int status;
	int rc;

	if (!dev || !buf)
		return -EINVAL;

	/* Stock order: sscanf precedes the drvdata load and state read. */
	(void)sscanf(buf, "%d\n", &input);

	o_ctrl = dev_get_drvdata(dev);
	if (!o_ctrl) {
		cam_print_log(CAM_PRINT_BOTH, CAM_OIS, CAM_TYPE_ERR,
			      "meizu_ois_enable_store",
			      MZ_OIS_STORE_LINE_INVALID, "Invalid Args");
		return -EINVAL;
	}

	mutex_lock(&o_ctrl->ois_mutex);
	if (dev_get_drvdata(dev) != o_ctrl) {
		mutex_unlock(&o_ctrl->ois_mutex);
		return -ENODEV;
	}

	/* State read is part of the controller access and runs under the lock. */
	if (o_ctrl->cam_ois_state != CAM_OIS_START)
		cam_print_log(CAM_PRINT_BOTH, CAM_OIS, CAM_TYPE_ERR,
			      "meizu_ois_enable_store",
			      MZ_OIS_STORE_LINE_STATE,
			      "ois state %d is err!", o_ctrl->cam_ois_state);

	if (input == 0) {
		struct cam_sensor_i2c_reg_array *reg_array;
		struct cam_sensor_i2c_reg_setting setting = { 0 };

		reg_array = __kmalloc(sizeof(*reg_array),
				      GFP_KERNEL | __GFP_ZERO);
		if (!reg_array) {
			cam_print_log(CAM_PRINT_BOTH, CAM_OIS, CAM_TYPE_ERR,
				      "meizu_ois_enable_store",
				      MZ_OIS_STORE_LINE_ALLOC,
				      "Failed in allocating i2c_array");
			mutex_unlock(&o_ctrl->ois_mutex);
			return -ENOMEM;
		}

		reg_array[0].reg_addr = MZ_DW9784_REG_ENABLE;
		reg_array[0].reg_data = 0;
		reg_array[0].delay = 0;
		reg_array[0].data_mask = 0;

		setting.reg_setting = reg_array;
		setting.size = 1;
		setting.addr_type = CAMERA_SENSOR_I2C_TYPE_WORD;
		setting.data_type = CAMERA_SENSOR_I2C_TYPE_WORD;
		setting.delay = 0;
		setting.read_buff = NULL;
		setting.read_buff_len = 0;

		rc = camera_io_dev_write(&o_ctrl->io_master_info, &setting);
		if (rc < 0)
			cam_print_log(CAM_PRINT_BOTH, CAM_OIS, CAM_TYPE_ERR,
				      "meizu_ois_enable_store",
				      MZ_OIS_STORE_LINE_WRITE,
				      "OIS init0_setting failed %d", rc);

		WRITE_ONCE(mz_ois_enable_status, 0);
		kfree(reg_array);
	} else {
		(void)mz_camera_i2c_write_bytes(o_ctrl,
						CAMERA_SENSOR_I2C_TYPE_WORD,
						CAMERA_SENSOR_I2C_TYPE_WORD,
						MZ_DW9784_REG_ENABLE, 1U, 1U);
		WRITE_ONCE(mz_ois_enable_status, 1);

		mz_ois_kernel_global_reset(o_ctrl);

		mz_dw9784_write_word(o_ctrl, MZ_DW9784_REG_ON_7012, 1U);
		__const_udelay(MZ_DW9784_DELAY_STEP);
		mz_dw9784_write_word(o_ctrl, MZ_DW9784_REG_ON_7011, 1U);
		__const_udelay(MZ_DW9784_DELAY_STEP);
		mz_dw9784_write_word(o_ctrl, MZ_DW9784_REG_ON_7012, 1U);
		__const_udelay(MZ_DW9784_DELAY_STEP);
		mz_dw9784_write_word(o_ctrl, MZ_DW9784_REG_ON_7011, 0U);
		__const_udelay(MZ_DW9784_DELAY_STEP);

		cam_print_log(CAM_PRINT_BOTH, CAM_OIS, CAM_TYPE_ERR,
			      "dw9784_ois_on", MZ_OIS_STORE_LINE_ON,
			      "[dw9784_ois_on] finish");
	}

	status = (input != 0);
	WRITE_ONCE(mz_ois_enable_status, status);

	mutex_unlock(&o_ctrl->ois_mutex);

	printk(KERN_ALERT "input enable is %d, set ois_enable_status to %d\n",
	       input, status);
	return count;
}

/*
 * Called from the real cam_ois_component_bind() after
 * platform_set_drvdata(pdev, o_ctrl), with the same selector the stock bind
 * passes to meizu_create_ois_dev(): o_ctrl->soc_info.index at [x19+0x64].
 *
 * The stock create path only publishes its attributes when the low 16 bits
 * of that selector are zero (04 lifecycle v2: ands w19, w1, #0xffff).  This
 * hook applies the same filter.  Creation is best-effort: it returns the
 * error for logging, but the caller keeps bind/init success and never
 * unwinds because this optional attribute failed.
 */
int mz_ois_kernel_connect_bind(struct device *dev,
			       struct cam_ois_ctrl_t *o_ctrl,
			       u32 selector)
{
	int rc;

	if (!dev || !o_ctrl)
		return -EINVAL;

	/* Refuse to publish an attribute whose drvdata is not this device's. */
	if (dev_get_drvdata(dev) != o_ctrl)
		return -EINVAL;

	if ((selector & 0xffffU) != 0)
		return 0;

	rc = device_create_file(dev, &dev_attr_ois_enable);
	if (rc) {
		cam_print_log(CAM_PRINT_BOTH, CAM_OIS, CAM_TYPE_ERR,
			      "mz_ois_kernel_connect_bind", 0,
			      "device_create_file(ois_enable) failed %d", rc);
		return rc;
	}

	if (!mz_ois_attr_claim(dev)) {
		/* No ownership slot: undo our own creation rather than leave an
		 * untracked node behind.
		 */
		device_remove_file(dev, &dev_attr_ois_enable);
		return -ENOSPC;
	}

	return 0;
}

/*
 * Called at the top of the real cam_ois_component_unbind(), before the vendor
 * cam_ois_shutdown()/kfree() sequence.  Order:
 *   1. forget the ownership record (only if this layer created the file);
 *   2. device_remove_file(): kernfs deactivates the attribute and drains any
 *      still-active show/store, so no callback can start or remain running;
 *   3. return, without taking ois_mutex and without touching drvdata.
 *
 * The drain must not hold ois_mutex: a callback may itself be waiting for it.
 * The vendor unbind takes the mutex and clears platform drvdata at its own
 * later step, after cam_ois_shutdown(); this layer must not pre-empt that.
 * A file created by someone else (or a selector that skipped creation) is
 * never removed here.
 */
void mz_ois_kernel_connect_unbind(struct device *dev)
{
	if (!dev)
		return;

	if (mz_ois_attr_release(dev))
		device_remove_file(dev, &dev_attr_ois_enable);
}
