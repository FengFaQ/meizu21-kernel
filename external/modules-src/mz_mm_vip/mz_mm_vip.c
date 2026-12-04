// SPDX-License-Identifier: GPL-2.0
/*
 * mz_mm_vip.c - reconstructed from vendor_dlkm/mz_mm_vip.ko
 *
 * Meizu "Memory VIP" tuning.  Four Android vendor hooks promote page
 * allocations for VIP tasks (as reported by mz_vip_task.ko) and keep
 * statistics that are exported through /proc/mz_mm_vip/vip_stat; the global
 * on/off word is exposed through /proc/mz_mm_vip/vip_enable.
 *
 * Facts recovered from the ROM module (all names below are taken verbatim from
 * its .symtab / .BTF / .rodata.str1.1):
 *
 *   static int mm_vip_enable = 3                (.data, 4 B)
 *   d_mz_mm_vip                                 (GLOBAL, .bss, struct proc_dir_entry *)
 *   proc_node_enable, proc_node_stat            (LOCAL, .bss)
 *   proc_vip_mm_enable_fops, proc_vip_mm_stat_fops  (.rodata, 96 B each)
 *   unsigned long counters + atomic64 add/sub   (.bss, 0xa8 B before procs)
 *
 *   mm_vip_alloc_harder       -> android_vh_mm_vip_alloc_harder
 *   mm_vip_kvmalloc           -> android_vh_mm_vip_kvmalloc
 *   mm_vip_alloc_harder_stat  -> android_vh_mm_vip_alloc_harder_stat
 *   mm_vip_alloc_stat_cost    -> android_vh_alloc_pages_slowpath
 *
 * test_task_vip() is provided by mz_vip_task.ko (EXPORT_SYMBOL_GPL).
 *
 * Evidence for every instruction below is in 07-verify/REBUILD-mz_mm_vip.md.
 */

#include <linux/atomic.h>
#include <linux/fs.h>
#include <linux/gfp.h>
#include <linux/interrupt.h>
#include <linux/jiffies.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/proc_fs.h>
#include <linux/sched.h>
#include <linux/sched/prio.h>
#include <linux/string.h>
#include <linux/types.h>
#include <linux/uaccess.h>

#include <trace/hooks/mm.h>

/* Provided by mz_vip_task.ko: is this task a VIP task? */
extern bool test_task_vip(struct task_struct *task);

/* mm_vip_enable bits (bit0 = alloc_harder, bit1 = kvmalloc, bit2 = statistics) */
#define MM_VIP_ALLOC_HARDER_EN	(1 << 0)
#define MM_VIP_KVMALLOC_EN	(1 << 1)
#define MM_VIP_STAT_EN		(1 << 2)

#define MM_VIP_PGALLOC_NR	4

static int mm_vip_enable = 3;

unsigned long false_allocstall_count;
atomic_long_t all_slowpath_count;
atomic_long_t vip_allocstall_count;
atomic_long_t vip_allocstall_count2;
atomic_long_t vip_alloc_harder_promote_count;
atomic_long_t vip_alloc_harder_promote_count2;
atomic_long_t vip_kvmalloc_promote_count;
atomic_long_t vip_kvmalloc_promote_count2;
atomic_long_t vip_slowpath_pgalloc_count[MM_VIP_PGALLOC_NR];
atomic_long_t vip_slowpath_pgalloc_cost[MM_VIP_PGALLOC_NR];
atomic_long_t vip_slowpath_pgalloc_cost_us[MM_VIP_PGALLOC_NR];
atomic_long_t vip_allocstall_max_cost_us;

struct proc_dir_entry *d_mz_mm_vip;
static struct proc_dir_entry *proc_node_enable;
static struct proc_dir_entry *proc_node_stat;

static ssize_t proc_mm_vip_enable_read(struct file *file, char __user *buf,
				       size_t count, loff_t *ppos)
{
	char tmp[300] = {0};
	int len;

	len = snprintf(tmp, sizeof(tmp),
		       "mm_vip_enable :0x%x\n alloc_harder :%s\n vmalloc      :%s\n stat\t      :%s\n",
		       mm_vip_enable,
		       mm_vip_enable & MM_VIP_ALLOC_HARDER_EN ? "TRUE" : "FALSE",
		       mm_vip_enable & MM_VIP_KVMALLOC_EN ? "TRUE" : "FALSE",
		       mm_vip_enable & MM_VIP_STAT_EN ? "TRUE" : "FALSE");
	return simple_read_from_buffer(buf, count, ppos, tmp, len);
}

