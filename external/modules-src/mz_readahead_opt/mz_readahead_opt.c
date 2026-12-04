// SPDX-License-Identifier: GPL-2.0-only
/*
 * Meizu readahead optimization
 *
 * Reconstruction of the ROM vendor_dlkm module mz_readahead_opt.ko
 * (Meizu 21 / M2461 / SM8650 / 6.1.25).  No source was published; every
 * function body, global object and string below is derived from the ROM
 * machine code (see 07-verify/REBUILD-mz_readahead_opt.md).
 *
 * Two Android vendor hooks shrink the mmap read-around / readahead window
 * while the system is under memory pressure (free pages below the summed
 * high watermark of all zones), and two procfs nodes expose the knobs:
 *
 *   /proc/mz_readahead_opt/readahead_enable  (0666)  bit0 = enable,
 *                                                    bit1 = count stats
 *   /proc/mz_readahead_opt/readahead_stat    (0444)  hit counters
 *
 * mm/mmzone.c's zone iterators are not exported, so the original module
 * carries its own GLOBAL copies of first_online_pgdat(), next_online_pgdat()
 * and next_zone(); they are reproduced here (the ROM .symtab has them as
 * GLOBAL functions in .text).
 */

#include <linux/module.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/types.h>
#include <linux/fs.h>
#include <linux/proc_fs.h>
#include <linux/uaccess.h>
#include <linux/string.h>
#include <linux/kstrtox.h>
#include <linux/minmax.h>
#include <linux/mm.h>
#include <linux/pagemap.h>
#include <linux/mmzone.h>
#include <linux/vmstat.h>
#include <linux/sched.h>
#include <linux/tracepoint.h>
#include <trace/hooks/mm.h>

/* readahead_enable bits (ROM: tbz #0 / tbnz #1 on the low byte) */
#define RA_ENABLE		0x1
#define RA_STAT			0x2

#define RA_READ_BUF_SIZE	300	/* .text+0x23c: mov w2, #0x12c */
#define RA_WRITE_BUF_SIZE	20	/* .text+0x2f4: cmp x2, #0x13 */
#define RA_STAT_BUF_SIZE	128	/* .text+0x4dc: mov w1, #0x80 */

/* provided by mz_vip_task.ko (ROM depends=mz_vip_task) */
extern bool test_task_vip(struct task_struct *task);

/* GLOBAL on purpose: the ROM .symtab has these three as GLOBAL objects,
 * declared in this order (ROM .bss: cnt @+0x00, cnt @+0x08, d @+0x10) */
atomic_long_t adjust_readaround_cnt;
atomic_long_t adjust_readahead_cnt;
struct proc_dir_entry *d_mz_readahead;

static unsigned long high_wm;			/* .bss+0x18 */
static struct proc_dir_entry *proc_node_enable;	/* .bss+0x20 */
static struct proc_dir_entry *proc_node_stat;	/* .bss+0x28 */
static int readahead_enable = 1;		/* .data+0x00 */

/*
 * The zone iterators from mm/mmzone.c, kept as local GLOBAL copies because
 * the kernel does not export them to modules.
 */
struct pglist_data *first_online_pgdat(void)
{
	return NODE_DATA(first_online_node);
}

struct pglist_data *next_online_pgdat(struct pglist_data *pgdat)
{
	int nid = next_online_node(pgdat->node_id);

	if (nid == MAX_NUMNODES)
		return NULL;
	return NODE_DATA(nid);
}

struct zone *next_zone(struct zone *zone)
{
	struct pglist_data *pgdat = zone->zone_pgdat;

	if (zone < pgdat->node_zones + MAX_NR_ZONES - 1)
		zone++;
	else {
		pgdat = next_online_pgdat(pgdat);
		if (pgdat)
			zone = pgdat->node_zones;
		else
			zone = NULL;
	}
	return zone;
}

/*
 * android_vh_tune_mmap_readaround(ra_pages, pgoff, start, size, async_size)
 *
 * Under memory pressure, shrink the read-around window for non-VIP CFS
 * tasks: start a quarter window earlier, half the size, an eighth async.
 */
static void adjust_readaround(void *data, unsigned int ra_pages,
			      unsigned long offset, unsigned long *start,
			      unsigned int *size, unsigned int *async_size)
{
	if (!(readahead_enable & RA_ENABLE))
		return;

	if (test_task_vip(current))
		return;

	if (current->prio < 100)
		return;

	if (global_zone_page_state(NR_FREE_PAGES) < high_wm) {
		*start = max_t(long, 0, offset - ra_pages / 4);
		*size = ra_pages / 2;
		*async_size = ra_pages / 8;

		if (unlikely(readahead_enable & RA_STAT))
			atomic_long_inc(&adjust_readaround_cnt);
	}
}

/*
 * android_vh_ra_tuning_max_page(ractl, max_page)
 *
 * Same policy for the "optimal IO size" cap used by page-cache readahead:
 * never read more than half of the file's ra_pages.
 */
