// SPDX-License-Identifier: GPL-2.0
/*
 * cirrus-cali.c -- Smart PA calibration file
 *
 * Copyright 2023 Cirrus Logic, Inc.
 *
 * Reconstructed from the stock cirrus_cali_dlkm.ko (no Meizu source drop).
 */

#include <linux/atomic.h>
#include <linux/device.h>
#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/uaccess.h>

/* ioctl set; compat accepts 0xc00461db..0xc00461e0 and adds 0x40000 */
#define CRUS_SP_IOCTL_NOP1	0xc00861db
#define CRUS_SP_IOCTL_NOP2	0xc00861dc
#define CRUS_SP_IOCTL_NOP3	0xc00861dd
#define CRUS_SP_IOCTL_CAL_SET	0xc00861de
#define CRUS_SP_IOCTL_CAL_GET	0xc00861df
#define CRUS_SP_IOCTL_CAL_SYNC	0xc00861e0

#define CRUS_SP_COMPAT_BASE	0xc00461db
#define CRUS_SP_COMPAT_NR	6
#define CRUS_SP_COMPAT_SHIFT	0x40000
#define CRUS_SP_CAL_COUNT	6
#define CRUS_SP_SLOT_SIZE	256

struct crus_sp_ioctl_param {
	u32 size;
	u32 reserved[2];
	int len;
	void __user *buf;
};

/* Private control block; only init_check/cal/use_buffer are referenced. */
struct crus_sp_ctrl {
	u64 reserved0;
	u32 reserved1, reserved2, reserved3, reserved4;
	u16 reserved5;
	u8 init_check, reserved6;
	u32 reserved7;
	u32 reserved8[6];
	u32 reserved14;
	u32 reserved15[25];
	int cal[CRUS_SP_CAL_COUNT];
	void *use_buffer;
};

static struct crus_sp_ctrl this_ctrl = {
	.reserved1 = 0x10027053,
	.reserved4 = 3,
	.reserved7 = 0x100,
	.reserved8 = { 0, 0, 0, 0, 0, 0x1c },
	.reserved14 = 2,
	.cal = { 1, 18732, 18731, 1, 18732, 18731 },
};

static atomic_t crus_sp_misc_usage_count;
static long crus_sp_shared_ioctl(unsigned int cmd, unsigned long arg);
extern int private_slot_rw_speaker(int write, void *buffer, size_t len);

static long crus_sp_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	pr_info("%s\n", __func__);
	return crus_sp_shared_ioctl(cmd, arg);
}

static long crus_sp_compat_ioctl(struct file *file, unsigned int cmd,
				 unsigned long arg)
{
	pr_info("%s\n", __func__);
	if (cmd - CRUS_SP_COMPAT_BASE >= CRUS_SP_COMPAT_NR) {
		pr_err("%s: Invalid IOCTL, command = %d!\n", __func__, cmd);
		return -EINVAL;
	}
	return crus_sp_shared_ioctl(cmd + CRUS_SP_COMPAT_SHIFT, (unsigned int)arg);
}

static int crus_sp_open(struct inode *inode, struct file *file)
{
	atomic_inc(&crus_sp_misc_usage_count);
	return 0;
}

static int crus_sp_release(struct inode *inode, struct file *file)
{
	atomic_dec(&crus_sp_misc_usage_count);
	return 0;
}

static long crus_sp_shared_ioctl(unsigned int cmd, unsigned long arg)
{
	struct crus_sp_ioctl_param param;
	unsigned int size;
	int cal[CRUS_SP_CAL_COUNT];
	char tmp[CRUS_SP_SLOT_SIZE];
	void *buf;
	long ret;
	int len;
	int rc;

	pr_info("%s\n", __func__);
	if (copy_from_user(&size, (void __user *)arg, sizeof(size))) {
		pr_err("%s: copy_from_user (size) failed\n", __func__);
		return -EFAULT;
	}
	if (copy_from_user(&param, (void __user *)arg, size)) {
		pr_err("%s: copy_from_user (struct) failed\n", __func__);
		return -EFAULT;
	}
	len = param.len;
	buf = kzalloc(len, GFP_KERNEL);
	ret = len;
	switch (cmd) {
	case CRUS_SP_IOCTL_NOP1:
	case CRUS_SP_IOCTL_NOP2:
	case CRUS_SP_IOCTL_NOP3:
		ret = 0;
		break;
	case CRUS_SP_IOCTL_CAL_SET:
		if (copy_from_user(buf, param.buf, len)) {
			pr_err("%s: copy_from_user failed\n", __func__);
			ret = -EFAULT;
			break;
		}
		memcpy(&this_ctrl.cal, buf, len);
		ret = 0;
		break;
	case CRUS_SP_IOCTL_CAL_GET:
		private_slot_rw_speaker(0, tmp, sizeof(tmp));
		sscanf(tmp, "%d %d %d %d %d %d", &cal[0], &cal[1], &cal[2],
		       &cal[3], &cal[4], &cal[5]);
		rc = copy_to_user(param.buf, cal, len);
		if (rc) {
			pr_err("%s: copy_to_user failed (%d)\n", __func__, rc);
			ret = -EFAULT;
		} else {
			pr_info("%s: Success to read: (%s)\n", __func__, tmp);
		}
		break;
	case CRUS_SP_IOCTL_CAL_SYNC:
		if (copy_from_user(buf, param.buf, len)) {
			pr_err("%s: copy_from_user failed\n", __func__);
			ret = -EFAULT;
			break;
		}
		memcpy(cal, buf, len);
		memcpy(&this_ctrl.cal, buf, len);
		pr_info("cs35l45 %s:[%d %d %d %d %d %d]\n", __func__,
			cal[0], cal[1], cal[2], cal[3], cal[4], cal[5]);
		memset(tmp, 0, sizeof(tmp));
		private_slot_rw_speaker(1, tmp, sizeof(tmp));
		snprintf(tmp, sizeof(tmp), "%d %d %d %d %d %d",
			 cal[0], cal[1], cal[2], cal[3], cal[4], cal[5]);
		private_slot_rw_speaker(1, tmp, sizeof(tmp));
		memset(tmp, 0, sizeof(tmp));
		private_slot_rw_speaker(0, tmp, sizeof(tmp));
		pr_info("%s: Success to write: (%s)\n", __func__, tmp);
		ret = 0;
		break;
	default:
		pr_err("%s: Invalid IOCTL, command = %d!\n", __func__, cmd);
		ret = -EINVAL;
		break;
	}

	kfree(buf);
	return ret;
}

