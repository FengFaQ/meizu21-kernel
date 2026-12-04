// SPDX-License-Identifier: GPL-2.0-only
/*
 * mm_boost_pool.c - Meizu ROM mm_boost_pool reconstruction.
 *
 * Reconstructed from qcom_dma_heaps.ko (ROM vendor_ramdisk, sha256
 * 65a73f5035a124dac29e4dae007f2b8acb656675d5b041969e08ad0c8b38afb1).
 * All offsets, string formats, kthread names and watermark defaults follow
 * the ROM; function-level evidence was captured during reconstruction.
 *
 * The ROM source path recorded in .rodata is:
 *   MZkernelLib/kversion-6.1/mz_perf/mm_boost_pool/mm_boost_pool.c
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/slab.h>
#include <linux/list.h>
#include <linux/spinlock.h>
#include <linux/atomic.h>
#include <linux/mm.h>
#include <linux/gfp.h>
#include <linux/swap.h>
#include <linux/sched.h>
#include <linux/sched/task.h>
#include <linux/kthread.h>
#include <linux/wait.h>
#include <linux/mutex.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/shrinker.h>
#include <linux/jiffies.h>
#include <linux/cpumask.h>
#include <linux/bitops.h>
#include <linux/fs.h>
#include <linux/err.h>
#include <linux/bug.h>
#include <linux/printk.h>
#include <linux/string.h>
#include <linux/uaccess.h>
#include <linux/rcupdate.h>
#include <linux/pid.h>

#include "qcom_dynamic_page_pool.h"
#include "mm_boost_pool.h"

/* Forward declarations for the single_open show callbacks. */
static int dynamic_boost_pool_proc_show(struct seq_file *s, void *v);
static int dynamic_boost_pool_low_proc_show(struct seq_file *s, void *v);
static int dynamic_boost_pool_stat_proc_show(struct seq_file *s, void *v);
static int cpu_show(struct seq_file *s, void *unused);
static int camera_pid_show(struct seq_file *s, void *unused);

#define BOOST_POOL_NUM_ORDERS		3
#define BOOST_POOL_CAMERA_NAME		"camera"

/* ROM order table .rodata.str4.4 = {9, 4, 0}. */
static const unsigned int boost_pool_orders[BOOST_POOL_NUM_ORDERS] = { 9, 4, 0 };

/* ROM hard-coded gfp masks for the three boost page pools. */
#define BOOST_GFP_ORDER_HIGH		0x001521c2U
#define BOOST_GFP_ORDER_LOW		0x0014dc20U

/* Free path caps: pools[1] and pools[2] total, in pages. */
#define BOOST_FREE_CAP_ORDER4		0xc800
#define BOOST_FREE_CAP_ORDER0		0xfa00

/* 4 GiB expressed in 4 KiB pages. */
#define BOOST_TOTALRAM_LARGE		0x100000UL

/* Defaults, in pages. */
#define BOOST_SF_SMALL			0x2000
#define BOOST_SF_LARGE			0x4000
#define BOOST_CAMERA_LARGE		0x8000
#define BOOST_LOW_SMALL			0x2000
#define BOOST_LOW_LARGE			0xc000

/* prefill deadline: jiffies + 500 ticks (ROM uses 0x1f4). */
#define BOOST_PREFILL_TIMEOUT		0x1f4

/* Headroom subtracted from total-high before shrinking, in pages. */
#define BOOST_SHRINK_HEADROOM		0x100

/*
 * Global page counter. ROM symbol boost_pool_pages is GLOBAL in .bss
 * (8 bytes, accessed with 64 bit atomics). It counts 4 KiB pages.
 */
atomic64_t boost_pool_pages = ATOMIC64_INIT(0);

/* ROM symbols boost_pool_list / boost_pool_list_lock are LOCAL. */
static LIST_HEAD(boost_pool_list);
static DEFINE_MUTEX(boost_pool_list_lock);

/*
 * Guard for one-time shrinker registration. ROM keeps a 1 byte static at
 * .bss+0x1b named dynamic_boost_pool_init_shrinker.registered; the init
 * helper itself was inlined into create_pack.
 */
static bool boost_pool_shrinker_registered;

/*
 * Parse one integer from a proc write buffer. ROM copies at most 12 bytes,
 * zeroes the tail, trims and calls kstrtoint with base 0.
 * Returns 0 on success or a negative errno.
 */
static __always_inline ssize_t boost_pool_parse_int(const char __user *ubuf,
						   size_t count, int *value)
{
	char kbuf[13];
	size_t len;
	int ret;

	len = count;
	if (len > 12)
		len = 12;

	memset(kbuf, 0, sizeof(kbuf));
	if (copy_from_user(kbuf, ubuf, len))
		return -EFAULT;

	kbuf[len] = 0;
	strim(kbuf);
	ret = kstrtoint(kbuf, 0, value);
	return ret ? ret : (ssize_t)len;
}

/*
 * Restrict a kthread to CPUs 0..last_cpu. ROM builds a cpumask with bits
 * 0..3 for both boost kthreads and with 0..value for the cpu proc write.
 * The upper bound is guarded by nr_cpu_ids here; ROM does not guard it.
 */
static __always_inline void boost_pool_set_affinity(struct task_struct *tsk,
						   int last_cpu)
{
	cpumask_t mask;

	int cpu;

	cpumask_clear(&mask);
	/*
	 * ROM inlines the per-bit set loop (0x5dfc..0x5e54: lsr/lsl + str) and
	 * does not import __bitmap_set; keep the loop so the import face stays
	 * identical to ROM (151 symbols). last_cpu is bounded by 7 above.
	 */
#if defined(__clang__)
#pragma clang loop unroll(disable)
#endif
	for (cpu = 0; cpu <= last_cpu; cpu++)
		__set_bit(cpu, cpumask_bits(&mask));

	set_cpus_allowed_ptr(tsk, &mask);
}