static void adjust_readahead(void *data, struct readahead_control *ractl,
			     unsigned long *max_pages)
{
	struct file *file;

	if (!(readahead_enable & RA_ENABLE))
		return;

	file = ractl->file;

	if (test_task_vip(current))
		return;

	if (current->prio < 100)
		return;

	if (global_zone_page_state(NR_FREE_PAGES) < high_wm) {
		*max_pages = min_t(long, *max_pages, file->f_ra.ra_pages / 2);

		if (unlikely(readahead_enable & RA_STAT))
			atomic_long_inc(&adjust_readahead_cnt);
	}
}

static ssize_t proc_readahead_enable_read(struct file *file, char __user *buf,
					  size_t count, loff_t *ppos)
{
	char kbuf[RA_READ_BUF_SIZE] = {0};
	int len;

	/* ROM format is ".rodata.str1.1+0x13a"; the odd " stat\t     :" is
	 * reproduced verbatim. */
	len = snprintf(kbuf, sizeof(kbuf),
		       "readahead_enable :0x%x\n func_enable :%s\n stat\t     :%s\n",
		       readahead_enable,
		       readahead_enable & RA_ENABLE ? "TRUE" : "FALSE",
		       readahead_enable & RA_STAT ? "TRUE" : "FALSE");

	return simple_read_from_buffer(buf, count, ppos, kbuf, len);
}

static ssize_t proc_readahead_enable_write(struct file *file,
					   const char __user *buf,
					   size_t count, loff_t *ppos)
{
	int val = 0;
	char kbuf[RA_WRITE_BUF_SIZE] = {0};
	size_t size = min(count, sizeof(kbuf) - 1);
	int ret;

	if (copy_from_user(kbuf, buf, size))
		return -EFAULT;

	kbuf[size] = '\0';

	ret = kstrtoint(strim(kbuf), 10, &val);
	if (ret)
		return ret;

	readahead_enable = val;

	return size;
}

static ssize_t proc_readahead_stat_read(struct file *file, char __user *buf,
					size_t count, loff_t *ppos)
{
	char kbuf[RA_STAT_BUF_SIZE] = {0};
	int len;

	len = snprintf(kbuf, sizeof(kbuf),
		       "adjust_readaround_cnt: %ld\nadjust_readahead_cnt: %ld\n",
		       atomic_long_read(&adjust_readaround_cnt),
		       atomic_long_read(&adjust_readahead_cnt));

	return simple_read_from_buffer(buf, count, ppos, kbuf, len);
}

static const struct proc_ops proc_readahead_enable_fops = {
	.proc_read	= proc_readahead_enable_read,
	.proc_write	= proc_readahead_enable_write,
};

static const struct proc_ops proc_readahead_stat_fops = {
	.proc_read	= proc_readahead_stat_read,
};

static int __init readahead_opt_init(void)
{
	struct zone *zone;
	int ret;

	/* Sum of high watermarks (plus boost) over all online zones. */
	for_each_zone(zone)
		high_wm += high_wmark_pages(zone);

	ret = register_trace_android_vh_tune_mmap_readaround(adjust_readaround,
							    NULL);
	if (ret) {
		printk(KERN_ERR "mz_readahead_opt: register_trace_android_vh_tune_mmap_readaround failed! ret=%d\n",
		       ret);
		return -EINVAL;
	}

	ret = register_trace_android_vh_ra_tuning_max_page(adjust_readahead,
							  NULL);
	if (ret) {
		printk(KERN_ERR "mz_readahead_opt: register_trace_android_vh_ra_tuning_max_page failed! ret=%d\n",
		       ret);
		return -EINVAL;
	}

	d_mz_readahead = proc_mkdir("mz_readahead_opt", NULL);
	if (!d_mz_readahead) {
		printk(KERN_ERR "mz_readahead_opt: failed to create proc dir\n");
		return -ENOENT;
	}

	proc_node_enable = proc_create("readahead_enable", 0666, d_mz_readahead,
				       &proc_readahead_enable_fops);
	if (!proc_node_enable) {
		printk(KERN_ERR "mz_readahead_opt: failed to create proc node readahead_enable\n");
		remove_proc_entry("mz_readahead_opt", NULL);
		return -ENOENT;
	}

	proc_node_stat = proc_create("readahead_stat", 0444, d_mz_readahead,
				     &proc_readahead_stat_fops);
	if (!proc_node_stat) {
		/* ROM says "readahed_stat" (typo kept) */
		printk(KERN_ERR "mz_readahead_opt: failed to create proc node readahed_stat\n");
		remove_proc_entry("mz_readahead_opt", NULL);
		return -ENOENT;
	}

	printk(KERN_INFO "mz_readahead_opt: readahead_opt_init succeed!\n");

	return 0;
}

static void __exit readahead_opt_exit(void)
{
	/* ROM order: max_page hook first, then the read-around hook.  The
	 * original never removes the proc entries (leak kept). */
	unregister_trace_android_vh_ra_tuning_max_page(adjust_readahead, NULL);
	unregister_trace_android_vh_tune_mmap_readaround(adjust_readaround, NULL);

	printk(KERN_INFO "mz_readahead_opt: readahead_opt_exit succeed!\n");
}

module_init(readahead_opt_init);
module_exit(readahead_opt_exit);

MODULE_LICENSE("GPL v2");