static ssize_t proc_mm_vip_enable_write(struct file *file,
					const char __user *buf, size_t count,
					loff_t *ppos)
{
	char tmp[20] = {0};
	size_t len = min(count, sizeof(tmp) - 1);
	int val = 0;
	int ret;

	if (copy_from_user(tmp, buf, len))
		return -EFAULT;

	tmp[len] = '\0';
	ret = kstrtoint(strim(tmp), 10, &val);
	if (ret)
		return ret;

	mm_vip_enable = val;
	return len;
}

static ssize_t proc_mm_vip_stat_read(struct file *file, char __user *buf,
				     size_t count, loff_t *ppos)
{
	char tmp[600] = {0};
	long pgalloc_count = 0;
	long pgalloc_cost = 0;
	long pgalloc_cost_us = 0;
	long pgalloc_cost_avg;
	int i, len;

	for (i = 0; i < MM_VIP_PGALLOC_NR; i++) {
		pgalloc_count += atomic_long_read(&vip_slowpath_pgalloc_count[i]);
		pgalloc_cost += atomic_long_read(&vip_slowpath_pgalloc_cost[i]);
		pgalloc_cost_us += atomic_long_read(&vip_slowpath_pgalloc_cost_us[i]);
	}

	pgalloc_cost_avg = pgalloc_count ? pgalloc_cost / pgalloc_count : 0;

	len = snprintf(tmp, sizeof(tmp),
		       "vip_allocstall_count \t        : %ld\n"
		       "all_allocstall_count \t        : %ld\n"
		       "vip_alloc_harder_promote_count  : %ld\n"
		       "vip_alloc_harder_promote_count2 : %ld\n"
		       "vip_kvmalloc_promote_count      : %ld\n"
		       "vip_kvmalloc_promote_count_r    : %ld\n"
		       "all_slowpath_count\t        : %ld\n"
		       "vip_slowpath_pgalloc_count      : %ld\n"
		       "vip_slowpath_pgalloc_cost       : %ld ms\n"
		       "vip_slowpath_pgalloc_cost_us    : %ld us\n"
		       "vip_slowpath_pgalloc_cost_avg   : %ld ms\n"
		       "vip_allocstall_max_cost_us      : %ld us\n",
		       atomic_long_read(&vip_allocstall_count),
		       atomic_long_read(&vip_allocstall_count2),
		       atomic_long_read(&vip_alloc_harder_promote_count),
		       atomic_long_read(&vip_alloc_harder_promote_count2),
		       atomic_long_read(&vip_kvmalloc_promote_count),
		       atomic_long_read(&vip_kvmalloc_promote_count2),
		       atomic_long_read(&all_slowpath_count),
		       pgalloc_count, pgalloc_cost, pgalloc_cost_us,
		       pgalloc_cost_avg,
		       atomic_long_read(&vip_allocstall_max_cost_us));
	return simple_read_from_buffer(buf, count, ppos, tmp, len);
}

static void mm_vip_alloc_harder(void *data, gfp_t gfp,
				unsigned int *alloc_flags, int *vip_alloc_harder)
{
	if (mm_vip_enable & MM_VIP_STAT_EN)
		atomic_long_inc(&vip_alloc_harder_promote_count2);

	if (!(gfp & __GFP_DIRECT_RECLAIM))
		return;

	if (in_interrupt())
		return;

	if (!(mm_vip_enable & MM_VIP_ALLOC_HARDER_EN))
		return;

	if (!test_task_vip(current))
		return;

	*vip_alloc_harder = 1;

	if (mm_vip_enable & MM_VIP_STAT_EN)
		atomic_long_inc(&vip_alloc_harder_promote_count);
}

static void mm_vip_kvmalloc(void *data, gfp_t *gfp)
{
	if (!(*gfp & __GFP_DIRECT_RECLAIM))
		return;

	if (!(mm_vip_enable & MM_VIP_KVMALLOC_EN))
		return;

	if (current->prio >= MAX_RT_PRIO) {
		if (!test_task_vip(current))
			return;
	}

	if (mm_vip_enable & MM_VIP_STAT_EN) {
		if (!(*gfp & __GFP_KSWAPD_RECLAIM))
			atomic_long_inc(&vip_kvmalloc_promote_count2);
	}

	*gfp = (*gfp & ~__GFP_RECLAIM) | __GFP_KSWAPD_RECLAIM;

	if (mm_vip_enable & MM_VIP_STAT_EN)
		atomic_long_inc(&vip_kvmalloc_promote_count);
}

