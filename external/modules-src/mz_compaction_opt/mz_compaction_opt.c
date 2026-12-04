// SPDX-License-Identifier: GPL-2.0
/*
 * mz_compaction_opt.c - reconstructed from vendor_dlkm/mz_compaction_opt.ko
 *
 * Meizu compaction optimization: a vendor hook on android_vh_extfrag_for_order
 * removes the "trivial" free blocks (MIGRATE_CMA and MIGRATE_HIGHATOMIC) from
 * the zone's fragmentation accounting, and emits a private trace event with
 * the before/after numbers.  A /proc/mz_compaction_opt/enabled switch gates
 * the hook.
 *
 * Facts recovered from the ROM module (names verbatim from .symtab / .BTF):
 *
 *   struct proc_dir_entry *d_compaction_opt   (GLOBAL, .bss+0x00, 8 B)
 *   static struct proc_dir_entry *proc_node   (.bss+0x08, 8 B)
 *   static bool opt_enabled = true            (.data+0x360, 1 B)
 *   static const struct proc_ops proc_opt_enabled_fops   (.rodata+0x50, 96 B)
 *
 * TRACE_EVENT compaction_opt_fix_extrfrag, TRACE_SYSTEM "compaction_opt";
 * see mz_compaction_opt_trace.h.  Every name/format string below is taken
 * verbatim from .rodata.str1.1 (offsets in the report).
 *
 * Evidence for every instruction below is in
 * 07-verify/REBUILD-mz_compaction_opt.md.
 */

#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/types.h>
#include <linux/mm.h>
#include <linux/mmzone.h>
#include <linux/compaction.h>
#include <linux/init.h>
#include <linux/list.h>
#include <linux/proc_fs.h>
#include <linux/spinlock.h>
#include <linux/uaccess.h>

#include <trace/hooks/compaction.h>

/* trace/hooks/compaction.h above hard-defines TRACE_INCLUDE_PATH=trace/hooks. */
#undef TRACE_INCLUDE_PATH
#define TRACE_INCLUDE_PATH MZ_TRACE_INCLUDE_PATH

#define CREATE_TRACE_POINTS
#include "mz_compaction_opt_trace.h"

/*
 * mm/vmstat.c defines this struct at file scope (not in a header).  A local
 * copy gives the exact same type; split-BTF dedup points it at the base BTF
 * entry, so no extra module BTF type is emitted (verified: ROM local BTF has
 * no contig_page_info).
 */
struct contig_page_info {
	unsigned long free_pages;
	unsigned long free_blocks_total;
	unsigned long free_blocks_suitable;
};

static bool opt_enabled = true;
static struct proc_dir_entry *proc_node;
struct proc_dir_entry *d_compaction_opt;

static ssize_t proc_opt_enabled_read(struct file *file, char __user *buf,
				     size_t count, loff_t *ppos)
{
	char tmp[30] = {0};
	int len;

	len = snprintf(tmp, sizeof(tmp), "%s\n",
		       opt_enabled ? "enabled" : "disabed");
	return simple_read_from_buffer(buf, count, ppos, tmp, len);
}

static ssize_t proc_opt_enabled_write(struct file *file,
				      const char __user *buf, size_t count,
				      loff_t *ppos)
{
	char tmp[20] = {0};
	size_t len = min(count, sizeof(tmp) - 1);

	if (copy_from_user(tmp, buf, len))
		return -EFAULT;

	tmp[len] = '\0';
	opt_enabled = tmp[0] != '0';
	printk("%s opt_enabled %d\n", __func__, opt_enabled);

	return len;
}

static const struct proc_ops proc_opt_enabled_fops = {
	.proc_read = proc_opt_enabled_read,
	.proc_write = proc_opt_enabled_write,
};

/*
 * The hook runs right after fill_contig_page_info() in mm/vmstat.c.  CMA and
 * HIGHATOMIC free blocks are not usable for compaction, so they are removed
 * from info->free_pages / info->free_blocks_suitable before extfrag_for_order()
 * computes the index.  Everything is done under zone->lock, once per
 * migration type, exactly as the ROM does.
 */
static void fix_extrfrag_for_order(void *data, void *info,
				   struct zone *zone, unsigned int order)
{
	struct contig_page_info *ci = info;
	unsigned long nr_all_trivial = 0;
	unsigned long nr_high_trivial = 0;
	int i;

	if (!info || !opt_enabled || !populated_zone(zone))
		return;

	for (i = 0; i < MAX_ORDER; i++) {
		struct free_area *area = &zone->free_area[i];
		struct list_head *pos;
		unsigned long flags;
		unsigned long nr_cma = 0;
		unsigned long nr_high = 0;

		if (!area->nr_free)
			continue;

		spin_lock_irqsave(&zone->lock, flags);
		list_for_each(pos, &area->free_list[MIGRATE_CMA])
			nr_cma++;
		spin_unlock_irqrestore(&zone->lock, flags);

		spin_lock_irqsave(&zone->lock, flags);
		list_for_each(pos, &area->free_list[MIGRATE_HIGHATOMIC])
			nr_high++;
		spin_unlock_irqrestore(&zone->lock, flags);

		nr_all_trivial += nr_cma << i;
		nr_all_trivial += nr_high << i;
		nr_high_trivial += (i >= order) ?
				   (nr_cma << (i - order)) : 0;
		nr_high_trivial += (i >= order) ?
				   (nr_high << (i - order)) : 0;
	}

	trace_compaction_opt_fix_extrfrag(zone, ci->free_pages,
					  ci->free_blocks_suitable << order,
					  nr_all_trivial,
					  nr_high_trivial << order, order);

	ci->free_pages -= nr_all_trivial;
	ci->free_blocks_suitable -= nr_high_trivial;
}

static int __init mz_compaction_opt_init(void)
{
	int ret;

	d_compaction_opt = proc_mkdir("mz_compaction_opt", NULL);
	if (!d_compaction_opt) {
		printk(KERN_ERR "mz_compaction_opt: failed to create proc dir d_compaction_opt\n");
		return -ENOENT;
	}

	proc_node = proc_create("enabled", 0666, d_compaction_opt,
				&proc_opt_enabled_fops);
	if (!proc_node) {
		printk(KERN_ERR "mz_compaction_opt: failed to create proc node direct_reclaim_swappiness\n");
		goto out;
	}

	ret = register_trace_android_vh_extfrag_for_order(fix_extrfrag_for_order,
							  NULL);
	if (ret) {
		printk(KERN_ERR "mz_compaction_opt: register_trace_android_vh_extfrag_for_order failed! ret=%d\n",
		       ret);
		goto out;
	}

	return 0;

out:
	remove_proc_entry("mz_compaction_opt", NULL);
	return -ENOENT;
}

static void __exit mz_compaction_opt_exit(void)
{
	unregister_trace_android_vh_extfrag_for_order(fix_extrfrag_for_order,
						      NULL);
	remove_proc_entry("enabled", d_compaction_opt);
	remove_proc_entry("mz_compaction_opt", NULL);
}

module_init(mz_compaction_opt_init);
module_exit(mz_compaction_opt_exit);

MODULE_DESCRIPTION("Meizu Compaction Optimization Driver");
MODULE_AUTHOR("<chao.cheng@xjsd.com>");
MODULE_LICENSE("GPL");
