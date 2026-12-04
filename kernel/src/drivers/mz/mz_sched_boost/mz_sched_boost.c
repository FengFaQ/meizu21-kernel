// SPDX-License-Identifier: GPL-2.0
/*
 * mz_sched_boost -- Meizu sched-boost / frequency-parameter proc interface.
 *
 * Reconstructed from the Meizu 21 (M2461, SM8650, 6.1.25) vendor_dlkm
 * mz_sched_boost.ko: pure reverse engineering (no vendor source available),
 * guided by the ROM local BTF, the kCFI type hashes and the disassembly.
 *
 * Nodes created by the ROM module:
 *   /proc/mz_freq/adapt_sched_boost/enabled_{one,two,three}
 *   /proc/mz_freq/adapt_sched_boost/sched_boost_param_{one,two,three}
 *
 * "enabled_*" are free-form switches (any int accepted); "sched_boost_param_*"
 * are clamped to the [-5, 5] index range of the boot-time frequency table.
 * The six exported ints are consumed by the Meizu scheduler boost driver.
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/fs.h>
#include <linux/proc_fs.h>
#include <linux/uaccess.h>
#include <linux/string.h>
#include <linux/kstrtox.h>

int global_sbt_param_one;
int global_sbt_param_two;
int global_sbt_param_three;
int global_sbt_enabled_one;
int global_sbt_enabled_two;
int global_sbt_enabled_three;
struct proc_dir_entry *d_mz_freq;
struct proc_dir_entry *d_adapt_sched_boost;

/*
 * Help text appended to every "enabled_*" read.  The ROM keeps this as one
 * single .rodata.str1.1 literal: "enabled: %s\n" + "\n\n" + the 11-entry
 * sbt_param -> freq_param table.  It is printed by the same snprintf() that
 * formats the TRUE/FALSE state.
 */
#define SBT_HELP_TEXT \
	"enabled: %s\n" \
	"\n" \
	"\n" \
	"sbt_param=-5\tfreq_param=1.21\n" \
	"sbt_param=-4\tfreq_param=1.18\n" \
	"sbt_param=-3\tfreq_param=1.12\n" \
	"sbt_param=-2\tfreq_param=1\n" \
	"sbt_param=-1\tfreq_param=0.75\n" \
	"sbt_param=0\tfreq_param=2.25\n" \
	"sbt_param=1\tfreq_param=1.75\n" \
	"sbt_param=2\tfreq_param=1.5\n" \
	"sbt_param=3\tfreq_param=1.37\n" \
	"sbt_param=4\tfreq_param=1.31\n" \
	"sbt_param=5\tfreq_param=1.28\n"

static ssize_t proc_sbt_enabled_read_one(struct file *file, char __user *buf,
					 size_t count, loff_t *ppos)
{
	char kbuf[400] = {0};
	int len;

	len = snprintf(kbuf, sizeof(kbuf), SBT_HELP_TEXT,
		       global_sbt_enabled_one ? "TRUE" : "FALSE");
	return simple_read_from_buffer(buf, count, ppos, kbuf, len);
}

static ssize_t proc_sbt_enabled_write_one(struct file *file,
					  const char __user *buf,
					  size_t count, loff_t *ppos)
{
	char kbuf[20];
	int val = 0, ret;

	if (count > sizeof(kbuf) - 1)
		count = sizeof(kbuf) - 1;
	memset(kbuf, 0, sizeof(kbuf));
	if (copy_from_user(kbuf, buf, count))
		return -EFAULT;
	kbuf[count] = '\0';
	ret = kstrtoint(strim(kbuf), 10, &val);
	if (ret)
		return ret;
	global_sbt_enabled_one = val;
	return count;
}

static ssize_t proc_sbt_enabled_read_two(struct file *file, char __user *buf,
					 size_t count, loff_t *ppos)
{
	char kbuf[400] = {0};
	int len;

	len = snprintf(kbuf, sizeof(kbuf), SBT_HELP_TEXT,
		       global_sbt_enabled_two ? "TRUE" : "FALSE");
	return simple_read_from_buffer(buf, count, ppos, kbuf, len);
}

static ssize_t proc_sbt_enabled_write_two(struct file *file,
					  const char __user *buf,
					  size_t count, loff_t *ppos)
{
	char kbuf[20];
	int val = 0, ret;

	if (count > sizeof(kbuf) - 1)
		count = sizeof(kbuf) - 1;
	memset(kbuf, 0, sizeof(kbuf));
	if (copy_from_user(kbuf, buf, count))
		return -EFAULT;
	kbuf[count] = '\0';
	ret = kstrtoint(strim(kbuf), 10, &val);
	if (ret)
		return ret;
	global_sbt_enabled_two = val;
	return count;
}

