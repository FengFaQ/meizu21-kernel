// SPDX-License-Identifier: GPL-2.0-only
/*
 * Meizu thermal DCVS cooling driver (mz_thermal_dcvs)
 *
 * Reconstruction of the ROM vendor_ramdisk module mz_thermal_dcvs.ko
 * (Meizu 21 / M2461 / SM8650 / 6.1.25).  Facts used (see
 * 07-verify/REBUILD-mz_thermal_dcvs.md):
 *
 *  - split module BTF gives struct thermal_dcvs_cdev (24 B: unsigned long
 *    dcvs_lvl @0, bool dcvs_enabled @8, struct thermal_cooling_device *cdev @16)
 *    and int mz_thermal_dcvs_freq_boost(u32 *ib, u32 *ab);
 *  - one export: mz_thermal_dcvs_freq_boost (plain __ksymtab, CRC 0x8a6e5ad5);
 *  - imports sysctl_sched_boost from sched-walt.ko (modinfo depends=sched-walt);
 *  - cooling device is registered with thermal_of_cooling_device_register(NULL,
 *    "thermal-dcvs", dcvs_cdev, &dcvs_cdev_ops) from a delayed work queued on
 *    system_wq with delay 0;
 *  - "=====thermal dcvs dump=====\n" (28 chars) is a stack buffer initializer.
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/slab.h>
#include <linux/types.h>
#include <linux/workqueue.h>
#include <linux/thermal.h>
#include <linux/proc_fs.h>
#include <linux/uaccess.h>
#include <linux/of.h>

extern unsigned int sysctl_sched_boost;

struct thermal_dcvs_cdev {
	unsigned long dcvs_lvl;
	bool dcvs_enabled;
	struct thermal_cooling_device *cdev;
};

static struct thermal_dcvs_cdev *dcvs_cdev;
static struct delayed_work init_work;
static struct proc_dir_entry *d_thermal_dcvs;
static struct proc_dir_entry *proc_dcvs_node;
static struct proc_dir_entry *proc_dcvs_dump_node;
static int output_en;

static void cb_thermal_dcvs_init_work(struct work_struct *work);
static int dcvs_cdev_get_max_state(struct thermal_cooling_device *cdev,
				   unsigned long *max_state);
static int dcvs_cdev_get_state(struct thermal_cooling_device *cdev,
			       unsigned long *state);
static int dcvs_cdev_set_state(struct thermal_cooling_device *cdev,
			       unsigned long state);
static ssize_t proc_thermal_dcvs_enabled_read(struct file *file,
					      char __user *user_buf,
					      size_t count, loff_t *ppos);
static ssize_t proc_thermal_dcvs_enabled_write(struct file *file,
					       const char __user *user_buf,
					       size_t count, loff_t *ppos);
static ssize_t proc_thermal_dcvs_dump_read(struct file *file,
					   char __user *user_buf,
					   size_t count, loff_t *ppos);
static ssize_t proc_thermal_dcvs_dump_write(struct file *file,
					    const char __user *user_buf,
					    size_t count, loff_t *ppos);

static const struct proc_ops thermal_dcvs_enabled_fops = {
	.proc_read = proc_thermal_dcvs_enabled_read,
	.proc_write = proc_thermal_dcvs_enabled_write,
};

static const struct proc_ops thermal_dcvs_dump_fops = {
	.proc_read = proc_thermal_dcvs_dump_read,
	.proc_write = proc_thermal_dcvs_dump_write,
};

static const struct thermal_cooling_device_ops dcvs_cdev_ops = {
	.get_max_state = dcvs_cdev_get_max_state,
	.get_cur_state = dcvs_cdev_get_state,
	.set_cur_state = dcvs_cdev_set_state,
};

/*
 * ROM machine code: the body is only entered when DCVS is enabled and
 * sysctl_sched_boost is zero (cmp/ccmp/b.eq), otherwise 0 is returned.
 * ratio = dcvs_lvl * 100 / 20 (max_state is 20), and the caller's in/out
 * bandwidth figures are reduced by that percentage.
 */
int mz_thermal_dcvs_freq_boost(u32 *ib, u32 *ab)
{
	unsigned int ratio;

	if (!dcvs_cdev->dcvs_enabled || sysctl_sched_boost)
		return 0;

	ratio = dcvs_cdev->dcvs_lvl * 100 / 20;
	if (ratio > 100) {
		pr_err("mz_thermal_dcvs: %s ratio is invalid!\n",
		       "__mz_thermal_dcvs_freq_boost");
		return -EINVAL;
	}

	*ib = *ib - *ib * ratio / 100;
	*ab = *ab - *ab * ratio / 100;

	return 0;
}
EXPORT_SYMBOL(mz_thermal_dcvs_freq_boost);

