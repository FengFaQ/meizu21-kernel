// SPDX-License-Identifier: GPL-2.0
/*
 * Meizu thermal shell (mz_thermal_shell)
 *
 * Reconstruction of the ROM vendor_dlkm module mz_thermal_shell.ko
 * (Meizu 21 / M2461 / SM8650 / 6.1.25).  No source was published; every
 * function body, global object, string and initial value below is derived
 * from the ROM machine code (see 07-verify/REBUILD-mz_thermal_shell.md).
 *
 * The module exposes a tiny thermal zone whose get_temp callback returns the
 * largest of three temperatures published from userspace through
 * /proc/shell-temp:
 *
 *   echo "<index> <temp>" > /proc/shell-temp     (index 0..2)
 *   cat  /proc/shell-temp                        (prints the max, 0 if none)
 *
 * index 0 = SHELL_FRONT, 1 = SHELL_FRAME, 2 = SHELL_BACK.  All three slots
 * are plain ints published under mz_lock.  A thermal zone is registered for
 * every DT node compatible with "meizu,thermal-shell"; the id allocated from
 * shell_temp_ida becomes the slot index of that zone.
 *
 * Not exported (0 __ksymtab entries), 29 vmlinux imports.
 */

#include <linux/module.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/types.h>
#include <linux/err.h>
#include <linux/fs.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/uaccess.h>
#include <linux/string.h>
#include <linux/slab.h>
#include <linux/idr.h>
#include <linux/spinlock.h>
#include <linux/platform_device.h>
#include <linux/of.h>
#include <linux/thermal.h>
#include <linux/minmax.h>

/* ROM .modinfo has exactly license/vermagic/name/intree/depends: the module
 * carries neither MODULE_DESCRIPTION nor MODULE_AUTHOR. */
#define MZ_TAG	"mz_thermal_shell"

/* ROM printk strings are "KERN_ERR \"%s:%s <text>\\n\"" and the arguments are
 * (MZ_TAG, __func__, ...) in that order (see .rodata.str1.1 offsets). */
