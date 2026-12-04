// SPDX-License-Identifier: GPL-2.0-only
/*
 * Meizu page type reclaim optimization
 *
 * Reconstruction of the ROM ramdisk module mz_page_type_reclaim_opt.ko
 * (Meizu 21 / M2461 / SM8650 / 6.1.25).  No source was published; every
 * function body, global object and string below is derived from the ROM
 * machine code (see 07-verify/REBUILD-mz_page_type_reclaim_opt.md).
 *
 * The module hooks android_vh_tune_swappiness() and, for kswapd only
 * (PF_KSWAPD), replaces the swappiness of the current reclaim scan with a
 * value picked from a 3-level table indexed by the amount of page cache
 * currently in the system:
 *
 *   file cache >= threshold[0]  -> swappiness_val[0] (LOW,    40)
 *   file cache >= threshold[1]  -> swappiness_val[1] (MEDIUM, 60)
 *   file cache >= threshold[2]  -> swappiness_val[2] (HIGH,   80)
 *   otherwise                   -> 150
 *
 * Direct reclaim (i.e. everything that is not kswapd) is left to a single
 * tunable, g_direct_swappiness (default 0).
 *
 * Thresholds are picked at load time from total RAM so that only 8 GiB and
 * 12 GiB SKUs are "supported"; anything <= 6 GiB or > 12 GiB keeps the
 * INT_MAX thresholds in effect and kswapd swappiness becomes
 * g_unsupported_kswapd_swappiness (100).
 *
 * procfs:
 *   /proc/mz_memory/page_type_reclaim_opt/direct_reclaim_swappiness (0666)
 *   /proc/mz_memory/page_type_reclaim_opt/kswapd_reclaim_swappiness (0666)
 */

#include <linux/module.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/types.h>
#include <linux/limits.h>
#include <linux/fs.h>
#include <linux/proc_fs.h>
#include <linux/uaccess.h>
#include <linux/string.h>
#include <linux/kstrtox.h>
#include <linux/minmax.h>
#include <linux/mm.h>
#include <linux/mmzone.h>
#include <linux/vmstat.h>
#include <linux/sched.h>
#include <linux/sched/signal.h>
#include <linux/rcupdate.h>
#include <linux/tracepoint.h>
#include <trace/hooks/vmscan.h>

#define MZ_PREFIX	"mz_page_type_reclaim_opt: "

/* Level index for both swappiness_threshold[] and swappiness_val[] */
enum swappiness_lvl {
	SWAPPINESS_LEVEL_LOW,
	SWAPPINESS_LEVEL_MEDIUM,
	SWAPPINESS_LEVEL_HIGH,
	SWAPPINESS_LEVEL_COUNT,
};

/* RAM size class boundaries, in 4 KiB pages (ROM immediates: 0x180000,
 * 0x200000, 0x300000 = 6 / 8 / 12 GiB) */
#define SZ_6G_PAGES	0x180000UL
#define SZ_8G_PAGES	0x200000UL
#define SZ_12G_PAGES	0x300000UL

/* ROM keeps the "unsupported RAM" swappiness as a macro, not an object:
 * .rodata.str1.1+0x2ac prints it and .data/.bss carry no such symbol. */
#define g_unsupported_kswapd_swappiness	100

/* GLOBAL on purpose: the ROM .symtab has these two as GLOBAL objects,
 * declared in this order (ROM .bss: d_mz_memory @+0x00, d_reclaim_opt @+0x08) */
struct proc_dir_entry *d_mz_memory;
struct proc_dir_entry *d_reclaim_opt;

static struct proc_dir_entry *proc_node;	/* .bss+0x10 */
static int g_direct_swappiness;			/* .bss+0x18 */

/* kswapd pid discovered at load time (ROM .data+0x00) */
static int g_kswapd_pid = -1;

/* Active thresholds, in pages (ROM .data+0x04).  INT_MAX = never reached. */
static int swappiness_threshold[SWAPPINESS_LEVEL_COUNT] = {
	INT_MAX, INT_MAX, INT_MAX,
};

/* Swappiness applied for each level (ROM .data+0x10) */
static int swappiness_val[SWAPPINESS_LEVEL_COUNT] = { 40, 60, 80 };