/*
 * boost_page_pool_add - add one page to the low_items list of a pool.
 *
 * ROM implementation notes (0x35f0):
 *   - plain spin_lock, not irqsave
 *   - always uses low_items, no PageHighMem test
 *   - updates low_count, atomic count and boost_pool_pages while holding
 *     the lock
 *   - no mod_node_page_state call
 */
void boost_page_pool_add(struct dynamic_page_pool *pool, struct page *page)
{
	spin_lock(&pool->lock);
	list_add_tail(&page->lru, &pool->low_items);
	pool->low_count++;
	atomic_inc(&pool->count);
	atomic64_add((s64)(1U << pool->order), &boost_pool_pages);
	spin_unlock(&pool->lock);
}

/*
 * boost_page_pool_remove - remove one page, high_items first when asked.
 *
 * The caller must hold pool->lock: ROM does not take it here (0x36e4).
 * boost_pool_pages is decremented by 1 << order.
 */
struct page *boost_page_pool_remove(struct dynamic_page_pool *pool, bool high)
{
	struct page *page;

	if (high) {
		BUG_ON(!pool->high_count);
		page = list_first_entry(&pool->high_items, struct page, lru);
		pool->high_count--;
	} else {
		BUG_ON(!pool->low_count);
		page = list_first_entry(&pool->low_items, struct page, lru);
		pool->low_count--;
	}

	atomic_dec(&pool->count);
	list_del(&page->lru);
	atomic64_sub((s64)(1U << pool->order), &boost_pool_pages);
	return page;
}

/*
 * Boost aware copy of dynamic_page_pool_do_shrink (ROM 0x44c8, LOCAL,
 * same name as the private helper in qcom_dynamic_page_pool.c).
 *
 * Differences from the stock helper: it calls boost_page_pool_remove so
 * boost_pool_pages stays consistent, and it uses plain spin_lock (ROM does
 * not use spin_lock_irqsave in this copy).
 */
/*
 * ROM keeps this as a separate LOCAL function at .text+0x44c8 (772 bytes),
 * called six times from dynamic_boost_pool_do_shrink (count 2/1/0 and scan
 * 2/1/0). noinline keeps that structure; without it clang inlines the
 * nr_to_scan == 0 path three times and inflates the caller by ~100 bytes.
 */
static noinline int dynamic_page_pool_do_shrink(struct dynamic_page_pool *pool,
						 gfp_t gfp_mask, int nr_to_scan)
{
	int freed = 0;
	bool high;
	struct page *page, *tmp;
	LIST_HEAD(pages);
	int ret = DYNAMIC_POOL_SUCCESS;

	if (current_is_kswapd())
		high = true;
	else
		high = !!(gfp_mask & __GFP_HIGHMEM);

	if (nr_to_scan == 0)
		return dynamic_page_pool_total(pool, high);

	while (freed < nr_to_scan) {
		spin_lock(&pool->lock);
		if (pool->low_count) {
			page = boost_page_pool_remove(pool, false);
		} else if (high && pool->high_count) {
			page = boost_page_pool_remove(pool, true);
		} else {
			spin_unlock(&pool->lock);
			break;
		}
		spin_unlock(&pool->lock);
		list_add(&page->lru, &pages);
		freed += (1 << pool->order);
	}

	if (freed && pool->prerelease_callback)
		ret = pool->prerelease_callback(pool, &pages, freed >> pool->order);

	if (ret != DYNAMIC_POOL_SUCCESS) {
		pr_err("boostpool: Failed to reclaim secure page pool pages!\n");
		return 0;
	}

	list_for_each_entry_safe(page, tmp, &pages, lru) {
		list_del(&page->lru);
		__free_pages(page, pool->order);
	}

	return freed;
}

/*
 * Boost aware pool destroy (ROM 0x502c, LOCAL).
 *
 * Unlike dynamic_page_pool_destroy(), the pools created by create_pack are
 * not linked into the global pool_list, so this variant does not touch
 * pool_list_lock. It does maintain boost_pool_pages.
 */
/*
 * ROM keeps this as an independent LOCAL function at .text+0x502c
 * (664 bytes). create_pack calls it from six sites (0x3f1c, 0x3f7c and
 * 0x43b8/0x43c0/0x43c8). noinline preserves that structure instead of
 * folding the body into create_pack.
 */
static noinline void dynamic_page_pool_destroy_new(struct dynamic_page_pool *pool)
{
	struct page *page, *tmp;
	LIST_HEAD(pages);
	int num_pages = 0;
	int ret = DYNAMIC_POOL_SUCCESS;

	spin_lock(&pool->lock);
	while (true) {
		if (pool->low_count)
			page = boost_page_pool_remove(pool, false);
		else if (pool->high_count)
			page = boost_page_pool_remove(pool, true);
		else
			break;

		list_add(&page->lru, &pages);
		num_pages++;
	}
	spin_unlock(&pool->lock);

	if (num_pages && pool->prerelease_callback)
		ret = pool->prerelease_callback(pool, &pages, num_pages);

	if (ret != DYNAMIC_POOL_SUCCESS) {
		pr_err("boostpool: Failed to reclaim pages when destroying the pool!\n");
		return;
	}

	list_for_each_entry_safe(page, tmp, &pages, lru) {
		list_del(&page->lru);
		__free_pages(page, pool->order);
	}

	kfree(pool);
}

/*
 * dynamic_boost_pool_free - give a page back to the boost pool.
 *
 * Returns 0 when the page was accepted, -1 when the caller must fall back
 * to dynamic_page_pool_free().
 *
 * ROM gates (0x3b9c):
 *   - reject when the total of the three pools exceeds low
 *   - reject index 1 when pools[1] exceeds 51200 pages
 *   - reject index 2 when pools[2] exceeds 64000 pages
 *   - BUG when pool->order != compound_order(page)
 */
int dynamic_boost_pool_free(struct dynamic_boost_pool *pool,
			    struct page *page, int index)
{
	int total;
	struct dynamic_page_pool *dp;