#define mz_err(fmt, ...) \
	printk(KERN_ERR "%s:%s " fmt, MZ_TAG, __func__, ##__VA_ARGS__)

/* ROM BTF type #1: anonymous enum, exactly these four enumerators. */
enum {
	SHELL_FRONT,
	SHELL_FRAME,
	SHELL_BACK,
	SHELL_MAX,
};

/* ROM BTF type #5: `struct mz_shell_temp` size 16, members tzd @0, shell_id @8.
 * This is the thermal_zone_device `devdata` object. */
struct mz_shell_temp {
	struct thermal_zone_device *tzd;
	int shell_id;
};

/* .bss+0x00 / 12 B (ROM symbol `shell_temp`), .bss+0x0c / 4 B (`mz_lock`) */
static int shell_temp[SHELL_MAX];
static DEFINE_SPINLOCK(mz_lock);

static int mz_get_shell_temp(struct thermal_zone_device *tz, int *temp);
static int proc_shell_open(struct inode *inode, struct file *file);
static ssize_t proc_shell_write(struct file *filp, const char __user *buf,
				size_t count, loff_t *pos);
static int proc_shell_show(struct seq_file *m, void *v);
static int mz_shell_probe(struct platform_device *pdev);
static int mz_shell_remove(struct platform_device *pdev);

/* .rodata+0x000 / 96 B (ROM symbol `proc_shell_fops`). */
static const struct proc_ops proc_shell_fops = {
	.proc_open	= proc_shell_open,
	.proc_read	= seq_read,
	.proc_write	= proc_shell_write,
	.proc_lseek	= default_llseek,
	.proc_release	= single_release,
};

/* .rodata+0x060 / 400 B = 2 entries of 200; entry 0 compatible is
 * "meizu,thermal-shell" @+0xa0, entry 1 is the all-zero terminator.
 * No MODULE_DEVICE_TABLE(): ROM .modinfo has no `of:` alias. */
static const struct of_device_id mz_shell_of_match[] = {
	{ .compatible = "meizu,thermal-shell" },
	{ },
};

/* .data+0x000 / 128 B.  GLOBAL on purpose: the ROM .symtab has it as a
 * non-static OBJECT (it is not exported and nothing imports it).  Only
 * get_temp @0x10 is populated. */
struct thermal_zone_device_ops shell_thermal_zone_ops = {
	.get_temp = mz_get_shell_temp,
};

/* .data+0x080 / 248 B.  driver.name ("mz-shell-temp") and driver.owner are
 * both present as ROM .data relocations. */
static struct platform_driver mz_shell_platdrv = {
	.probe = mz_shell_probe,
	.remove = mz_shell_remove,
	.driver = {
		.name = "mz-shell-temp",
		.owner = THIS_MODULE,
		.of_match_table = mz_shell_of_match,
	},
};

/* .data+0x178 / 16 B, initialised: xa_flags = IDA_INIT_FLAGS = 0x10000005. */
static DEFINE_IDA(shell_temp_ida);

static int mz_get_shell_temp(struct thermal_zone_device *tz, int *temp)
{
	struct mz_shell_temp *shell;

	if (!tz || !temp)
		return -EINVAL;

	shell = tz->devdata;
	*temp = shell_temp[shell->shell_id];

	return 0;
}

static int proc_shell_open(struct inode *inode, struct file *file)
{
	return single_open(file, proc_shell_show, NULL);
}

static ssize_t proc_shell_write(struct file *filp, const char __user *buf,
				size_t count, loff_t *pos)
{
	int val = 0;
	unsigned int idx = 0;
	char kbuf[257] = {0};
	size_t size;
	unsigned long flags;
	int ret;

	if (!count)
		return count;

	size = min(count, sizeof(kbuf) - 1);

	ret = copy_from_user(kbuf, buf, size);
	if (ret) {
		mz_err("copy_from_user failed, ret=%d\n", ret);
		return count;
	}

	if (kbuf[size - 1] == '\n')
		kbuf[size - 1] = '\0';
	else
		kbuf[size] = '\0';

	ret = sscanf(kbuf, "%d %d", &idx, &val);
	if (ret <= 1) {
		mz_err("write failed, ret=%d\n", ret);
		return count;
	}

	if (idx >= SHELL_MAX) {
		mz_err("write invalid para\n");
		return count;
	}

	spin_lock_irqsave(&mz_lock, flags);
	shell_temp[idx] = val;
	spin_unlock_irqrestore(&mz_lock, flags);

	return count;
}

static int proc_shell_show(struct seq_file *m, void *v)
{
	unsigned long flags;
	int temp;

	spin_lock_irqsave(&mz_lock, flags);
	temp = shell_temp[SHELL_FRONT];
	temp = max(temp, shell_temp[SHELL_FRAME]);
	temp = max(temp, shell_temp[SHELL_BACK]);
	temp = max(temp, 0);
	spin_unlock_irqrestore(&mz_lock, flags);

	/* ROM .rodata.str1.1+0x174 is "%d" with no trailing newline */
	seq_printf(m, "%d", temp);

	return 0;
}

static int mz_shell_probe(struct platform_device *pdev)
{
	struct device_node *np = pdev->dev.of_node;
	struct thermal_zone_device *tzd;
	struct mz_shell_temp *shell;
	int id;
	int ret;

	if (!of_device_is_available(np)) {
		mz_err("shell-temp dev not found\n");
		return -ENODEV;
	}

	shell = kzalloc(sizeof(*shell), GFP_KERNEL);
	if (!shell) {
		mz_err("alloc mz mem failed\n");
		return -ENOMEM;
	}

	id = ida_alloc_range(&shell_temp_ida, 0, -1, GFP_KERNEL);
	if (id < 0) {
		mz_err("genernal mz id failed\n");
		ret = -EINVAL;
		goto free_shell;
	}

	shell->shell_id = id;
	tzd = thermal_zone_device_register(np->name, 0, 0, shell,
					   &shell_thermal_zone_ops, NULL, 0, 0);
	if (IS_ERR_OR_NULL(tzd)) {
		mz_err("register thermal zone for shell failed\n");
		ida_free(&shell_temp_ida, id);
		ret = -ENODEV;
		goto free_shell;
	}

	shell->tzd = tzd;
	dev_set_drvdata(&pdev->dev, shell);

	return 0;

free_shell:
	kfree(shell);

	return ret;
}

static int mz_shell_remove(struct platform_device *pdev)
{
	struct mz_shell_temp *shell = dev_get_drvdata(&pdev->dev);

	if (shell) {
		dev_set_drvdata(&pdev->dev, NULL);
		thermal_zone_device_unregister(shell->tzd);
		kfree(shell);
	}

	/* ROM quirk: the proc entry created in init is removed only here; the
	 * module exit path below does not touch it. */
	remove_proc_entry("shell-temp", NULL);

	return 0;
}

static int __init mz_shell_init(void)
{
	if (!proc_create("shell-temp", 0666, NULL, &proc_shell_fops)) {
		mz_err("shell-temp proc create failed\n");
		return -EINVAL;
	}

	/* ROM .init.text+0x44 stores 0 into .bss+0xc after proc_create */
	spin_lock_init(&mz_lock);

	return platform_driver_register(&mz_shell_platdrv);
}

static void __exit mz_shell_exit(void)
{
	platform_driver_unregister(&mz_shell_platdrv);
}

module_init(mz_shell_init);
module_exit(mz_shell_exit);

MODULE_LICENSE("GPL v2");