static ssize_t proc_direct_reclaim_swappiness_read(struct file *file,
						   char __user *buf,
						   size_t count, loff_t *ppos)
{
	char kbuf[30] = {0};
	int len;

	len = snprintf(kbuf, sizeof(kbuf), "g_direct_swappiness : %d\n",
		       g_direct_swappiness);

	return simple_read_from_buffer(buf, count, ppos, kbuf, len);
}

static ssize_t proc_direct_reclaim_swappiness_write(struct file *file,
						    const char __user *buf,
						    size_t count, loff_t *ppos)
{
	int val = 0;
	char kbuf[20] = {0};
	size_t size = min(count, sizeof(kbuf) - 1);
	int ret;

	if (copy_from_user(kbuf, buf, size))
		return -EFAULT;

	kbuf[size] = '\0';

	ret = kstrtoint(strim(kbuf), 10, &val);
	if (ret)
		return ret;

	g_direct_swappiness = val;

	return size;
}

/*
 * android_vh_tune_swappiness(swappiness)
 *
 * Called by mm/vmscan.c for every reclaim scan.  Only kswapd gets the page
 * type based value; direct reclaim gets the tunable.
 */
static void set_swappiness(void *data, int *swappiness)
{
	unsigned long file_pages;
	unsigned long lvl;

	/* ROM: mrs x8,SP_EL0 ; ldrb w8,[x8,#0x46] ; tbnz w8,#1
	 * -> task->flags & PF_KSWAPD (0x00020000, bit 17) */
	if (!(current->flags & PF_KSWAPD)) {
		*swappiness = g_direct_swappiness;
		return;
	}

	file_pages = global_node_page_state(NR_ACTIVE_FILE) +
		     global_node_page_state(NR_INACTIVE_FILE);

	/* Unsupported RAM size: <= 6 GiB, or >= 12 GiB.  The ROM emits the
	 * second test as "lsr x10,x10,#20 ; cmp x10,#2 ; b.ls", i.e. total RAM
	 * counted in 4 GiB units (0x300000 pages >> 20 == 3). */
	if (totalram_pages() <= SZ_6G_PAGES ||
	    (totalram_pages() >> 20) > 2) {
		*swappiness = g_unsupported_kswapd_swappiness;
		return;
	}

	if (file_pages >= swappiness_threshold[SWAPPINESS_LEVEL_LOW])
		lvl = SWAPPINESS_LEVEL_LOW;
	else if (file_pages >= swappiness_threshold[SWAPPINESS_LEVEL_MEDIUM])
		lvl = SWAPPINESS_LEVEL_MEDIUM;
	else if (file_pages >= swappiness_threshold[SWAPPINESS_LEVEL_HIGH])
		lvl = SWAPPINESS_LEVEL_HIGH;
	else {
		*swappiness = 150;
		return;
	}

	*swappiness = swappiness_val[lvl];
}

static ssize_t proc_kswapd_reclaim_swappiness_read(struct file *file,
						   char __user *buf,
						   size_t count, loff_t *ppos)
{
	char kbuf[300] = {0};
	int len;

	/* ROM: cmp #0x180000 b.ls -> unsupported ; cmp #0x300000 b.lo -> ok */
	if (totalram_pages() <= SZ_6G_PAGES ||
	    totalram_pages() >= SZ_12G_PAGES) {
		len = snprintf(kbuf, sizeof(kbuf),
			       "unsupport memory size, g_unsupported_kswapd_swappiness : %d\n",
			       g_unsupported_kswapd_swappiness);
	} else if (totalram_pages() <= SZ_8G_PAGES) {
		len = snprintf(kbuf, sizeof(kbuf),
			       "\n\n8GB devices kswapd swappiness configuration:\n"
			       "threshold\tswappiness\n"
			       "%dMB        %d\n%dMB        %d\n%dMB        %d\n\n",
			       swappiness_threshold[SWAPPINESS_LEVEL_LOW] * 4 / 1024,
			       swappiness_val[SWAPPINESS_LEVEL_LOW],
			       swappiness_threshold[SWAPPINESS_LEVEL_MEDIUM] * 4 / 1024,
			       swappiness_val[SWAPPINESS_LEVEL_MEDIUM],
			       swappiness_threshold[SWAPPINESS_LEVEL_HIGH] * 4 / 1024,
			       swappiness_val[SWAPPINESS_LEVEL_HIGH]);
	} else {
		len = snprintf(kbuf, sizeof(kbuf),
			       "\n\n12GB devices kswapd swappiness configuration:\n"
			       "threshold\tswappiness\n"
			       "%dMB        %d\n%dMB        %d\n%dMB        %d\n\n",
			       swappiness_threshold[SWAPPINESS_LEVEL_LOW] * 4 / 1024,
			       swappiness_val[SWAPPINESS_LEVEL_LOW],
			       swappiness_threshold[SWAPPINESS_LEVEL_MEDIUM] * 4 / 1024,
			       swappiness_val[SWAPPINESS_LEVEL_MEDIUM],
			       swappiness_threshold[SWAPPINESS_LEVEL_HIGH] * 4 / 1024,
			       swappiness_val[SWAPPINESS_LEVEL_HIGH]);
	}

	return simple_read_from_buffer(buf, count, ppos, kbuf, len);
}