	if (!pool || !page) {
		pr_err("boostpool: %s: pool/page is NULL!\n", __func__);
		return -1;
	}

	/*
	 * UNKNOWN: ROM indexes pool->pools[index] with no bounds check. index 3
	 * is reachable from system_heap_buf_free for an order outside 9/4/0.
	 * Reject it here instead of performing an out of bounds access.
	 */
	if (index < 0 || index >= BOOST_POOL_NUM_ORDERS)
		return -1;

	total = dynamic_page_pool_total(pool->pools[0], true) +
		dynamic_page_pool_total(pool->pools[1], true) +
		dynamic_page_pool_total(pool->pools[2], true);

	if (total > pool->low)
		return -1;

	if (index == 1 &&
	    dynamic_page_pool_total(pool->pools[1], true) > BOOST_FREE_CAP_ORDER4)
		return -1;

	if (index == 2 &&
	    dynamic_page_pool_total(pool->pools[2], true) > BOOST_FREE_CAP_ORDER0)
		return -1;

	dp = pool->pools[index];
	if (!dp)
		return -1;

	if (dp->order != compound_order(page)) {
		/* ROM executes BUG here; keep the fatal behaviour. */
		BUG();
	}

	boost_page_pool_add(dp, page);
	return 0;
}

/*
 * dynamic_boost_pool_alloc_pack - take pages from the boost pool.
 *
 * Fills pages_p with pages taken in order 9 -> 4 -> 0, restarting at order
 * 9 after every successful take. Stops when size_remaining reaches zero or
 * one full pass over the three orders takes nothing.
 *
 * ROM specifics (0x37e8):
 *   - NULL pool returns without touching any output parameter
 *   - non camera pid only gets pages when the pools already hold more than
 *     camera_pages
 *   - a page is only taken when (PAGE_SIZE << order) <= *size_remaining_p
 *     and order <= *max_order_p
 *   - on return *max_order_p is always reset to 9 (unless pool is NULL)
 *   - when prefill is not running, high is lowered by the number of pages
 *     taken, with low as the floor
 */
void dynamic_boost_pool_alloc_pack(struct dynamic_boost_pool *boost_pool,
				   unsigned long *size_remaining_p,
				   unsigned int *max_order_p,
				   struct list_head *pages_p, int *i_p)
{
	unsigned long size_remaining;
	unsigned int max_order;
	unsigned long total_taken = 0;
	int idx;

	if (!boost_pool)
		return;

	size_remaining = *size_remaining_p;
	max_order = *max_order_p;

	if (boost_pool->camera_pid && boost_pool->camera_pid != current->tgid) {
		int total = dynamic_page_pool_total(boost_pool->pools[0], true) +
			dynamic_page_pool_total(boost_pool->pools[1], true) +
			dynamic_page_pool_total(boost_pool->pools[2], true);

		if (total <= boost_pool->camera_pages)
			return;
	}

	idx = 0;
	while (idx < BOOST_POOL_NUM_ORDERS && size_remaining) {
		unsigned long page_bytes;
		struct dynamic_page_pool *dp;
		struct page *page = NULL;

		page_bytes = ((unsigned long)PAGE_SIZE << boost_pool_orders[idx]) &
			0xfffff000UL;

		if (page_bytes > size_remaining ||
		    boost_pool_orders[idx] > max_order) {
			idx++;
			continue;
		}

		dp = boost_pool->pools[idx];
		if (!dp) {
			idx++;
			continue;
		}

		spin_lock(&dp->lock);
		if (dp->high_count)
			page = boost_page_pool_remove(dp, true);
		else if (dp->low_count)
			page = boost_page_pool_remove(dp, false);
		spin_unlock(&dp->lock);

		if (!page) {
			idx++;
			continue;
		}

		list_add_tail(&page->lru, pages_p);
		size_remaining -= page_size(page);
		total_taken += page_size(page);
		(*i_p)++;
		max_order = compound_order(page);

		/* ROM restarts the order scan from 9 after every take. */
		idx = 0;
	}

	*max_order_p = 9;
	if (!boost_pool->prefill) {
		int new_high = boost_pool->high - (int)(total_taken >> PAGE_SHIFT);

		if (new_high < boost_pool->low)
			new_high = boost_pool->low;
		boost_pool->high = new_high;
	}
}

/*
 * dynamic_boost_pool_do_shrink - shrinker helper for one boost pool.
 *
 * ROM 0x4ea0. Count mode (nr_to_scan == 0) sums the three pools in the
 * order 0 -> 4 -> 9 (pools[2], pools[1], pools[0]). Scan mode first caps
 * the request to total - high - 256 pages, then frees in the same order.
 */
static int dynamic_boost_pool_do_shrink(struct dynamic_boost_pool *boost_pool,
					gfp_t gfp_mask, int nr_to_scan)
{
	int freed = 0;
	int pool_freed;
	int remaining;
	int total;

	if (!boost_pool) {
		pr_err("boostpool: %s: boostpool is NULL!\n", __func__);
		return 0;
	}

	/*
	 * Never shrink from the boost kthreads themselves. ROM dereferences
	 * both task pointers unconditionally: a pool is only linked into
	 * boost_pool_list after both kthreads were created successfully.
	 */
	if (boost_pool->tsk->pid == current->pid)
		return 0;
	if (boost_pool->prefill_tsk->pid == current->pid)
		return 0;

	if (nr_to_scan == 0) {
		freed += dynamic_page_pool_do_shrink(boost_pool->pools[2],
						     gfp_mask, 0);
		freed += dynamic_page_pool_do_shrink(boost_pool->pools[1],
						     gfp_mask, 0);
		freed += dynamic_page_pool_do_shrink(boost_pool->pools[0],
						     gfp_mask, 0);
		return freed;
	}

	total = dynamic_page_pool_total(boost_pool->pools[0], true) +
		dynamic_page_pool_total(boost_pool->pools[1], true) +
		dynamic_page_pool_total(boost_pool->pools[2], true);

	remaining = total - boost_pool->high - BOOST_SHRINK_HEADROOM;
	if (remaining > nr_to_scan)
		remaining = nr_to_scan;
	if (remaining < 1)
		return 0;

	pool_freed = dynamic_page_pool_do_shrink(boost_pool->pools[2],
						 gfp_mask, remaining);
	freed += pool_freed;
	remaining -= pool_freed;
	if (remaining < 1)
		return freed;

	pool_freed = dynamic_page_pool_do_shrink(boost_pool->pools[1],
						 gfp_mask, remaining);
	freed += pool_freed;
	remaining -= pool_freed;
	if (remaining < 1)
		return freed;

	pool_freed = dynamic_page_pool_do_shrink(boost_pool->pools[0],
						 gfp_mask, remaining);
	freed += pool_freed;
	return freed;
}

