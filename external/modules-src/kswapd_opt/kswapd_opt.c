// SPDX-License-Identifier: GPL-2.0
/*
 * kswapd_opt.c - reconstructed from vendor_dlkm/kswapd_opt.ko
 *
 * Meizu kswapd / page-alloc optimisation.  No source exists in the vendor
 * tree or in public trees; every function body, global object and string
 * below is derived from the ROM machine code (see
 * 07-verify/REBUILD-kswapd_opt.md).
 *
 * The module registers five tracepoints directly with
 * tracepoint_probe_register():
 *
 *   android_vh_adjust_alloc_flags       -> alloc_adjust_flags
 *   android_vh_adjust_kvmalloc_flags    -> kvmalloc_adjust_flags
 *   android_vh_alloc_pages_slowpath     -> alloc_order_stat
 *   mm_vmscan_kswapd_wake               -> kswapd_load_stat_start
 *   android_vh_vmscan_kswapd_done       -> kswapd_load_stat_end
 *
 * The first two, gated by the "alloc_adjust_ctrl" proc switch (default on),
 * strip __GFP_DIRECT_RECLAIM | __GFP_KSWAPD_RECLAIM from every allocation of
 * order >= 4.  alloc_order_stat (default off) counts slowpath allocations
 * that asked for kswapd reclaim, per order.  The last two (default off)
 * accumulate the kswapd task's system time per allocation order and report
 * it in milliseconds.
 *
 * procfs (mode 0660):
 *   /proc/mz_memory/kswapd/alloc_adjust_ctrl   "1\n" / "0\n"
 *   /proc/mz_memory/kswapd/kswapd_debug        order / count table
 *   /proc/mz_memory/kswapd/kswapd_load_stat    order / runtime(ms) table
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/types.h>
#include <linux/fs.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/uaccess.h>
#include <linux/string.h>
#include <linux/kstrtox.h>
#include <linux/jump_label.h>
#include <linux/atomic.h>
#include <linux/gfp.h>
#include <linux/mmzone.h>
#include <linux/sched.h>
#include <linux/tracepoint.h>

#include <trace/events/vmscan.h>
#include <trace/hooks/iommu.h>
#include <trace/hooks/mm.h>
#include <trace/hooks/vmscan.h>

/*
 * Global objects, in ROM .data / .bss order:
 *   .data+0x00 alloc_adjust_enable (struct static_key, DEFINE_STATIC_KEY_TRUE)
 *   .data+0x10 g_alloc_adjust_enabled (bool, true)
 *   .bss +0x00 kswapd_debug                 (16 B static key, false)
 *   .bss +0x10 kswapd_load_stat_enable      (16 B static key, false)
 *   .bss +0x20 alloc_adjust_ctrl_entry      (8 B proc_dir_entry *)
 *   .bss +0x28 alloc_stats                  (11 x atomic64_t = 88 B)
 *   .bss +0x80 kswapd_debug_entry           (8 B proc_dir_entry *)
 *   .bss +0x88 g_kswapd_debug               (bool)
 *   .bss +0x90 kswapd_start_time            (11 x u64 = 88 B)
 *   .bss +0xe8 kswapd_runtime_sum           (11 x u64 = 88 B)
 *   .bss +0x140 kswapd_load_stat_entry      (8 B proc_dir_entry *)
 *   .bss +0x148 g_kswapd_load_stat_enabled  (bool)
 */
DEFINE_STATIC_KEY_TRUE(alloc_adjust_enable);
static bool g_alloc_adjust_enabled = true;
DEFINE_STATIC_KEY_FALSE(kswapd_debug);
DEFINE_STATIC_KEY_FALSE(kswapd_load_stat_enable);
static struct proc_dir_entry *alloc_adjust_ctrl_entry;
static atomic64_t alloc_stats[MAX_ORDER];
static struct proc_dir_entry *kswapd_debug_entry;
static bool g_kswapd_debug;
static u64 kswapd_start_time[MAX_ORDER];
static u64 kswapd_runtime_sum[MAX_ORDER];
static struct proc_dir_entry *kswapd_load_stat_entry;
static bool g_kswapd_load_stat_enabled;

/* ---- alloc_adjust_flags / kvmalloc_adjust_flags ----------------------- */

