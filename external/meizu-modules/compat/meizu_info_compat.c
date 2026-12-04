// SPDX-License-Identifier: GPL-2.0-only
/*
 * Meizu 21 Pro board identity interface for Bluetooth controller
 * configuration.
 */

#include <linux/errno.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>

#define MEIZU_INFO_DIR "mz_info"
#define MEIZU_MODEL_NAME "m2481"

static struct proc_dir_entry *meizu_info_dir;
static struct proc_dir_entry *meizu_model_entry;
static struct proc_dir_entry *meizu_rf_entry;
static u32 meizu_rf_id;

static int meizu_model_name_show(struct seq_file *m, void *unused)
{
	seq_puts(m, MEIZU_MODEL_NAME "\n");

	return 0;
}

static int meizu_model_name_open(struct inode *inode, struct file *file)
{
	return single_open(file, meizu_model_name_show, NULL);
}

static const struct proc_ops meizu_model_name_ops = {
	.proc_open = meizu_model_name_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static int meizu_rf_id_show(struct seq_file *m, void *unused)
{
	seq_printf(m, "0x%x\n", meizu_rf_id);

	return 0;
}

static int meizu_rf_id_open(struct inode *inode, struct file *file)
{
	return single_open(file, meizu_rf_id_show, NULL);
}

static const struct proc_ops meizu_rf_id_ops = {
	.proc_open = meizu_rf_id_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static int __init meizu_info_compat_init(void)
{
	struct device_node *bootinfo;

	bootinfo = of_find_node_by_path("/bootinfo");
	if (bootinfo) {
		of_property_read_u32(bootinfo, "rf_id", &meizu_rf_id);
		of_node_put(bootinfo);
	}

	meizu_info_dir = proc_mkdir(MEIZU_INFO_DIR, NULL);
	if (!meizu_info_dir)
		return -ENOMEM;

	meizu_model_entry = proc_create("model_name", 0444, meizu_info_dir, &meizu_model_name_ops);
	if (!meizu_model_entry) {
		proc_remove(meizu_info_dir);
		meizu_info_dir = NULL;
		return -ENOMEM;
	}

	meizu_rf_entry = proc_create("rf_id", 0444, meizu_info_dir,
				     &meizu_rf_id_ops);
	if (!meizu_rf_entry) {
		proc_remove(meizu_model_entry);
		proc_remove(meizu_info_dir);
		meizu_model_entry = NULL;
		meizu_info_dir = NULL;
		return -ENOMEM;
	}

	return 0;
}
module_init(meizu_info_compat_init);

static void __exit meizu_info_compat_exit(void)
{
	proc_remove(meizu_rf_entry);
	proc_remove(meizu_model_entry);
	proc_remove(meizu_info_dir);
	meizu_rf_entry = NULL;
	meizu_model_entry = NULL;
	meizu_info_dir = NULL;
}
module_exit(meizu_info_compat_exit);

MODULE_DESCRIPTION("Meizu 21 Pro board identity compatibility ABI");
MODULE_LICENSE("GPL");
