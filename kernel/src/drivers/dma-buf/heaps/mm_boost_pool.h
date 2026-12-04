/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * mm_boost_pool.h - Meizu ROM mm_boost_pool reconstructed interface.
 *
 * Layout is derived from the ROM qcom_dma_heaps.ko BTF (struct
 * dynamic_boost_pool, 192 bytes) and from the disassembly of the 25
 * ROM-only functions. Field offsets are load bearing: keep the order
 * and the types unchanged (see MM-BOOST-POOL-EV.md section 3.1).
 */

#ifndef _MM_BOOST_POOL_H
#define _MM_BOOST_POOL_H

#include <linux/types.h>
#include <linux/stddef.h>
#include <linux/list.h>
#include <linux/wait.h>
#include <linux/mutex.h>
#include <linux/atomic.h>

struct page;
struct task_struct;
struct dynamic_page_pool;

/**
 * struct dynamic_boost_pool - per system-heap boost pool.
 * @name:         heap name, ROM always stores the literal "camera"
 * @list:         node in the global boost_pool_list (offset 0x08)
 * @sf_pages:     base page count of the system pool (0x18)
 * @camera_pages: camera reserve in pages (0x1c)
 * @low:          low watermark in pages (0x20)
 * @high:         high watermark in pages (0x24)
 * @origin:       reset value for low/high (0x28)
 * @camera_pid:   pid allowed to take pages without the reserve gate (0x2c)
 * @tsk:          refill kthread (0x30)
 * @prefill_tsk:  prefill kthread (0x38)
 * @wait_flag:    refill wait flag, 1 wakes the refill kthread (0x40)
 * @prefill_wait_flag: prefill wait flag (0x44)
 * @waitq:        refill wait queue (0x48)
 * @prefill_waitq: prefill wait queue (0x60)
 * @force_stop:   stop flag set by writing -1 (0x78)
 * @prefill:      prefill in progress (0x79)
 * @prefill_mutex: serializes prefill requests (0x80)
 * @pools:        three dynamic_page_pool pointers, order 9/4/0 (0xb0)
 * @system_pool:  system heap page pools, for show only (0xb8)
 */
struct dynamic_boost_pool {
	char *name;
	struct list_head list;
	int sf_pages;
	int camera_pages;
	int low;
	int high;
	int origin;
	pid_t camera_pid;
	struct task_struct *tsk;
	struct task_struct *prefill_tsk;
	unsigned int wait_flag;
	unsigned int prefill_wait_flag;
	wait_queue_head_t waitq;
	wait_queue_head_t prefill_waitq;
	bool force_stop;
	bool prefill;
	struct mutex prefill_mutex;
	struct dynamic_page_pool **pools;
	struct dynamic_page_pool **system_pool;
};

/*
 * Compile-time layout checks. If any of these fail, struct mutex or
 * wait_queue_head_t changed size and the ROM ABI would no longer match.
 */
_Static_assert(offsetof(struct dynamic_boost_pool, list) == 0x08, "list offset");
_Static_assert(offsetof(struct dynamic_boost_pool, sf_pages) == 0x18, "sf_pages offset");
_Static_assert(offsetof(struct dynamic_boost_pool, camera_pages) == 0x1c, "camera_pages offset");
_Static_assert(offsetof(struct dynamic_boost_pool, low) == 0x20, "low offset");
_Static_assert(offsetof(struct dynamic_boost_pool, high) == 0x24, "high offset");
_Static_assert(offsetof(struct dynamic_boost_pool, origin) == 0x28, "origin offset");
_Static_assert(offsetof(struct dynamic_boost_pool, camera_pid) == 0x2c, "camera_pid offset");
_Static_assert(offsetof(struct dynamic_boost_pool, tsk) == 0x30, "tsk offset");
_Static_assert(offsetof(struct dynamic_boost_pool, prefill_tsk) == 0x38, "prefill_tsk offset");
_Static_assert(offsetof(struct dynamic_boost_pool, wait_flag) == 0x40, "wait_flag offset");
_Static_assert(offsetof(struct dynamic_boost_pool, prefill_wait_flag) == 0x44, "prefill_wait_flag offset");
_Static_assert(offsetof(struct dynamic_boost_pool, waitq) == 0x48, "waitq offset");
_Static_assert(offsetof(struct dynamic_boost_pool, prefill_waitq) == 0x60, "prefill_waitq offset");
_Static_assert(offsetof(struct dynamic_boost_pool, force_stop) == 0x78, "force_stop offset");
_Static_assert(offsetof(struct dynamic_boost_pool, prefill) == 0x79, "prefill offset");
_Static_assert(offsetof(struct dynamic_boost_pool, prefill_mutex) == 0x80, "prefill_mutex offset");
_Static_assert(offsetof(struct dynamic_boost_pool, pools) == 0xb0, "pools offset");
_Static_assert(offsetof(struct dynamic_boost_pool, system_pool) == 0xb8, "system_pool offset");
_Static_assert(sizeof(struct dynamic_boost_pool) == 192, "struct dynamic_boost_pool size");

/*
 * Global page counter shared with qcom_dynamic_page_pool.c. It counts 4 KiB
 * pages represented by the order-N pages currently held by all boost pools,
 * not bytes (ROM adds/subtracts 1 << pool->order).
 */
extern atomic64_t boost_pool_pages;

struct dynamic_boost_pool *dynamic_boost_pool_create_pack(struct dynamic_page_pool **system_pool);
void dynamic_boost_pool_alloc_pack(struct dynamic_boost_pool *boost_pool,
				   unsigned long *size_remaining_p,
				   unsigned int *max_order_p,
				   struct list_head *pages_p, int *i_p);
int dynamic_boost_pool_free(struct dynamic_boost_pool *pool,
			    struct page *page, int index);
void boost_page_pool_add(struct dynamic_page_pool *pool, struct page *page);
struct page *boost_page_pool_remove(struct dynamic_page_pool *pool, bool high);

#endif /* _MM_BOOST_POOL_H */