static ssize_t resistance_show(struct device *dev,
			       struct device_attribute *attr, char *buf)
{
	char tmp[128];

	private_slot_rw_speaker(0, tmp, sizeof(tmp));
	return sprintf(buf, "private slot: [%s]; L/R resistance: [%d %d]\n",
		       tmp, this_ctrl.cal[2] * 10000 / 13983744,
		       this_ctrl.cal[5] * 10000 / 13983744);
}

static ssize_t calibration_data_show(struct device *dev,
				     struct device_attribute *attr, char *buf)
{
	char tmp[128];

	private_slot_rw_speaker(0, tmp, sizeof(tmp));
	return sprintf(buf,
		       "private slot: [%s]; this_ctrl.cal: [%d %d %d %d %d %d]\n",
		       tmp, this_ctrl.cal[0], this_ctrl.cal[1], this_ctrl.cal[2],
		       this_ctrl.cal[3], this_ctrl.cal[4], this_ctrl.cal[5]);
}

static ssize_t calibration_data_store(struct device *dev,
				      struct device_attribute *attr,
				      const char *buf, size_t count)
{
	char tmp[128];

	pr_info("cs35l45 %s:buf=%s,size=%d\n", __func__, buf, count);
	sscanf(buf, "%d %d %d %d %d %d", &this_ctrl.cal[0], &this_ctrl.cal[1],
	       &this_ctrl.cal[2], &this_ctrl.cal[3], &this_ctrl.cal[4],
	       &this_ctrl.cal[5]);
	memset(tmp, 0, sizeof(tmp));
	private_slot_rw_speaker(1, tmp, sizeof(tmp));
	memcpy(tmp, buf, sizeof(tmp));
	private_slot_rw_speaker(1, tmp, sizeof(tmp));
	pr_info("private slot: [%s]; this_ctrl.cal: [%d %d %d %d %d %d]\n",
		tmp, this_ctrl.cal[0], this_ctrl.cal[1], this_ctrl.cal[2],
		this_ctrl.cal[3], this_ctrl.cal[4], this_ctrl.cal[5]);
	return count;
}

static DEVICE_ATTR_RO(resistance);
static DEVICE_ATTR_RW(calibration_data);

static struct attribute *crus_sp_attrs[] = {
	&dev_attr_resistance.attr,
	&dev_attr_calibration_data.attr,
	NULL,
};

static const struct attribute_group crus_sp_group = {
	.attrs = crus_sp_attrs,
};

static const struct attribute_group *crus_sp_groups[] = {
	&crus_sp_group,
	NULL,
};

static const struct file_operations crus_sp_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = crus_sp_ioctl,
	.compat_ioctl = crus_sp_compat_ioctl,
	.open = crus_sp_open,
	.release = crus_sp_release,
};

struct miscdevice crus_sp_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "cirrus_cali",
	.fops = &crus_sp_fops,
};

static int __init msm_crus_sp_init(void)
{
	int ret;

	pr_info("CRUS_SP_INIT: initializing misc device\n");
	if (this_ctrl.init_check) {
		pr_err("%s: init_check is %d, return", __func__, 1);
		return -1;
	}

	ret = misc_register(&crus_sp_misc);
	if (ret < 0) {
		pr_err("%s:misc_register fail,ret=%d\n", __func__, ret);
		return ret;
	}

	ret = sysfs_create_groups(&crus_sp_misc.this_device->kobj, crus_sp_groups);
	if (ret) {
		pr_err("%s:sysfs_create_groups fail,ret=%d\n", __func__, ret);
		goto err_misc;
	}

	this_ctrl.use_buffer = kzalloc(1024, GFP_KERNEL);
	if (!this_ctrl.use_buffer) {
		pr_err("%s: use_buffer:allocate memory failed\n", __func__);
		sysfs_remove_groups(&crus_sp_misc.this_device->kobj, crus_sp_groups);
		ret = -ENOMEM;
		goto err_misc;
	}

	this_ctrl.init_check = 1;
	atomic_set(&crus_sp_misc_usage_count, 0);
	return 0;

err_misc:
	misc_deregister(&crus_sp_misc);
	return ret;
}

static void __exit msm_crus_sp_exit(void)
{
	if (!this_ctrl.init_check) {
		pr_err("%s: init_check is %d, return", __func__, 0);
		return;
	}

	sysfs_remove_groups(&crus_sp_misc.this_device->kobj, crus_sp_groups);
	misc_deregister(&crus_sp_misc);
	if (this_ctrl.use_buffer) {
		kfree(this_ctrl.use_buffer);
		this_ctrl.use_buffer = NULL;
	}
	this_ctrl.init_check = 0;
}

module_init(msm_crus_sp_init);
module_exit(msm_crus_sp_exit);

MODULE_DESCRIPTION("Smart PA calibration file");
MODULE_LICENSE("GPL v2");