static void alloc_adjust_flags(void *data, unsigned int order, gfp_t *flags)
{
	if (!static_branch_likely(&alloc_adjust_enable))
		return;

	if (order < 4)
		return;

	*flags &= ~(__GFP_DIRECT_RECLAIM | __GFP_KSWAPD_RECLAIM);
}

static void kvmalloc_adjust_flags(void *data, unsigned int order,
				  gfp_t *flags)
{
	if (!static_branch_likely(&alloc_adjust_enable))
		return;

	if (order < 4)
		return;

	*flags &= ~(__GFP_DIRECT_RECLAIM | __GFP_KSWAPD_RECLAIM);
}

/* ---- /proc/mz_memory/kswapd/alloc_adjust_ctrl ------------------------- */

static int alloc_adjust_ctrl_show(struct seq_file *m, void *v);

static int alloc_adjust_ctrl_open(struct inode *inode, struct file *file)
{
	return single_open(file, alloc_adjust_ctrl_show, NULL);
}

static ssize_t alloc_adjust_ctrl_write(struct file *file,
				       const char __user *buf, size_t count,
				       loff_t *ppos)
{
	char kbuf[10] = {0};
	int val = 0;
	char *str;

	if (count >= sizeof(kbuf)) {
		printk(KERN_WARNING "kswapd_opt: input too long\n");
		return -EINVAL;
	}

	if (copy_from_user(kbuf, buf, count))
		return -EINVAL;

	kbuf[count] = '\0';

	str = strim(kbuf);
	if (!str) {
		printk(KERN_WARNING "kswapd_opt: input empty\n");
		return -EINVAL;
	}

	if (strspn(str, "0123456789") != strlen(str)) {
		printk(KERN_WARNING "kswapd_opt: input invalid, not a digit string\n");
		return -EINVAL;
	}

	if (kstrtoint(str, 0, &val)) {
		printk(KERN_WARNING "kswapd_opt: not a valid number\n");
		return -EINVAL;
	}

	g_alloc_adjust_enabled = val != 0;
	if (val)
		static_key_enable(&alloc_adjust_enable.key);
	else
		static_key_disable(&alloc_adjust_enable.key);

	return count;
}

static int alloc_adjust_ctrl_show(struct seq_file *m, void *v)
{
	seq_printf(m, g_alloc_adjust_enabled ? "1\n" : "0\n");
	return 0;
}