static ssize_t proc_kswapd_reclaim_swappiness_write(struct file *file,
						    const char __user *buf,
						    size_t count, loff_t *ppos)
{
	char kbuf[200] = {0};
	size_t size;
	char *p;

	/* ROM: count in [2, 200]; the message really is KERN_INFO (\0016),
	 * not KERN_ERR, and "count" is passed to a %d. */
	if (count < 2 || count > sizeof(kbuf)) {
		printk(KERN_INFO MZ_PREFIX "size = %d EINVAL\n", count);
		return -EINVAL;
	}

	size = min(count, sizeof(kbuf) - 1);

	if (copy_from_user(kbuf, buf, size))
		return -EFAULT;

	kbuf[size] = '\0';

	p = strim(kbuf);
	if (!p) {
		printk(KERN_ERR MZ_PREFIX "buff %s is invalid\n", kbuf);
		return -EINVAL;
	}

	sscanf(p, "%d %d %d %d %d %d",
	       &swappiness_threshold[SWAPPINESS_LEVEL_LOW],
	       &swappiness_val[SWAPPINESS_LEVEL_LOW],
	       &swappiness_threshold[SWAPPINESS_LEVEL_MEDIUM],
	       &swappiness_val[SWAPPINESS_LEVEL_MEDIUM],
	       &swappiness_threshold[SWAPPINESS_LEVEL_HIGH],
	       &swappiness_val[SWAPPINESS_LEVEL_HIGH]);

	printk(KERN_INFO MZ_PREFIX "%d %d %d %d %d %d\n",
	       swappiness_threshold[SWAPPINESS_LEVEL_LOW],
	       swappiness_val[SWAPPINESS_LEVEL_LOW],
	       swappiness_threshold[SWAPPINESS_LEVEL_MEDIUM],
	       swappiness_val[SWAPPINESS_LEVEL_MEDIUM],
	       swappiness_threshold[SWAPPINESS_LEVEL_HIGH],
	       swappiness_val[SWAPPINESS_LEVEL_HIGH]);

	/* interface is in MiB, the hook works in pages */
	swappiness_threshold[SWAPPINESS_LEVEL_LOW] <<= 8;
	swappiness_threshold[SWAPPINESS_LEVEL_MEDIUM] <<= 8;
	swappiness_threshold[SWAPPINESS_LEVEL_HIGH] <<= 8;

	return size;
}

static const struct proc_ops proc_direct_reclaim_swappiness_fops = {
	.proc_read	= proc_direct_reclaim_swappiness_read,
	.proc_write	= proc_direct_reclaim_swappiness_write,
};

static const struct proc_ops proc_kswapd_reclaim_swappiness_fops = {
	.proc_read	= proc_kswapd_reclaim_swappiness_read,
	.proc_write	= proc_kswapd_reclaim_swappiness_write,
};

/* per-SKU thresholds, in pages (ROM .rodata+0xc0 / +0xcc) */
static const int swappiness_threshold_8G[SWAPPINESS_LEVEL_COUNT] = {
	524288, 262144, 204800,
};