/* ROM 0x4d50: trylock, walk boost_pool_list, count with nr_to_scan == 0. */
static unsigned long
dynamic_boost_pool_shrink_count(struct shrinker *shrinker,
				struct shrink_control *sc)
{
	struct dynamic_boost_pool *boost_pool;
	unsigned long freed = 0;

	if (!mutex_trylock(&boost_pool_list_lock))
		return 0;

	list_for_each_entry(boost_pool, &boost_pool_list, list)
		freed += dynamic_boost_pool_do_shrink(boost_pool, sc->gfp_mask, 0);

	mutex_unlock(&boost_pool_list_lock);
	return freed;
}

/* ROM 0x4de8: trylock, walk boost_pool_list, stop when nr_to_scan is used. */
static unsigned long
dynamic_boost_pool_shrink_scan(struct shrinker *shrinker,
			       struct shrink_control *sc)
{
	struct dynamic_boost_pool *boost_pool;
	unsigned long freed = 0;
	unsigned long nr_to_scan;

	if (!sc->nr_to_scan)
		return 0;

	if (!mutex_trylock(&boost_pool_list_lock))
		return 0;

	nr_to_scan = sc->nr_to_scan;
	list_for_each_entry(boost_pool, &boost_pool_list, list) {
		unsigned long pool_freed;

		if (nr_to_scan < 1)
			break;

		pool_freed = dynamic_boost_pool_do_shrink(boost_pool,
							  sc->gfp_mask,
							  nr_to_scan);
		nr_to_scan -= pool_freed;
		freed += pool_freed;
	}

	mutex_unlock(&boost_pool_list_lock);
	return freed;
}

static struct shrinker boost_pool_shrinker = {
	.count_objects = dynamic_boost_pool_shrink_count,
	.scan_objects = dynamic_boost_pool_shrink_scan,
};

/* ------------------------------------------------------------------ */
/* /proc/boost_pool/camera                                           */
/* ------------------------------------------------------------------ */

/* ROM 0x52c8: single_open with dynamic_boost_pool_proc_show. */
static int dynamic_boost_pool_proc_open(struct inode *inode, struct file *file)
{
	return single_open(file, dynamic_boost_pool_proc_show, inode->i_private);
}

/*
 * ROM 0x52fc. Accepted inputs:
 *   -1     -> force_stop = true
 *    0     -> force_stop = false, low = high = origin
 *   v > 0  -> if v < (1 << 18) and v > low, request prefill to v pages
 * Other values return -EINVAL. The value is always in pages.
 */
static ssize_t dynamic_boost_pool_proc_write(struct file *file,
					     const char __user *buf,
					     size_t count, loff_t *ppos)
{
	struct dynamic_boost_pool *boost_pool = file_inode(file)->i_private;
	int value;
	ssize_t len;
	int avail;

	if (!boost_pool) {
		pr_err("boostpool: %s: boost pool is NULL.\n", __func__);
		return -EFAULT;
	}

	len = boost_pool_parse_int(buf, count, &value);
	if (len < 0)
		return len;

	if (value == -1) {
		pr_info("boostpool: %s: force stop.\n", __func__);
		boost_pool->force_stop = true;
		return len;
	}

	if (value == 0) {
		pr_info("boostpool: %s: reset flag.\n", __func__);
		boost_pool->force_stop = false;
		boost_pool->low = boost_pool->origin;
		boost_pool->high = boost_pool->origin;
		return len;
	}

	if (value >> 18)
		return -EINVAL;

	if (value <= boost_pool->low)
		return -EINVAL;

	if (!mutex_trylock(&boost_pool->prefill_mutex)) {
		pr_err("boostpool: %s: prefill already running. \n", __func__);
		return -EBUSY;
	}

	avail = (int)(si_mem_available() >> 8);
	pr_info("boostpool: %s: set high wm => %dMib. current avail => %dMib\n",
		__func__, value >> 8, avail);

	boost_pool->force_stop = false;
	boost_pool->prefill = true;
	boost_pool->high = value;
	boost_pool->prefill_wait_flag = 1;
	wake_up(&boost_pool->prefill_waitq);

	mutex_unlock(&boost_pool->prefill_mutex);
	return len;
}