static void mm_vip_alloc_harder_stat(void *data, unsigned int alloc_flags,
				     unsigned long alloc_start,
				     unsigned int order)
{
	int idx;

	if (!(mm_vip_enable & MM_VIP_STAT_EN))
		return;

	atomic_long_inc(&vip_allocstall_count2);

	if (!test_task_vip(current))
		return;

	atomic_long_inc(&vip_allocstall_count);

	idx = min_t(unsigned int, order, MM_VIP_PGALLOC_NR - 1);
	atomic_long_inc(&vip_slowpath_pgalloc_count[idx]);
}

static void mm_vip_alloc_stat_cost(void *data, gfp_t gfp, unsigned int order,
				   unsigned long alloc_start)
{
	int idx;

	if (!(mm_vip_enable & MM_VIP_STAT_EN))
		return;

	atomic_long_inc(&all_slowpath_count);

	if (!test_task_vip(current))
		return;

	idx = min_t(unsigned int, order, MM_VIP_PGALLOC_NR - 1);
	atomic_long_add(jiffies_to_msecs(jiffies - alloc_start),
			&vip_slowpath_pgalloc_cost[idx]);
	atomic_long_inc(&vip_slowpath_pgalloc_count[idx]);
}

static const struct proc_ops proc_vip_mm_enable_fops = {
	.proc_read = proc_mm_vip_enable_read,
	.proc_write = proc_mm_vip_enable_write,
};

static const struct proc_ops proc_vip_mm_stat_fops = {
	.proc_read = proc_mm_vip_stat_read,
};

static int __init mz_mm_vip_init(void)
{
	int ret;

	d_mz_mm_vip = proc_mkdir("mz_mm_vip", NULL);
	if (!d_mz_mm_vip) {
		pr_err("mz_mm_vip: failed to create proc dir mz_memory\n");
		return -ENOENT;
	}

	proc_node_enable = proc_create("vip_enable", 0666, d_mz_mm_vip,
				       &proc_vip_mm_enable_fops);
	if (!proc_node_enable) {
		pr_err("mz_mm_vip: failed to create proc node vip_enable\n");
		goto err_dir;
	}

	proc_node_stat = proc_create("vip_stat", 0444, d_mz_mm_vip,
				     &proc_vip_mm_stat_fops);
	if (!proc_node_stat) {
		pr_err("mz_mm_vip: failed to create proc node vip_stat\n");
		goto err_dir;
	}

	ret = register_trace_android_vh_mm_vip_alloc_harder(mm_vip_alloc_harder,
							    NULL);
	if (ret) {
		pr_err("mz_mm_vip: register_trace_android_vh_mm_vip_alloc_harder failed! ret=%d\n",
		       ret);
		goto err_enable;
	}

	ret = register_trace_android_vh_mm_vip_kvmalloc(mm_vip_kvmalloc, NULL);
	if (ret) {
		pr_err("mz_mm_vip: register_trace_android_vh_mm_vip_kvmalloc failed! ret=%d\n",
		       ret);
		goto err_enable;
	}

	ret = register_trace_android_vh_mm_vip_alloc_harder_stat(mm_vip_alloc_harder_stat,
								 NULL);
	if (ret) {
		pr_err("mz_mm_vip: register_trace_android_vh_mm_vip_alloc_harder_stat failed! ret=%d\n",
		       ret);
		goto err_enable;
	}

	ret = register_trace_android_vh_alloc_pages_slowpath(mm_vip_alloc_stat_cost,
							     NULL);
	if (ret) {
		pr_err("mz_mm_vip: register_trace_android_vh_alloc_pages_slowpath failed! ret=%d\n",
		       ret);
		goto err_enable;
	}

	return 0;

err_enable:
	remove_proc_entry("vip_enable", d_mz_mm_vip);
err_dir:
	remove_proc_entry("mz_mm_vip", NULL);
	return -ENOENT;
}

static void __exit mz_mm_vip_exit(void)
{
	unregister_trace_android_vh_mm_vip_alloc_harder(mm_vip_alloc_harder, NULL);
	unregister_trace_android_vh_mm_vip_kvmalloc(mm_vip_kvmalloc, NULL);
	unregister_trace_android_vh_mm_vip_alloc_harder_stat(mm_vip_alloc_harder_stat,
							     NULL);
	unregister_trace_android_vh_alloc_pages_slowpath(mm_vip_alloc_stat_cost, NULL);

	remove_proc_entry("vip_enabled", d_mz_mm_vip);
	remove_proc_entry("vip_stat", d_mz_mm_vip);
	remove_proc_entry("mz_mm_vip", NULL);

	pr_info("mz_mm_vip: %s succeed!\n", __func__);
}

module_init(mz_mm_vip_init);
module_exit(mz_mm_vip_exit);

MODULE_DESCRIPTION("Meizu Memory VIP Driver");
MODULE_LICENSE("GPL v2");