static const int swappiness_threshold_12G[SWAPPINESS_LEVEL_COUNT] = {
	786432, 460800, 358400,
};

static int __init mz_reclaim_opt_init(void)
{
	struct task_struct *task;
	int ret;

	d_mz_memory = proc_mkdir("mz_memory", NULL);
	if (!d_mz_memory) {
		printk(KERN_ERR MZ_PREFIX "failed to create proc dir mz_memory, already exists\n");
		d_reclaim_opt = proc_mkdir("mz_memory/page_type_reclaim_opt", NULL);
	} else {
		d_reclaim_opt = proc_mkdir("page_type_reclaim_opt", d_mz_memory);
	}
	if (!d_reclaim_opt) {
		printk(KERN_ERR MZ_PREFIX "failed to create proc dir page_type_reclaim_opt\n");
		goto err_remove_mz_memory;
	}

	proc_node = proc_create("direct_reclaim_swappiness", 0666, d_reclaim_opt,
				&proc_direct_reclaim_swappiness_fops);
	if (!proc_node) {
		printk(KERN_ERR MZ_PREFIX "failed to create proc node direct_reclaim_swappiness\n");
		goto err_remove_reclaim_opt;
	}

	proc_node = proc_create("kswapd_reclaim_swappiness", 0666, d_reclaim_opt,
				&proc_kswapd_reclaim_swappiness_fops);
	if (!proc_node) {
		printk(KERN_ERR MZ_PREFIX "failed to create proc node kswapd_reclaim_swappiness\n");
		remove_proc_entry("direct_reclaim_swappiness", d_reclaim_opt);
		goto err_remove_reclaim_opt;
	}

	ret = register_trace_android_vh_tune_swappiness(set_swappiness, NULL);
	if (ret) {
		printk(KERN_ERR MZ_PREFIX "register_trace_android_vh_set_swappiness failed! ret=%d\n",
		       ret);
		goto err_remove_reclaim_opt;
	}

	/* ROM layout: the 8 GiB table copy is the fallthrough, the 12 GiB table
	 * is reached through "total RAM > 8 GiB"; > 12 GiB keeps INT_MAX and
	 * therefore never matches in set_swappiness(). */
	if (totalram_pages() <= SZ_6G_PAGES) {
		/* unsupported: keep the INT_MAX defaults */
	} else if (totalram_pages() <= SZ_8G_PAGES) {
		memcpy(swappiness_threshold, swappiness_threshold_8G,
		       sizeof(swappiness_threshold));
	} else if (totalram_pages() <= SZ_12G_PAGES) {
		memcpy(swappiness_threshold, swappiness_threshold_12G,
		       sizeof(swappiness_threshold));
	}

	rcu_read_lock();
	for_each_process(task) {
		if (!(task->flags & PF_KTHREAD))
			continue;
		if (!strncmp(task->comm, "kswapd0", 7)) {
			g_kswapd_pid = task->pid;
			break;
		}
	}
	rcu_read_unlock();

	printk(KERN_INFO MZ_PREFIX "%s get kswapd pid %d!\n", __func__,
	       g_kswapd_pid);

	return 0;

err_remove_reclaim_opt:
	/* ROM quirk: the sub-directory is removed from d_mz_memory here even
	 * though it was created under d_reclaim_opt (see .init.text+0x160). */
	remove_proc_entry("page_type_reclaim_opt", d_mz_memory);
err_remove_mz_memory:
	remove_proc_entry("mz_memory", NULL);

	return -ENOENT;
}

static void __exit mz_reclaim_opt_exit(void)
{
	unregister_trace_android_vh_tune_swappiness(set_swappiness, NULL);

	remove_proc_entry("direct_reclaim_swappiness", d_reclaim_opt);
	remove_proc_entry("page_type_reclaim_opt", d_mz_memory);
	remove_proc_entry("mz_memory", NULL);

	printk(KERN_INFO MZ_PREFIX "%s succeed!\n", __func__);
}

module_init(mz_reclaim_opt_init);
module_exit(mz_reclaim_opt_exit);

MODULE_DESCRIPTION("Meizu Page Type Reclaim Optimization Driver");
MODULE_AUTHOR("<baihaowen@meizu.com>");
MODULE_LICENSE("GPL");
