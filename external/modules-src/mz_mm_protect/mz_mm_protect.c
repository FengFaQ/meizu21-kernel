// SPDX-License-Identifier: GPL-2.0
/*
 * mz_mm_protect.c - reconstructed from vendor_dlkm/mz_mm_protect.ko
 *
 * Meizu 21 (M2461 / SM8650 / Flyme 12.6), kernel 6.1.25.
 *
 * "Memcg page type reclaim protect": a memcg whose cgroup name is
 * "mz_protect_filepages" (or "mz_protect_all") keeps its page cache out of
 * reclaim as long as the amount of page cache accounted to it stays below
 * protect_size pages.  Three vendor hooks are used:
 *
 *   android_vh_memcg_filepages_protect(lruvec, type, *skip)
 *        set *skip so the caller puts back the isolated file pages.
 *   android_vh_shrink_node_memcgs(memcg, *skip)
 *        set *skip so shrink_node_memcgs() leaves this memcg alone.
 *   android_vh_memcg_protect_lru_gen_add_folio(type, lrugen, lruvec, seq)
 *        clamp the MGLRU generation of the folio to min_seq[type] + 1.
 *
 * procfs (all 0666), under /proc/mz_memory/mm_protect/:
 *   debug_enable, enable, protect_size
 *
 * All names below are taken verbatim from the ROM .symtab / .BTF; the
 * evidence for every instruction is in 07-verify/REBUILD-mz_mm_protect.md.
 */

#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/memcontrol.h>
#include <linux/mm.h>
#include <linux/mmzone.h>
#include <linux/module.h>
#include <linux/proc_fs.h>
#include <linux/string.h>
#include <linux/types.h>
#include <linux/uaccess.h>
#include <linux/vmstat.h>

#include <trace/hooks/mm.h>
#include <trace/hooks/vmscan.h>

#define MZ_PREFIX "mz_mm_protect: "

/* GLOBAL in the ROM (they end up in .bss at +0x00 and +0x08) */
struct proc_dir_entry *d_mz_memory;
struct proc_dir_entry *d_reclaim_protect;

static int debug_log_enable;
static int mm_protect_enable;
static int protect_size;
static struct proc_dir_entry *proc_node;
static unsigned long protect_count;

static bool is_mm_protect_filepage_cgroup(struct lruvec *lruvec, int type);
static bool is_mm_protect_allpages_cgroup(struct mem_cgroup *memcg);

static ssize_t reclaim_opt_debug_log_switch_read(struct file *file,
						 char __user *buf,
						 size_t count, loff_t *ppos)
{
	char kbuf[32] = {0};
	int len;

	len = snprintf(kbuf, sizeof(kbuf), "debug_log_enable : %d\n",
		       debug_log_enable);

	return simple_read_from_buffer(buf, count, ppos, kbuf, len);
}