static ssize_t proc_sbt_enabled_read_three(struct file *file, char __user *buf,
					   size_t count, loff_t *ppos)
{
	char kbuf[400] = {0};
	int len;

	len = snprintf(kbuf, sizeof(kbuf), SBT_HELP_TEXT,
		       global_sbt_enabled_three ? "TRUE" : "FALSE");
	return simple_read_from_buffer(buf, count, ppos, kbuf, len);
}

static ssize_t proc_sbt_enabled_write_three(struct file *file,
					    const char __user *buf,
					    size_t count, loff_t *ppos)
{
	char kbuf[20];
	int val = 0, ret;

	if (count > sizeof(kbuf) - 1)
		count = sizeof(kbuf) - 1;
	memset(kbuf, 0, sizeof(kbuf));
	if (copy_from_user(kbuf, buf, count))
		return -EFAULT;
	kbuf[count] = '\0';
	ret = kstrtoint(strim(kbuf), 10, &val);
	if (ret)
		return ret;
	global_sbt_enabled_three = val;
	return count;
}

static ssize_t proc_sbt_param_read_one(struct file *file, char __user *buf,
				       size_t count, loff_t *ppos)
{
	char kbuf[20] = {0};
	int len;

	len = snprintf(kbuf, sizeof(kbuf), "sbt_param_one=%d\n",
		       global_sbt_param_one);
	return simple_read_from_buffer(buf, count, ppos, kbuf, len);
}

static ssize_t proc_sbt_param_write_one(struct file *file,
					const char __user *buf,
					size_t count, loff_t *ppos)
{
	char kbuf[20];
	int val = 0, ret;

	if (count > sizeof(kbuf) - 1)
		count = sizeof(kbuf) - 1;
	memset(kbuf, 0, sizeof(kbuf));
	if (copy_from_user(kbuf, buf, count))
		return -EFAULT;
	kbuf[count] = '\0';
	ret = kstrtoint(strim(kbuf), 10, &val);
	if (ret)
		return ret;
	if (val < -5 || val > 5)
		return -EFAULT;
	global_sbt_param_one = val;
	return count;
}

static ssize_t proc_sbt_param_read_two(struct file *file, char __user *buf,
				       size_t count, loff_t *ppos)
{
	char kbuf[20] = {0};
	int len;

	len = snprintf(kbuf, sizeof(kbuf), "sbt_param_two=%d\n",
		       global_sbt_param_two);
	return simple_read_from_buffer(buf, count, ppos, kbuf, len);
}

static ssize_t proc_sbt_param_write_two(struct file *file,
					const char __user *buf,
					size_t count, loff_t *ppos)
{
	char kbuf[20];
	int val = 0, ret;

	if (count > sizeof(kbuf) - 1)
		count = sizeof(kbuf) - 1;
	memset(kbuf, 0, sizeof(kbuf));
	if (copy_from_user(kbuf, buf, count))
		return -EFAULT;
	kbuf[count] = '\0';
	ret = kstrtoint(strim(kbuf), 10, &val);
	if (ret)
		return ret;
	if (val < -5 || val > 5)
		return -EFAULT;
	global_sbt_param_two = val;
	return count;
}

static ssize_t proc_sbt_param_read_three(struct file *file, char __user *buf,
					 size_t count, loff_t *ppos)
{
	char kbuf[20] = {0};
	int len;

	len = snprintf(kbuf, sizeof(kbuf), "sbt_param_three=%d\n",
		       global_sbt_param_three);
	return simple_read_from_buffer(buf, count, ppos, kbuf, len);
}

static ssize_t proc_sbt_param_write_three(struct file *file,
					  const char __user *buf,
					  size_t count, loff_t *ppos)
{
	char kbuf[20];
	int val = 0, ret;

	if (count > sizeof(kbuf) - 1)
		count = sizeof(kbuf) - 1;
	memset(kbuf, 0, sizeof(kbuf));
	if (copy_from_user(kbuf, buf, count))
		return -EFAULT;
	kbuf[count] = '\0';
	ret = kstrtoint(strim(kbuf), 10, &val);
	if (ret)
		return ret;
	if (val < -5 || val > 5)
		return -EFAULT;
	global_sbt_param_three = val;
	return count;
}

static const struct proc_ops proc_sched_boost_enabled_one_fops = {
	.proc_read	= proc_sbt_enabled_read_one,
	.proc_write	= proc_sbt_enabled_write_one,
	.proc_lseek	= default_llseek,
};