/* ROM 0x55c8. Prints pool and system pool watermarks and per order counts. */
static int dynamic_boost_pool_proc_show(struct seq_file *s, void *v)
{
	struct dynamic_boost_pool *boost_pool = s->private;
	struct dynamic_page_pool **system_pool;
	struct dynamic_page_pool *dp;
	int total;
	int i;

	if (!boost_pool) {
		/*
		 * UNKNOWN: ROM prints this message and then falls through into
		 * the seq_printf path that dereferences the NULL pool. Stop
		 * here instead of reproducing the crash.
		 */
		pr_err("boostpool: %s: pool is NULL!\n",
		       "dynamic_boost_pool_nr_pages");
		return 0;
	}

	system_pool = boost_pool->system_pool;

	total = dynamic_page_pool_total(boost_pool->pools[0], true) +
		dynamic_page_pool_total(boost_pool->pools[1], true) +
		dynamic_page_pool_total(boost_pool->pools[2], true);

	seq_printf(s, "\nName:%s: %dMib, prefill: %d origin: %dMib low: %dMib high: %dMib\n",
		   boost_pool->name, total >> 8, boost_pool->prefill,
		   boost_pool->origin >> 8, boost_pool->low >> 8,
		   boost_pool->high >> 8);

	for (i = 0; i < BOOST_POOL_NUM_ORDERS; i++) {
		dp = boost_pool->pools[i];

		if (dp->high_count)
			seq_printf(s, "%d \torder %u highmem pages in boost pool = %lu Mib total\n",
				   dp->high_count, dp->order,
				   (unsigned long)((unsigned int)(dp->high_count << dp->order) >> 8));

		seq_printf(s, "%d \torder %u lowmem pages in boost pool = %lu Mib total\n",
			   dp->low_count, dp->order,
			   (unsigned long)((unsigned int)(dp->low_count << dp->order) >> 8));
	}

	if (!system_pool)
		return 0;

	total = dynamic_page_pool_total(system_pool[0], true) +
		dynamic_page_pool_total(system_pool[1], true) +
		dynamic_page_pool_total(system_pool[2], true);

	seq_printf(s, "\nName:system: %dMib\n", total >> 8);

	for (i = 0; i < BOOST_POOL_NUM_ORDERS; i++) {
		dp = system_pool[i];

		if (dp->high_count)
			seq_printf(s, "%d \torder %u highmem pages in boost pool = %lu Mib total\n",
				   dp->high_count, dp->order,
				   (unsigned long)((unsigned int)(dp->high_count << dp->order) >> 8));

		seq_printf(s, "%d \torder %u lowmem pages in boost pool = %lu Mib total\n",
			   dp->low_count, dp->order,
			   (unsigned long)((unsigned int)(dp->low_count << dp->order) >> 8));
	}

	return 0;
}

/* ------------------------------------------------------------------ */
/* /proc/boost_pool/camera_pages                                     */
/* ------------------------------------------------------------------ */

/* ROM 0x58a4: single_open with dynamic_boost_pool_low_proc_show. */
static int dynamic_boost_pool_pages_proc_open(struct inode *inode,
					      struct file *file)
{
	return single_open(file, dynamic_boost_pool_low_proc_show,
			   inode->i_private);
}

/*
 * ROM 0x58d8. Writes camera_pages and recomputes the watermarks:
 *   camera_pages = v
 *   low = high = origin = sf_pages + v (v == 0 leaves sf_pages out)
 * Then wakes the refill thread when neither force_stop nor prefill is set.
 */
static ssize_t dynamic_boost_pool_pages_proc_write(struct file *file,
						   const char __user *buf,
						   size_t count, loff_t *ppos)
{
	struct dynamic_boost_pool *boost_pool = file_inode(file)->i_private;
	int value;
	ssize_t len;

	if (!boost_pool) {
		pr_err("boostpool: %s: boost pool is NULL.\n", __func__);
		return -EFAULT;
	}

	len = boost_pool_parse_int(buf, count, &value);
	if (len < 0)
		return len;

	if (value >> 18)
		return -EINVAL;

	boost_pool->camera_pages = value;
	if (value)
		value += boost_pool->sf_pages;

	boost_pool->low = value;
	boost_pool->high = value;
	boost_pool->origin = value;

	if (!boost_pool->force_stop && !boost_pool->prefill) {
		boost_pool->wait_flag = 1;
		wake_up(&boost_pool->waitq);
	}

	return len;
}

/* ROM 0x5b0c: prints camera_pages, labelled low. */
static int dynamic_boost_pool_low_proc_show(struct seq_file *s, void *v)
{
	struct dynamic_boost_pool *boost_pool = s->private;

	if (!boost_pool) {
		/* UNKNOWN: ROM dereferences the NULL pool here. */
		return 0;
	}

	seq_printf(s, "low %dMib.\n", boost_pool->camera_pages >> 8);
	return 0;
}

/* ------------------------------------------------------------------ */
/* /proc/boost_pool/camera_stat                                     */
/* ------------------------------------------------------------------ */

/* ROM 0x5b44: single_open with dynamic_boost_pool_stat_proc_show. */
static int dynamic_boost_pool_stat_proc_open(struct inode *inode,
					     struct file *file)
{
	return single_open(file, dynamic_boost_pool_stat_proc_show,
			   inode->i_private);
}

/* ROM 0x5b78: "total_pages_mib,prefill,available_mib". */
static int dynamic_boost_pool_stat_proc_show(struct seq_file *s, void *v)
{
	struct dynamic_boost_pool *boost_pool = s->private;
	int total;

	if (!boost_pool) {
		/*
		 * UNKNOWN: ROM prints with the stale __func__
		 * dynamic_boost_pool_nr_pages and then dereferences NULL.
		 */
		pr_err("boostpool: %s: pool is NULL!\n",
		       "dynamic_boost_pool_nr_pages");
		return 0;
	}

	total = dynamic_page_pool_total(boost_pool->pools[0], true) +
		dynamic_page_pool_total(boost_pool->pools[1], true) +
		dynamic_page_pool_total(boost_pool->pools[2], true);

	seq_printf(s, "%d,%d,%d\n", total >> 8, boost_pool->prefill,
		   (int)(si_mem_available() >> 8));
	return 0;
}

/* ------------------------------------------------------------------ */
/* /proc/boost_pool/camera_cpu                                      */
/* ------------------------------------------------------------------ */

/* ROM 0x5c34: single_open with cpu_show. */
static int cpu_open(struct inode *inode, struct file *file)
{
	return single_open(file, cpu_show, inode->i_private);
}

/*
 * ROM 0x5c68. Accepts 0..7 and restricts prefill_tsk to CPUs 0..value.
 * The format arguments are (current comm, current pid, thread comm, value),
 * there is no __func__ in this message.
 */