static void cb_thermal_dcvs_init_work(struct work_struct *work)
{
	struct thermal_cooling_device *cdev;

	dcvs_cdev = kzalloc(sizeof(*dcvs_cdev), GFP_KERNEL);
	if (!dcvs_cdev) {
		pr_err("mz_thermal_dcvs: %s kzalloc faile!\n", __func__);
		return;
	}

	dcvs_cdev->dcvs_lvl = 0;
	dcvs_cdev->dcvs_enabled = true;

	cdev = thermal_of_cooling_device_register(NULL, "thermal-dcvs",
						  dcvs_cdev, &dcvs_cdev_ops);
	dcvs_cdev->cdev = cdev;
	if (IS_ERR(cdev)) {
		long ret = PTR_ERR(cdev);

		pr_err("mz_thermal_dcvs: DCVS Cooling register failed for %s, ret:%d\n",
		       "thermal-dcvs", (int)ret);
		dcvs_cdev->cdev = NULL;
		if (ret) {
			kfree(dcvs_cdev);
			return;
		}
	}

	d_thermal_dcvs = proc_mkdir("mz_thermal_dcvs", NULL);
	if (!d_thermal_dcvs) {
		pr_err("mz_thermal_dcvs: failed to create proc dir d_thermal_dcvs\n");
		kfree(dcvs_cdev);
		return;
	}

	proc_dcvs_node = proc_create("dcvs_enabled", 0666, d_thermal_dcvs,
				     &thermal_dcvs_enabled_fops);
	if (!proc_dcvs_node) {
		pr_err("mz_thermal_dcvs: failed to create proc node thermal_dcvs_enabled\n");
		remove_proc_entry("mz_thermal_dcvs", NULL);
		kfree(dcvs_cdev);
		return;
	}

	proc_dcvs_dump_node = proc_create("dump", 0666, d_thermal_dcvs,
					  &thermal_dcvs_dump_fops);
	if (!proc_dcvs_dump_node) {
		pr_err("mz_thermal_dcvs: failed to create proc node dcvs_dump\n");
		remove_proc_entry("mz_thermal_dcvs", NULL);
		kfree(dcvs_cdev);
		return;
	}
}

static int dcvs_cdev_get_max_state(struct thermal_cooling_device *cdev,
				   unsigned long *max_state)
{
	*max_state = 20;

	return 0;
}

static int dcvs_cdev_get_state(struct thermal_cooling_device *cdev,
			       unsigned long *state)
{
	struct thermal_dcvs_cdev *dev = cdev->devdata;

	*state = dev->dcvs_lvl;

	return 0;
}

static int dcvs_cdev_set_state(struct thermal_cooling_device *cdev,
			       unsigned long state)
{
	struct thermal_dcvs_cdev *dev = cdev->devdata;

	dev->dcvs_lvl = state;

	return 0;
}

static ssize_t proc_thermal_dcvs_enabled_read(struct file *file,
					      char __user *user_buf,
					      size_t count, loff_t *ppos)
{
	char buf[30];
	int len;

	pr_info("mz_thermal_dcvs: %s dcvs_enabled:%d\n", __func__,
		dcvs_cdev->dcvs_enabled);

	len = snprintf(buf, sizeof(buf), "%s\n",
		       dcvs_cdev->dcvs_enabled ? "enabled" : "disabed");

	return simple_read_from_buffer(user_buf, count, ppos, buf, len);
}

static ssize_t proc_thermal_dcvs_enabled_write(struct file *file,
					       const char __user *user_buf,
					       size_t count, loff_t *ppos)
{
	char buf[20];
	size_t len = min(count, sizeof(buf) - 1);

	if (copy_from_user(buf, user_buf, len))
		return -EFAULT;

	buf[len] = '\0';
	dcvs_cdev->dcvs_enabled = (buf[0] != '0');

	pr_info("mz_thermal_dcvs: %s dcvs_enabled %d\n", __func__,
		dcvs_cdev->dcvs_enabled);

	return len;
}

static ssize_t proc_thermal_dcvs_dump_read(struct file *file,
					   char __user *user_buf,
					   size_t count, loff_t *ppos)
{
	char buf[512];
	ssize_t len = 28;

	memset(&buf[len + 1], 0, sizeof(buf) - len - 1);
	strcpy(buf, "=====thermal dcvs dump=====\n");

	len += sprintf(&buf[len], " dcvs_enabled:%d\n",
		       dcvs_cdev->dcvs_enabled);
	len += sprintf(&buf[len], " output_en:%d\n", output_en);
	len += sprintf(&buf[len], " dcvs_lvl(%d)\n", dcvs_cdev->dcvs_lvl);

	return simple_read_from_buffer(user_buf, count, ppos, buf, len);
}

static ssize_t proc_thermal_dcvs_dump_write(struct file *file,
					    const char __user *user_buf,
					    size_t count, loff_t *ppos)
{
	char buf[20];
	size_t len = min(count, sizeof(buf) - 1);

	if (copy_from_user(buf, user_buf, len))
		return -EFAULT;

	buf[len] = '\0';
	output_en = (buf[0] != '0');

	return len;
}

static int __init mz_thermal_dcvs_init(void)
{
	INIT_DELAYED_WORK(&init_work, cb_thermal_dcvs_init_work);
	queue_delayed_work(system_wq, &init_work, 0);

	return 0;
}

static void __exit mz_thermal_dcvs_exit(void)
{
	kfree(dcvs_cdev);

	remove_proc_entry("enabled", d_thermal_dcvs);
	remove_proc_entry("dump", d_thermal_dcvs);
	remove_proc_entry("mz_thermal_dcvs", NULL);
}

module_init(mz_thermal_dcvs_init);
module_exit(mz_thermal_dcvs_exit);

MODULE_DESCRIPTION("Meizu Thermal DCVS Driver");
MODULE_AUTHOR("<bo.chen@xjsd.com>");
MODULE_LICENSE("GPL");