static ssize_t reclaim_opt_debug_log_switch_write(struct file *file,
						  const char __user *buf,
						  size_t count, loff_t *ppos)
{
	char kbuf[8] = {0};
	size_t size;
	char *p;

	if (count > sizeof(kbuf)) {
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

	sscanf(p, "%d", &debug_log_enable);
	printk(KERN_INFO MZ_PREFIX "memcg_reclaim_opt_debug_log_write value: %d\n",
	       debug_log_enable);

	return size;
}

static const struct proc_ops proc_reclaim_opt_debug_log = {
	.proc_read = reclaim_opt_debug_log_switch_read,
	.proc_write = reclaim_opt_debug_log_switch_write,
};

static ssize_t reclaim_opt_enable_read(struct file *file, char __user *buf,
				       size_t count, loff_t *ppos)
{
	char kbuf[32] = {0};
	int len;

	len = snprintf(kbuf, sizeof(kbuf), "mm_protect_enable : %d\n",
		       mm_protect_enable);

	return simple_read_from_buffer(buf, count, ppos, kbuf, len);
}

static ssize_t reclaim_opt_enable_write(struct file *file,
					const char __user *buf,
					size_t count, loff_t *ppos)
{
	char kbuf[8] = {0};
	size_t size;
	char *p;

	if (count > sizeof(kbuf)) {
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

	sscanf(p, "%d", &mm_protect_enable);
	printk(KERN_INFO MZ_PREFIX "memcg_reclaim_opt_enable_write value: %d\n",
	       mm_protect_enable);

	return size;
}

static const struct proc_ops proc_reclaim_opt_enable = {
	.proc_read = reclaim_opt_enable_read,
	.proc_write = reclaim_opt_enable_write,
};

static ssize_t reclaim_opt_protect_size_read(struct file *file,
					     char __user *buf,
					     size_t count, loff_t *ppos)
{
	char kbuf[100] = {0};
	int len;

	len = snprintf(kbuf, sizeof(kbuf),
		       "protect_size : %d, protect_count: %lu\n",
		       protect_size << PAGE_SHIFT, protect_count);

	return simple_read_from_buffer(buf, count, ppos, kbuf, len);
}

static ssize_t reclaim_opt_protect_size_write(struct file *file,
					      const char __user *buf,
					      size_t count, loff_t *ppos)
{
	char kbuf[8] = {0};
	size_t size;
	char *p;

	if (count > sizeof(kbuf)) {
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

	sscanf(p, "%d", &protect_size);
	printk(KERN_INFO MZ_PREFIX "memcg_reclaim_opt_write value: %d\n",
	       protect_size);

	return size;
}

static const struct proc_ops proc_reclaim_opt_protect_size = {
	.proc_read = reclaim_opt_protect_size_read,
	.proc_write = reclaim_opt_protect_size_write,
};

/*
 * android_vh_memcg_filepages_protect(lruvec, type, *skip)
 */
static void mm_protect_filepages(void *data, struct lruvec *lruvec, int type,
				 bool *skip)
{
	if (!mm_protect_enable)
		return;

	*skip = is_mm_protect_filepage_cgroup(lruvec, type);
}

/*
 * android_vh_shrink_node_memcgs(memcg, *skip)
 */
static void mm_protect_allpages(void *data, struct mem_cgroup *memcg, bool *skip)
{
	if (!mm_protect_enable)
		return;

	*skip = is_mm_protect_allpages_cgroup(memcg);
}

/*
 * android_vh_memcg_protect_lru_gen_add_folio(type, lrugen, lruvec, seq)
 */
static void android_vh_memcg_protect_lru_gen_add_folio_hander(void *data,
		int type, struct lru_gen_folio *lrugen, struct lruvec *lruvec,
		unsigned long *seq)
{
	struct mem_cgroup *memcg;

	if (!type)
		return;

	if (!mm_protect_enable)
		return;

	memcg = lruvec_memcg(lruvec);
	if (!memcg)
		return;

	if (strcmp(memcg->css.cgroup->kn->name, "mz_protect_filepages"))
		return;

	if (*seq == lrugen->max_seq)
		return;

	*seq = lrugen->min_seq[type] + 1;
}

static bool is_mm_protect_filepage_cgroup(struct lruvec *lruvec, int type)
{
	struct mem_cgroup *memcg;
	unsigned long file_pages;

	if (!type)
		return false;

	memcg = lruvec_memcg(lruvec);
	if (!memcg)
		return false;

	if (unlikely(debug_log_enable))
		trace_printk("%s dev memcg is %s!\n", __func__,
			     memcg->css.cgroup->kn->name);

	if (strcmp(memcg->css.cgroup->kn->name, "mz_protect_filepages"))
		return false;

	file_pages = lruvec_page_state(lruvec, NR_ACTIVE_FILE) +
		     lruvec_page_state(lruvec, NR_INACTIVE_FILE);
	if (file_pages > protect_size)
		return false;

	protect_count++;

	return true;
}

static bool is_mm_protect_allpages_cgroup(struct mem_cgroup *memcg)
{
	if (!memcg)
		return false;

	if (unlikely(debug_log_enable))
		trace_printk("%s dev memcg is %s!\n", __func__,
			     memcg->css.cgroup->kn->name);

	return !strcmp(memcg->css.cgroup->kn->name, "mz_protect_all");
}

static int __init mz_mm_protect_init(void)
{
	int ret;

	debug_log_enable = 0;
	mm_protect_enable = 1;
	protect_size = 25600;

	d_mz_memory = proc_mkdir("mz_memory", NULL);
	if (!d_mz_memory) {
		printk(KERN_ERR MZ_PREFIX
		       "failed to create proc dir mz_memory, already exists\n");
		d_reclaim_protect = proc_mkdir("mz_memory/mm_protect", NULL);
	} else {
		d_reclaim_protect = proc_mkdir("mm_protect", d_mz_memory);
	}
	if (!d_reclaim_protect) {
		printk(KERN_ERR MZ_PREFIX
		       "failed to create proc dir page_type_reclaim_opt\n");
		goto out_mz_memory;
	}

	proc_node = proc_create("debug_enable", 0666, d_reclaim_protect,
				&proc_reclaim_opt_debug_log);
	if (!proc_node) {
		printk(KERN_ERR MZ_PREFIX
		       "failed to create proc node to enable debug log\n");
		goto out_reclaim_dir;
	}

	proc_node = proc_create("enable", 0666, d_reclaim_protect,
				&proc_reclaim_opt_enable);
	if (!proc_node) {
		printk(KERN_ERR MZ_PREFIX "failed to create proc node enable\n");
		goto out_debug_enable;
	}

	proc_node = proc_create("protect_size", 0666, d_reclaim_protect,
				&proc_reclaim_opt_protect_size);
	if (!proc_node) {
		printk(KERN_ERR MZ_PREFIX
		       "failed to create proc node protect size\n");
		goto out_enable;
	}

	ret = register_trace_android_vh_memcg_filepages_protect(
			mm_protect_filepages, NULL);
	if (ret) {
		printk(KERN_ERR MZ_PREFIX
		       "register_trace_android_vh_memcg_filepages_protect failed! ret=%d\n",
		       ret);
		goto out_proc_nodes;
	}

	ret = register_trace_android_vh_shrink_node_memcgs(mm_protect_allpages,
							   NULL);
	if (ret) {
		printk(KERN_ERR MZ_PREFIX
		       "register_trace_android_vh_shrink_node_memcgs failed! ret=%d\n",
		       ret);
		goto out_proc_nodes;
	}

	ret = register_trace_android_vh_memcg_protect_lru_gen_add_folio(
			android_vh_memcg_protect_lru_gen_add_folio_hander, NULL);
	if (ret) {
		printk(KERN_ERR MZ_PREFIX
		       "register_trace_android_vh_memcg_protect_lru_gen_add_folio failed! ret=%d\n",
		       ret);
		goto out_proc_nodes;
	}

	return 0;

out_proc_nodes:
	remove_proc_entry("protect_size", d_reclaim_protect);
out_enable:
	remove_proc_entry("enable", d_reclaim_protect);
out_debug_enable:
	remove_proc_entry("debug_enable", d_reclaim_protect);
out_reclaim_dir:
	remove_proc_entry("mm_protect", d_mz_memory);
out_mz_memory:
	remove_proc_entry("mz_memory", NULL);
	return -ENOENT;
}

static void __exit mz_mm_protect_exit(void)
{
	unregister_trace_android_vh_memcg_filepages_protect(mm_protect_filepages,
							    NULL);
	unregister_trace_android_vh_shrink_node_memcgs(mm_protect_allpages, NULL);
	unregister_trace_android_vh_memcg_protect_lru_gen_add_folio(
			android_vh_memcg_protect_lru_gen_add_folio_hander, NULL);

	remove_proc_entry("protect_size", d_reclaim_protect);
	remove_proc_entry("enable", d_reclaim_protect);
	remove_proc_entry("debug_enable", d_reclaim_protect);
	remove_proc_entry("mm_protect", d_mz_memory);
	remove_proc_entry("mz_memory", NULL);

	printk(KERN_INFO MZ_PREFIX "%s succeed!\n", __func__);
}

module_init(mz_mm_protect_init);
module_exit(mz_mm_protect_exit);

MODULE_DESCRIPTION("Meizu Memcg Page Type Reclaim Protect Driver");
MODULE_AUTHOR("<bsp@meizu.com>");
MODULE_LICENSE("GPL");