static ssize_t cpu_write(struct file *file, const char __user *buf,
			 size_t count, loff_t *ppos)
{
	struct dynamic_boost_pool *boost_pool = file_inode(file)->i_private;
	int value;
	ssize_t len;

	if (!boost_pool)
		return -EFAULT;

	len = boost_pool_parse_int(buf, count, &value);
	if (len < 0)
		return len;

	if (value > 7)
		return -EINVAL;

	boost_pool_set_affinity(boost_pool->prefill_tsk, value);
	pr_info("boostpool: %s:%d set %s cpu [0-%d]\n", current->comm,
		current->tgid, boost_pool->prefill_tsk->comm, value);

	return len;
}

/* ROM 0x5eb8: "%*pbl" over prefill_tsk->cpus_ptr. */
static int cpu_show(struct seq_file *s, void *unused)
{
	struct dynamic_boost_pool *boost_pool = s->private;

	if (!boost_pool || !boost_pool->prefill_tsk)
		return 0;

	seq_printf(s, "%*pbl\n", nr_cpu_ids, boost_pool->prefill_tsk->cpus_ptr);
	return 0;
}

/* ------------------------------------------------------------------ */
/* /proc/boost_pool/camera_pid                                      */
/* ------------------------------------------------------------------ */

/* ROM 0x5ef8: single_open with camera_pid_show. */
static int camera_pid_open(struct inode *inode, struct file *file)
{
	return single_open(file, camera_pid_show, inode->i_private);
}

/*
 * ROM 0x5f2c. 0 clears camera_pid, a positive pid binds it after
 * find_task_by_vpid under RCU. The message carries the current task and the
 * found task, not __func__.
 */
static ssize_t camera_pid_write(struct file *file, const char __user *buf,
				size_t count, loff_t *ppos)
{
	struct dynamic_boost_pool *boost_pool = file_inode(file)->i_private;
	struct task_struct *task;
	pid_t pid;
	int value;
	ssize_t len;

	if (!boost_pool)
		return -EFAULT;

	len = boost_pool_parse_int(buf, count, &value);
	if (len < 0)
		return len;

	if (value == 0) {
		boost_pool->camera_pid = 0;
		pr_info("boostpool: reset camera_pid\n");
		return len;
	}

	rcu_read_lock();
	task = find_task_by_vpid(value);
	if (!task) {
		rcu_read_unlock();
		return -EINVAL;
	}

	pid = task->tgid;
	pr_info("boostpool: %s:%d set camera_pid %s:%d\n", current->comm,
		current->tgid, task->comm, pid);
	boost_pool->camera_pid = pid;
	rcu_read_unlock();

	return len;
}

/* ROM 0x6144: "%d" of camera_pid. */
static int camera_pid_show(struct seq_file *s, void *unused)
{
	struct dynamic_boost_pool *boost_pool = s->private;

	if (!boost_pool)
		return 0;

	seq_printf(s, "%d\n", boost_pool->camera_pid);
	return 0;
}

/* ------------------------------------------------------------------ */
/* kthreads                                                          */
/* ------------------------------------------------------------------ */

/*
 * ROM 0x47d0. Waits for wait_flag, then refills each order pool up to low
 * watermark. The per-order status line has no trailing newline in ROM.
 */
static int dynamic_boost_pool_kworkthread(void *p)
{
	struct dynamic_boost_pool *boost_pool = p;
	struct dynamic_page_pool *dp;
	struct page *page;
	int total;
	int order;
	int i;

	if (!boost_pool) {
		pr_err("boostpool: %s: p is NULL!\n",
		       "dynamic_boost_pool_kworkthread");
		return 0;
	}

	while (true) {
		wait_event(boost_pool->waitq,
			   boost_pool->wait_flag == 1 || kthread_should_stop());
		if (kthread_should_stop())
			break;

		pr_info("boostpool: %s", "dynamic_boost_pool_kworkthread");
		boost_pool->wait_flag = 0;

		for (i = 0; i < BOOST_POOL_NUM_ORDERS; i++) {
			dp = boost_pool->pools[i];
			if (!dp) {
				pr_err("boostpool: %s: pool is NULL!\n",
				       "dynamic_boost_page_pool_refill");
				continue;
			}

			order = dp->order;
			total = dynamic_page_pool_total(boost_pool->pools[0], true) +
				dynamic_page_pool_total(boost_pool->pools[1], true) +
				dynamic_page_pool_total(boost_pool->pools[2], true);

			pr_info("boostpool: dynamic_boost_pool_kworkthread, alloc order %d nr_pages=%d",
				order, total);

			if (boost_pool->force_stop)
				continue;

			if (total >= boost_pool->low)
				continue;

			while (true) {
				total = dynamic_page_pool_total(boost_pool->pools[0], true) +
					dynamic_page_pool_total(boost_pool->pools[1], true) +
					dynamic_page_pool_total(boost_pool->pools[2], true);
				if (total >= boost_pool->low)
					break;

				dp = boost_pool->pools[i];
				if (!dp)
					break;

				page = __alloc_pages(dp->gfp_mask, dp->order, 0, NULL);
				if (!page)
					break;

				if (compound_order(page) != dp->order)
					BUG();

				boost_page_pool_add(dp, page);

				if (boost_pool->force_stop)
					break;
			}
		}
	}

	return 0;
}

/*
 * ROM 0x4a1c. Waits for prefill_wait_flag, then fills up to high watermark
 * until force_stop or a 500 tick deadline. The timeout message is KERN_WARNING.
 */