static const struct proc_ops proc_alloc_adjust_ctrl_ops = {
	.proc_open = alloc_adjust_ctrl_open,
	.proc_read = seq_read,
	.proc_write = alloc_adjust_ctrl_write,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

/* ---- android_vh_alloc_pages_slowpath ---------------------------------- */

static void alloc_order_stat(void *data, gfp_t gfp_mask, unsigned int order,
			     unsigned long delta)
{
	if (!static_branch_unlikely(&kswapd_debug))
		return;

	if (!(gfp_mask & __GFP_KSWAPD_RECLAIM))
		return;

	if (order >= MAX_ORDER)
		return;

	atomic64_inc(&alloc_stats[order]);
}

/* ---- /proc/mz_memory/kswapd/kswapd_debug ------------------------------ */

static int kswapd_debug_show(struct seq_file *m, void *v);

static int kswapd_debug_open(struct inode *inode, struct file *file)
{
	return single_open(file, kswapd_debug_show, NULL);
}

static ssize_t kswapd_debug_write(struct file *file, const char __user *buf,
				  size_t count, loff_t *ppos)
{
	char kbuf[10] = {0};
	int val = 0;
	char *str;

	if (count >= sizeof(kbuf)) {
		printk(KERN_WARNING "kswapd_opt: input too long\n");
		return -EINVAL;
	}

	if (copy_from_user(kbuf, buf, count))
		return -EINVAL;

	kbuf[count] = '\0';

	str = strim(kbuf);
	if (!str) {
		printk(KERN_WARNING "kswapd_opt: input empty\n");
		return -EINVAL;
	}

	if (strspn(str, "0123456789") != strlen(str)) {
		printk(KERN_WARNING "kswapd_opt: input invalid, not a digit string\n");
		return -EINVAL;
	}

	if (kstrtoint(str, 0, &val)) {
		printk(KERN_WARNING "kswapd_opt: not a valid number\n");
		return -EINVAL;
	}

	g_kswapd_debug = val != 0;
	if (val)
		static_key_enable(&kswapd_debug.key);
	else
		static_key_disable(&kswapd_debug.key);

	return count;
}

static int kswapd_debug_show(struct seq_file *m, void *v)
{
	int i;

	if (!g_kswapd_debug) {
		seq_printf(m, "0\n");
		return 0;
	}

	seq_printf(m, "order\t count\n");
	for (i = 0; i < MAX_ORDER; i++)
		seq_printf(m, "%d\t %lld\n", i,
			   atomic64_read(&alloc_stats[i]));

	return 0;
}

static const struct proc_ops proc_kswapd_debug_ops = {
	.proc_open = kswapd_debug_open,
	.proc_read = seq_read,
	.proc_write = kswapd_debug_write,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

/* ---- mm_vmscan_kswapd_wake / android_vh_vmscan_kswapd_done ------------ */

static void kswapd_load_stat_start(void *data, int nid, int zid, int order)
{
	if (!static_branch_unlikely(&kswapd_load_stat_enable))
		return;

	if (order < 0 || order >= MAX_ORDER)
		return;

	kswapd_start_time[order] = current->stime;
}

static void kswapd_load_stat_end(void *data, int nid,
				 unsigned int highest_zoneidx,
				 unsigned int alloc_order,
				 unsigned int reclaim_order)
{
	if (!static_branch_unlikely(&kswapd_load_stat_enable))
		return;

	if (alloc_order >= MAX_ORDER)
		return;

	kswapd_runtime_sum[alloc_order] +=
		current->stime - kswapd_start_time[alloc_order];
}

/* ---- /proc/mz_memory/kswapd/kswapd_load_stat -------------------------- */

static int kswapd_load_stat_show(struct seq_file *m, void *v);

static int kswapd_load_stat_open(struct inode *inode, struct file *file)
{
	return single_open(file, kswapd_load_stat_show, NULL);
}

static ssize_t kswapd_load_stat_write(struct file *file,
				      const char __user *buf, size_t count,
				      loff_t *ppos)
{
	char kbuf[10] = {0};
	int val = 0;
	char *str;

	if (count >= sizeof(kbuf)) {
		printk(KERN_WARNING "kswapd_opt: input too long\n");
		return -EINVAL;
	}

	if (copy_from_user(kbuf, buf, count))
		return -EINVAL;

	kbuf[count] = '\0';

	str = strim(kbuf);
	if (!str) {
		printk(KERN_WARNING "kswapd_opt: input empty\n");
		return -EINVAL;
	}

	if (strspn(str, "0123456789") != strlen(str)) {
		printk(KERN_WARNING "kswapd_opt: input invalid, not a digit string\n");
		return -EINVAL;
	}

	if (kstrtoint(str, 0, &val)) {
		printk(KERN_WARNING "kswapd_opt: not a valid number\n");
		return -EINVAL;
	}

	g_kswapd_load_stat_enabled = val != 0;
	if (val)
		static_key_enable(&kswapd_load_stat_enable.key);
	else
		static_key_disable(&kswapd_load_stat_enable.key);

	return count;
}

static int kswapd_load_stat_show(struct seq_file *m, void *v)
{
	int i;

	if (!g_kswapd_load_stat_enabled) {
		seq_printf(m, "0\n");
		return 0;
	}

	seq_printf(m, "order\t runtime(ms)\n");
	for (i = 0; i < MAX_ORDER; i++)
		seq_printf(m, "%d\t %llu\n", i,
			   kswapd_runtime_sum[i] / 1000000);

	return 0;
}

static const struct proc_ops proc_kswapd_load_stat_ops = {
	.proc_open = kswapd_load_stat_open,
	.proc_read = seq_read,
	.proc_write = kswapd_load_stat_write,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

/* ---- module init / exit ----------------------------------------------- */

static int __init kswapd_opt_init(void)
{
	struct proc_dir_entry *dir;
	int ret;

	ret = tracepoint_probe_register(&__tracepoint_android_vh_adjust_alloc_flags,
					alloc_adjust_flags, NULL);
	if (ret)
		printk(KERN_ERR "kswapd_opt: alloc_adjust_flags vendor_hook register failed: %d\n",
		       ret);

	ret = tracepoint_probe_register(&__tracepoint_android_vh_adjust_kvmalloc_flags,
					kvmalloc_adjust_flags, NULL);
	if (ret)
		printk(KERN_ERR "kswapd_opt: kvmalloc_adjust_flags vendor_hook register failed: %d\n",
		       ret);

	dir = proc_mkdir("mz_memory/kswapd", NULL);
	alloc_adjust_ctrl_entry =
		proc_create(dir ? "alloc_adjust_ctrl" :
			    "mz_memory/kswapd/alloc_adjust_ctrl",
			    0660, dir, &proc_alloc_adjust_ctrl_ops);
	if (!alloc_adjust_ctrl_entry)
		printk(KERN_ERR "kswapd_opt: kswapd_debug_proc create failed, ENOMEM\n");

	ret = tracepoint_probe_register(&__tracepoint_android_vh_alloc_pages_slowpath,
					alloc_order_stat, NULL);
	if (ret) {
		printk(KERN_ERR "kswapd_opt: alloc_pages_slowpath vendor_hook register failed: %d\n",
		       ret);
	} else {
		kswapd_debug_entry =
			proc_create("mz_memory/kswapd/kswapd_debug", 0660,
				    NULL, &proc_kswapd_debug_ops);
		if (!kswapd_debug_entry)
			printk(KERN_ERR "kswapd_opt: kswapd_debug_proc create failed, ENOMEM\n");
	}

	ret = tracepoint_probe_register(&__tracepoint_mm_vmscan_kswapd_wake,
					kswapd_load_stat_start, NULL);
	if (!ret) {
		ret = tracepoint_probe_register(&__tracepoint_android_vh_vmscan_kswapd_done,
						kswapd_load_stat_end, NULL);
		if (!ret) {
			kswapd_load_stat_entry =
				proc_create("mz_memory/kswapd/kswapd_load_stat",
					    0660, NULL,
					    &proc_kswapd_load_stat_ops);
			if (!kswapd_load_stat_entry)
				printk(KERN_ERR "kswapd_opt: kswapd_load_stat_proc create failed, ENOMEM\n");
		} else {
			tracepoint_probe_unregister(&__tracepoint_mm_vmscan_kswapd_wake,
						    kswapd_load_stat_start,
						    NULL);
		}
	}

	if (ret)
		printk(KERN_ERR "kswapd_opt: kswapd_load_stat vendor_hook regist failed: %d\n",
		       ret);

	printk(KERN_INFO "kswapd_opt: %s init done\n", __func__);

	return 0;
}

static void __exit kswapd_opt_exit(void)
{
	if (alloc_adjust_ctrl_entry) {
		proc_remove(alloc_adjust_ctrl_entry);
		alloc_adjust_ctrl_entry = NULL;
	}

	tracepoint_probe_unregister(&__tracepoint_android_vh_adjust_alloc_flags,
				    alloc_adjust_flags, NULL);
	tracepoint_probe_unregister(&__tracepoint_android_vh_adjust_kvmalloc_flags,
				    kvmalloc_adjust_flags, NULL);
	tracepoint_probe_unregister(&__tracepoint_android_vh_alloc_pages_slowpath,
				    alloc_order_stat, NULL);

	if (kswapd_debug_entry) {
		proc_remove(kswapd_debug_entry);
		kswapd_debug_entry = NULL;
	}

	tracepoint_probe_unregister(&__tracepoint_mm_vmscan_kswapd_wake,
				    kswapd_load_stat_start, NULL);
	tracepoint_probe_unregister(&__tracepoint_android_vh_vmscan_kswapd_done,
				    kswapd_load_stat_end, NULL);

	if (kswapd_load_stat_entry) {
		proc_remove(kswapd_load_stat_entry);
		kswapd_load_stat_entry = NULL;
	}

	printk(KERN_INFO "kswapd_opt: %s exit\n", __func__);
}

module_init(kswapd_opt_init);
module_exit(kswapd_opt_exit);

MODULE_LICENSE("GPL v2");