static const struct proc_ops proc_sched_boost_enabled_two_fops = {
	.proc_read	= proc_sbt_enabled_read_two,
	.proc_write	= proc_sbt_enabled_write_two,
	.proc_lseek	= default_llseek,
};

static const struct proc_ops proc_sched_boost_enabled_three_fops = {
	.proc_read	= proc_sbt_enabled_read_three,
	.proc_write	= proc_sbt_enabled_write_three,
	.proc_lseek	= default_llseek,
};

static const struct proc_ops proc_sched_boost_param_one_fops = {
	.proc_read	= proc_sbt_param_read_one,
	.proc_write	= proc_sbt_param_write_one,
	.proc_lseek	= default_llseek,
};

static const struct proc_ops proc_sched_boost_param_two_fops = {
	.proc_read	= proc_sbt_param_read_two,
	.proc_write	= proc_sbt_param_write_two,
	.proc_lseek	= default_llseek,
};

static const struct proc_ops proc_sched_boost_param_three_fops = {
	.proc_read	= proc_sbt_param_read_three,
	.proc_write	= proc_sbt_param_write_three,
	.proc_lseek	= default_llseek,
};

static int __init mz_sched_boost_init(void)
{
	global_sbt_enabled_one = 0;
	global_sbt_enabled_two = 0;
	global_sbt_enabled_three = 0;
	global_sbt_param_one = 3;
	global_sbt_param_two = 3;
	global_sbt_param_three = 3;

	d_mz_freq = proc_mkdir("mz_freq", NULL);
	if (!d_mz_freq) {
		pr_err("failed to create proc dir mz_freq\n");
		return -ENOENT;
	}

	d_adapt_sched_boost = proc_mkdir("adapt_sched_boost", d_mz_freq);
	if (!d_adapt_sched_boost) {
		pr_err("failed to create proc dir adapt_sched_boost\n");
		goto err_adapt_sched_boost;
	}

	if (!proc_create("enabled_one", 0666, d_adapt_sched_boost,
			 &proc_sched_boost_enabled_one_fops)) {
		pr_err("failed to create proc node enabled\n");
		goto err_enabled_one;
	}

	if (!proc_create("enabled_two", 0666, d_adapt_sched_boost,
			 &proc_sched_boost_enabled_two_fops)) {
		pr_err("failed to create proc node enabled\n");
		goto err_enabled_two;
	}

	if (!proc_create("enabled_three", 0666, d_adapt_sched_boost,
			 &proc_sched_boost_enabled_three_fops)) {
		pr_err("failed to create proc node enabled\n");
		goto err_enabled_three;
	}

	if (!proc_create("sched_boost_param_one", 0666, d_adapt_sched_boost,
			 &proc_sched_boost_param_one_fops)) {
		pr_err("failed to create proc node sched boost param\n");
		goto err_param_one;
	}

	if (!proc_create("sched_boost_param_two", 0666, d_adapt_sched_boost,
			 &proc_sched_boost_param_two_fops)) {
		pr_err("failed to create proc node sched boost param\n");
		goto err_param_two;
	}

	if (!proc_create("sched_boost_param_three", 0666, d_adapt_sched_boost,
			 &proc_sched_boost_param_three_fops)) {
		pr_err("failed to create proc node sched boost param\n");
		goto err_param_three;
	}

	return 0;

err_param_three:
	remove_proc_entry("sched_boost_param_two", d_adapt_sched_boost);
err_param_two:
	remove_proc_entry("sched_boost_param_one", d_adapt_sched_boost);
err_param_one:
	remove_proc_entry("enabled_three", d_adapt_sched_boost);
err_enabled_three:
	remove_proc_entry("enabled_two", d_adapt_sched_boost);
err_enabled_two:
	remove_proc_entry("enabled_one", d_adapt_sched_boost);
err_enabled_one:
	remove_proc_entry("adapt_sched_boost", d_mz_freq);
err_adapt_sched_boost:
	remove_proc_entry("mz_freq", NULL);
	return -ENOENT;
}

module_init(mz_sched_boost_init);

MODULE_LICENSE("GPL v2");

EXPORT_SYMBOL_GPL(global_sbt_param_one);
EXPORT_SYMBOL_GPL(global_sbt_param_two);
EXPORT_SYMBOL_GPL(global_sbt_param_three);
EXPORT_SYMBOL_GPL(global_sbt_enabled_one);
EXPORT_SYMBOL_GPL(global_sbt_enabled_two);
EXPORT_SYMBOL_GPL(global_sbt_enabled_three);