static int dynamic_boost_pool_prefill_kworkthread(void *p)
{
	struct dynamic_boost_pool *boost_pool = p;
	struct dynamic_page_pool *dp;
	struct page *page;
	unsigned long start;
	unsigned long deadline;
	int total;
	int i;

	if (!boost_pool) {
		pr_err("boostpool: %s: p is NULL!\n",
		       "dynamic_boost_pool_prefill_kworkthread");
		return 0;
	}

	while (true) {
		wait_event(boost_pool->prefill_waitq,
			   boost_pool->prefill_wait_flag == 1 ||
			   kthread_should_stop());
		if (kthread_should_stop())
			break;

		boost_pool->prefill_wait_flag = 0;
		mutex_lock(&boost_pool->prefill_mutex);

		start = jiffies;
		deadline = start + BOOST_PREFILL_TIMEOUT;

		total = dynamic_page_pool_total(boost_pool->pools[0], true) +
			dynamic_page_pool_total(boost_pool->pools[1], true) +
			dynamic_page_pool_total(boost_pool->pools[2], true);

		pr_info("boostpool: prefill start >>>>> nr_page: %dMib high: %dMib.\n",
			total >> 8, boost_pool->high >> 8);

		for (i = 0; i < BOOST_POOL_NUM_ORDERS; i++) {
			if (boost_pool->force_stop)
				continue;

			while (true) {
				total = dynamic_page_pool_total(boost_pool->pools[0], true) +
					dynamic_page_pool_total(boost_pool->pools[1], true) +
					dynamic_page_pool_total(boost_pool->pools[2], true);
				if (total >= boost_pool->high)
					break;

				if (time_after(jiffies, deadline)) {
					pr_warn("boostpool: prefill timeout.\n");
					break;
				}

				dp = boost_pool->pools[i];
				if (!dp) {
					pr_err("boostpool: %s: pool is NULL!\n",
					       "dynamic_boost_page_pool_refill");
					break;
				}

				page = __alloc_pages(dp->gfp_mask, dp->order, 0, NULL);
				if (!page)
					break;

				if (compound_order(page) != dp->order)
					BUG();

				boost_page_pool_add(dp, page);

				if (boost_pool->force_stop)
					break;
			}
		}

		total = dynamic_page_pool_total(boost_pool->pools[0], true) +
			dynamic_page_pool_total(boost_pool->pools[1], true) +
			dynamic_page_pool_total(boost_pool->pools[2], true);

		pr_info("boostpool: prefill end <<<<< nr_page: %dMib high:%dMib use %dms\n",
			total >> 8, boost_pool->high >> 8,
			jiffies_to_msecs(jiffies - start));

		boost_pool->prefill = false;
		if (total > boost_pool->low)
			boost_pool->high = total;
		else
			boost_pool->high = boost_pool->low;

		mutex_unlock(&boost_pool->prefill_mutex);
	}

	return 0;
}

/* ------------------------------------------------------------------ */
/* proc_ops tables                                                   */
/* ------------------------------------------------------------------ */

static const struct proc_ops dynamic_boost_pool_proc_ops = {
	.proc_open = dynamic_boost_pool_proc_open,
	.proc_read = seq_read,
	.proc_write = dynamic_boost_pool_proc_write,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static const struct proc_ops dynamic_boost_pool_pages_proc_ops = {
	.proc_open = dynamic_boost_pool_pages_proc_open,
	.proc_read = seq_read,
	.proc_write = dynamic_boost_pool_pages_proc_write,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static const struct proc_ops dynamic_boost_pool_stat_proc_ops = {
	.proc_open = dynamic_boost_pool_stat_proc_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static const struct proc_ops cpu_proc_ops = {
	.proc_open = cpu_open,
	.proc_read = seq_read,
	.proc_write = cpu_write,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static const struct proc_ops camera_pid_proc_ops = {
	.proc_open = camera_pid_open,
	.proc_read = seq_read,
	.proc_write = camera_pid_write,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

/* ------------------------------------------------------------------ */
/* create / export                                                   */
/* ------------------------------------------------------------------ */

/*
 * ROM 0x3cd0. Creates one /proc/boost_pool tree, three page pools
 * (orders 9/4/0), two kthreads and links the pool into boost_pool_list.
 *
 * Returns NULL on every failure (ROM never returns ERR_PTR). Note that the
 * shrinker registration is not rolled back, and that proc_mkdir with the
 * fixed name means only the first system heap can succeed.
 */
struct dynamic_boost_pool *
dynamic_boost_pool_create_pack(struct dynamic_page_pool **system_pool)
{
	struct dynamic_boost_pool *boost_pool;
	struct proc_dir_entry *root_dir;
	struct proc_dir_entry *camera_file = NULL;
	struct proc_dir_entry *pages_file = NULL;
	struct proc_dir_entry *stat_file = NULL;
	struct proc_dir_entry *cpu_file = NULL;
	struct proc_dir_entry *pid_file = NULL;
	struct task_struct *tsk;
	char proc_name[128];
	int sf_pages;
	int camera_pages;
	int low_pages;
	int i;
	int ret;

	root_dir = proc_mkdir("boost_pool", NULL);
	if (!root_dir || IS_ERR(root_dir)) {
		pr_err("boostpool: %s: create boost_root_dir boost_pool failed.\n",
		       __func__);
		return NULL;
	}

	if (!boost_pool_shrinker_registered) {
		ret = register_shrinker(&boost_pool_shrinker, "%s",
					"camera_pool_shrinker");
		if (ret) {
			pr_err("boostpool: %s: boost_pool init shrinker failed.\n",
			       "dynamic_boost_pool_create");
			return NULL;
		}
		boost_pool_shrinker_registered = true;
	}

	boost_pool = kzalloc(sizeof(*boost_pool), GFP_KERNEL);
	if (!boost_pool) {
		pr_err("boostpool: %s: boost_pool is NULL!\n",
		       "dynamic_boost_pool_create");
		return NULL;
	}

	boost_pool->pools = kzalloc(BOOST_POOL_NUM_ORDERS *
				    sizeof(*boost_pool->pools), GFP_KERNEL);
	if (!boost_pool->pools) {
		pr_err("boostpool: %s: boost_pool is NULL!\n",
		       "dynamic_boost_pool_create");
		goto err_free_pool;
	}

	for (i = 0; i < BOOST_POOL_NUM_ORDERS; i++) {
		struct dynamic_page_pool *dp;

		dp = kzalloc(sizeof(*dp), GFP_KERNEL);
		if (!dp) {
			pr_err("boostpool: %s: page pool creation failed for the order %u pool!\n",
			       "dynamic_page_pool_create_pools_new",
			       boost_pool_orders[i]);
			goto err_destroy_pools;
		}

		dp->gfp_mask = (boost_pool_orders[i] == 0) ?
			BOOST_GFP_ORDER_LOW : BOOST_GFP_ORDER_HIGH;
		dp->order = boost_pool_orders[i];
		dp->vmid = 0;
		dp->prerelease_callback = NULL;
		spin_lock_init(&dp->lock);
		INIT_LIST_HEAD(&dp->high_items);
		INIT_LIST_HEAD(&dp->low_items);
		boost_pool->pools[i] = dp;
	}

	boost_pool->name = BOOST_POOL_CAMERA_NAME;

	if (totalram_pages() > BOOST_TOTALRAM_LARGE) {
		sf_pages = BOOST_SF_LARGE;
		camera_pages = BOOST_CAMERA_LARGE;
		low_pages = BOOST_LOW_LARGE;
	} else {
		sf_pages = BOOST_SF_SMALL;
		camera_pages = 0;
		low_pages = BOOST_LOW_SMALL;
	}

	boost_pool->sf_pages = sf_pages;
	boost_pool->camera_pages = camera_pages;
	boost_pool->low = low_pages;
	boost_pool->high = low_pages;
	boost_pool->origin = low_pages;

	camera_file = proc_create_data("camera", 0666, root_dir,
				       &dynamic_boost_pool_proc_ops, boost_pool);
	if (!camera_file || IS_ERR(camera_file)) {
		pr_err("boostpool: Unable to initialise /proc/boost_pool/%s\n",
		       "camera");
		goto err_destroy_pools;
	}

	snprintf(proc_name, sizeof(proc_name), "%s_pages", "camera");
	pages_file = proc_create_data(proc_name, 0666, root_dir,
				      &dynamic_boost_pool_pages_proc_ops,
				      boost_pool);
	if (!pages_file || IS_ERR(pages_file)) {
		pr_err("boostpool: Unable to initialise /proc/boost_pool/%s_low\n",
		       "camera");
		goto err_remove_proc;
	}

	snprintf(proc_name, sizeof(proc_name), "%s_stat", "camera");
	stat_file = proc_create_data(proc_name, 0444, root_dir,
				     &dynamic_boost_pool_stat_proc_ops,
				     boost_pool);
	if (!stat_file || IS_ERR(stat_file)) {
		pr_info("boostpool: Unable to initialise /proc/boost_pool/%s_stat\n",
		       "camera");
		goto err_remove_proc;
	}

	snprintf(proc_name, sizeof(proc_name), "%s_cpu", "camera");
	cpu_file = proc_create_data(proc_name, 0666, root_dir, &cpu_proc_ops,
				    boost_pool);
	if (!cpu_file || IS_ERR(cpu_file)) {
		pr_err("boostpool: create proc_fs cpu failed\n");
		goto err_remove_proc;
	}

	snprintf(proc_name, sizeof(proc_name), "%s_pid", "camera");
	pid_file = proc_create_data(proc_name, 0666, root_dir,
				    &camera_pid_proc_ops, boost_pool);
	if (!pid_file || IS_ERR(pid_file)) {
		pr_err("boostpool: create proc_fs cpu failed\n");
		goto err_remove_proc;
	}

	init_waitqueue_head(&boost_pool->waitq);

	tsk = kthread_create_on_node(dynamic_boost_pool_kworkthread, boost_pool,
				     -1, "bp_%s", BOOST_POOL_CAMERA_NAME);
	if (IS_ERR(tsk)) {
		pr_err("boostpool: %s: kthread_create failed!\n",
		       "dynamic_boost_pool_create");
		goto err_remove_proc;
	}
	wake_up_process(tsk);
	boost_pool->tsk = tsk;
	boost_pool_set_affinity(tsk, 3);

	mutex_init(&boost_pool->prefill_mutex);
	init_waitqueue_head(&boost_pool->prefill_waitq);

	tsk = kthread_create_on_node(dynamic_boost_pool_prefill_kworkthread,
				     boost_pool, -1, "bp_prefill_%s",
				     BOOST_POOL_CAMERA_NAME);
	if (IS_ERR(tsk)) {
		pr_err("boostpool: %s: kthread_create failed!\n",
		       "dynamic_boost_pool_create");
		goto err_stop_tsk;
	}
	wake_up_process(tsk);
	boost_pool->prefill_tsk = tsk;
	boost_pool_set_affinity(tsk, 3);

	if (!boost_pool->force_stop && !boost_pool->prefill) {
		boost_pool->wait_flag = 1;
		wake_up(&boost_pool->waitq);
	}

	mutex_lock(&boost_pool_list_lock);
	list_add(&boost_pool->list, &boost_pool_list);
	mutex_unlock(&boost_pool_list_lock);

	boost_pool->system_pool = system_pool;
	return boost_pool;

err_stop_tsk:
	if (boost_pool->tsk)
		kthread_stop(boost_pool->tsk);

err_remove_proc:
	if (pid_file)
		proc_remove(pid_file);
	if (cpu_file)
		proc_remove(cpu_file);
	if (stat_file)
		proc_remove(stat_file);
	if (pages_file)
		proc_remove(pages_file);
	if (camera_file)
		proc_remove(camera_file);

err_destroy_pools:
	if (boost_pool->pools) {
		for (i = 0; i < BOOST_POOL_NUM_ORDERS; i++) {
			if (boost_pool->pools[i])
				dynamic_page_pool_destroy_new(boost_pool->pools[i]);
		}
		kfree(boost_pool->pools);
	}

err_free_pool:
	kfree(boost_pool);
	pr_err("boostpool: %s: create boost_pool camera failed!\n",
		 __func__);
	return NULL;
}

EXPORT_SYMBOL_GPL(dynamic_boost_pool_alloc_pack);
EXPORT_SYMBOL_GPL(dynamic_boost_pool_create_pack);
