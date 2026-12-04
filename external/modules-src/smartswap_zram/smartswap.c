// SPDX-License-Identifier: Dual BSD/GPL
/*
 * smartswap extent/list/zsmalloc layer.
 * Reconstructed from smartswap_zram.ko (MZkernelLib/.../smartswap/smartswap.c).
 */
#define pr_fmt(fmt) "smartswap: " fmt

#include <linux/module.h>
#include <linux/slab.h>
#include <linux/vmalloc.h>
#include <linux/mm.h>
#include <linux/highmem.h>
#include <linux/bit_spinlock.h>
#include <linux/bio.h>
#include <linux/blkdev.h>
#include <linux/ktime.h>
#include <linux/delay.h>
#include <linux/kthread.h>
#include <linux/swap.h>
#include <linux/vmstat.h>
#include <linux/zsmalloc.h>
#include <linux/workqueue.h>
#include <linux/file.h>
#include <linux/eventfd.h>
#include <trace/hooks/mm.h>

#include "smartswap_zram.h"

/* ------------------------------------------------------------------ */
/* globals (definitions live where the ROM put them; see sections)     */
/* ------------------------------------------------------------------ */
void ext_fragment_sub(struct smartswap *h, int ext_id);
void smartswap_free_extent_fault_out_defer_work(struct work_struct *work);

/* mem_cgroup_from_id is reached through a stored pointer in the ROM */
static struct mem_cgroup *(*g_mem_cgroup_from_id)(unsigned short id);

/* ------------------------------------------------------------------ */
/* small helpers                                                      */
/* ------------------------------------------------------------------ */
static inline struct hs_list_head *hs_node(int idx, struct hs_list_table *table)
{
	return table->get_node(idx, table->private);
}

static struct hs_list_head *get_node_default(int idx, void *private)
{
	return (struct hs_list_head *)private + idx;
}

struct hs_list_head *get_obj_table_node(int idx, void *private);
struct hs_list_head *get_ext_table_node(int idx, void *private);

int obj_idx(struct smartswap *hs_swap, int idx)
{
	if (!hs_swap) {
		hs_warn("NULL hs_swap\n");
		return -EINVAL;
	}
	if (idx >= 0 && idx < hs_swap->nr_objs)
		return idx;
	hs_warn("idx = %d, table = %pK\n", idx, hs_swap);
	return -EINVAL;
}

int ext_idx(struct smartswap *hs_swap, int idx)
{
	if (!hs_swap) {
		hs_warn("NULL hs_swap\n");
		return -EINVAL;
	}
	if (idx >= 0 && idx < hs_swap->nr_exts)
		return hs_swap->nr_objs + idx;
	hs_warn("idx = %d, table = %pK\n", idx, hs_swap);
	return -EINVAL;
}

int mcg_idx(struct smartswap *hs_swap, int idx)
{
	if (!hs_swap) {
		hs_warn("NULL hs_swap\n");
		return -EINVAL;
	}
	if (idx > 0 && idx < hs_swap->nr_mcgs)
		return hs_swap->nr_objs + hs_swap->nr_exts + idx;
	hs_warn("idx = %d, table = %pK\n", idx, hs_swap);
	return -EINVAL;
}

struct hs_list_table *alloc_table(struct hs_list_head *(*get_node)(int, void *),
				  void *private, gfp_t gfp)
{
	struct hs_list_table *table = kmalloc(sizeof(*table), gfp);

	if (!table)
		return NULL;
	table->get_node = get_node ? get_node : get_node_default;
	table->private = private;
	return table;
}

/* ------------------------------------------------------------------ */
/* bit-locked index lists                                             */
/* ------------------------------------------------------------------ */
#define HS_LIST_LOCK_BIT	8

void hs_lock_list(int idx, struct hs_list_table *table)
{
	struct hs_list_head *node = hs_node(idx, table);

	if (!node) {
		hs_warn("NULL head, idx = %d, table = %pK\n", idx, table);
		return;
	}
	bit_spin_lock(HS_LIST_LOCK_BIT, (unsigned long *)node);
}

void hs_unlock_list(int idx, struct hs_list_table *table)
{
	struct hs_list_head *node = hs_node(idx, table);

	if (!node) {
		hs_warn("NULL head, idx = %d, table = %pK\n", idx, table);
		return;
	}
	bit_spin_unlock(HS_LIST_LOCK_BIT, (unsigned long *)node);
}

bool hs_list_empty(int hidx, struct hs_list_table *table)
{
	struct hs_list_head *node;
	bool empty;

	hs_lock_list(hidx, table);
	node = hs_node(hidx, table);
	empty = node && node->prev == (u32)hidx && node->next == (u32)hidx;
	hs_unlock_list(hidx, table);
	return empty;
}

void hs_list_init(int idx, struct hs_list_table *table)
{
	struct hs_list_head *node = hs_node(idx, table);

	if (!node) {
		hs_warn("hs_list_init NULL idx=%d table=%pK\n", idx, table->get_node);
		return;
	}
	node->prev = idx & 0x7fffff;
	node->next = idx & 0x7fffff;
}

void hs_list_add_nolock(int idx, int hidx, struct hs_list_table *table)
{
	struct hs_list_head *head = hs_node(idx, table);
	struct hs_list_head *node = hs_node(hidx, table);
	struct hs_list_head *next;
	u32 old_next;

	if (!head || !node) {
		hs_warn("bad list args idx=%d hidx=%d table=%pK\n", idx, hidx, table);
		return;
	}
	next = hs_node(node->next, table);
	if (!next) {
		hs_warn("NULL next idx=%d hidx=%d\n", idx, hidx);
		return;
	}
	old_next = node->next;
	if (idx == hidx) {
		head->next = old_next;
		head->prev = (u32)idx;
	} else {
		hs_lock_list(idx, table);
		head->next = old_next;
		head->prev = (u32)hidx;
		hs_unlock_list(idx, table);
	}
	node->next = (u32)idx;
	if (old_next == (u32)hidx) {
		next->prev = (u32)hidx;
		return;
	}
	hs_lock_list(old_next, table);
	next->prev = (u32)hidx;
	hs_unlock_list(old_next, table);
}

void hs_list_add_tail_nolock(int idx, int hidx, struct hs_list_table *table)
{
	struct hs_list_head *head = hs_node(idx, table);
	struct hs_list_head *node = hs_node(hidx, table);
	struct hs_list_head *prev;
	u32 old_prev;

	if (!head || !node) {
		hs_warn("bad list args idx=%d hidx=%d table=%pK\n", idx, hidx, table);
		return;
	}
	prev = hs_node(node->prev, table);
	if (!prev) {
		hs_warn("NULL prev idx=%d hidx=%d\n", idx, hidx);
		return;
	}
	old_prev = node->prev;
	if (idx == hidx) {
		head->next = (u32)idx;
		head->prev = old_prev;
	} else {
		hs_lock_list(idx, table);
		head->next = (u32)idx;
		head->prev = old_prev;
		hs_unlock_list(idx, table);
	}
	node->prev = (u32)idx;
	if (old_prev == (u32)hidx) {
		prev->next = (u32)hidx;
		return;
	}
	hs_lock_list(old_prev, table);
	prev->next = (u32)hidx;
	hs_unlock_list(old_prev, table);
}

void hs_list_del_nolock(int idx, int hidx, struct hs_list_table *table)
{
	struct hs_list_head *node = hs_node(idx, table);
	struct hs_list_head *prev, *next;
	u32 old_prev, old_next;

	if (!node) {
		hs_warn("NULL head, idx = %d, table = %pK\n", idx, table);
		return;
	}
	prev = hs_node(node->prev, table);
	next = hs_node(node->next, table);
	if (!prev || !next) {
		hs_warn("NULL neighbour idx=%d hidx=%d\n", idx, hidx);
		return;
	}
	if ((u32)idx != (u32)hidx)
		hs_lock_list(idx, table);
	old_prev = node->prev;
	old_next = node->next;
	node->prev = (u32)idx;
	node->next = (u32)idx;
	if ((u32)idx != (u32)hidx)
		hs_unlock_list(idx, table);

	if (old_prev == (u32)hidx) {
		prev->next = old_next;
	} else {
		hs_lock_list(old_prev, table);
		prev->next = old_next;
		hs_unlock_list(old_prev, table);
	}
	if (old_next != (u32)hidx) {
		hs_lock_list(old_next, table);
		next->prev = old_prev;
		hs_unlock_list(old_next, table);
	} else {
		next->prev = old_prev;
	}
}

void hs_list_add(int idx, int hidx, struct hs_list_table *table)
{
	hs_lock_list(idx, table);
	hs_list_add_nolock(idx, hidx, table);
	hs_unlock_list(idx, table);
}

void hs_list_add_tail(int idx, int hidx, struct hs_list_table *table)
{
	hs_lock_list(idx, table);
	hs_list_add_tail_nolock(idx, hidx, table);
	hs_unlock_list(idx, table);
}

void hs_list_del(int idx, int hidx, struct hs_list_table *table)
{
	hs_lock_list(idx, table);
	hs_list_del_nolock(idx, hidx, table);
	hs_unlock_list(idx, table);
}

unsigned short hs_list_get_mcgid(int idx, struct hs_list_table *table)
{
	struct hs_list_head *node = hs_node(idx, table);
	unsigned short id;

	if (!node) {
		hs_warn("NULL head, idx = %d, table = %pK\n", idx, table);
		return 0;
	}
	hs_lock_list(idx, table);
	id = (node->mcg_hi << 8) | node->mcg_lo;
	hs_unlock_list(idx, table);
	return id;
}

void hs_list_set_mcgid(int idx, struct hs_list_table *table, int mcg_id)
{
	struct hs_list_head *node = hs_node(idx, table);

	if (!node) {
		hs_warn("NULL head, idx = %d, table = %pK\n", idx, table);
		return;
	}
	hs_lock_list(idx, table);
	node->mcg_hi = (mcg_id >> 8) & 0xff;
	node->mcg_lo = mcg_id & 0xff;
	hs_unlock_list(idx, table);
}

bool hs_list_set_priv(int idx, struct hs_list_table *table)
{
	struct hs_list_head *node = hs_node(idx, table);
	bool old;

	if (!node) {
		hs_warn("NULL head, idx = %d, table = %pK\n", idx, table);
		return false;
	}
	hs_lock_list(idx, table);
	old = node->priv;
	node->priv = 1;
	hs_unlock_list(idx, table);
	return !old;
}

bool hs_list_test_priv(int idx, struct hs_list_table *table)
{
	struct hs_list_head *node = hs_node(idx, table);
	bool v;

	if (!node) {
		hs_warn("NULL head, idx = %d, table = %pK\n", idx, table);
		return false;
	}
	hs_lock_list(idx, table);
	v = node->priv;
	hs_unlock_list(idx, table);
	return v;
}

bool hs_list_clear_priv(int idx, struct hs_list_table *table)
{
	struct hs_list_head *node = hs_node(idx, table);
	bool old;

	if (!node) {
		hs_warn("NULL head, idx = %d, table = %pK\n", idx, table);
		return false;
	}
	hs_lock_list(idx, table);
	old = node->priv;
	node->priv = 0;
	hs_unlock_list(idx, table);
	return old;
}

struct mem_cgroup *get_mem_cgroup(unsigned short mcg_id)
{
	if (g_mem_cgroup_from_id)
		return g_mem_cgroup_from_id(mcg_id);
	return mem_cgroup_from_id(mcg_id);
}

/* ------------------------------------------------------------------ */
/* index -> list-head tables                                          */
/* ------------------------------------------------------------------ */
struct hs_list_head *get_obj_table_node(int idx, void *private)
{
	struct smartswap *h = private;
	int rest;

	if (!h)
		return NULL;
	if (idx < 0) {
		hs_warn("idx = %d, table = %pK\n", idx, h);
		return NULL;
	}
	if (idx < h->nr_objs)
		return (struct hs_list_head *)&h->lru[idx];
	rest = idx - h->nr_objs;
	if (rest < h->nr_exts)
		return (struct hs_list_head *)&h->rmap[rest];
	rest -= h->nr_exts;
	if (rest > 0 && rest < h->nr_mcgs) {
		struct mem_cgroup *memcg = get_mem_cgroup(rest);

		if (memcg && memcg->android_oem_data1[0])
			return (struct hs_list_head *)&((memcg_hybs_t *)(unsigned long)memcg->android_oem_data1[0])->zram_lru;
	}
	hs_warn("bad obj node idx=%d\n", idx);
	return NULL;
}

struct hs_list_head *get_ext_table_node(int idx, void *private)
{
	struct smartswap *h = private;
	int rest;

	if (!h)
		return NULL;
	if (idx >= h->nr_objs) {
		rest = idx - h->nr_objs;
		if (rest < h->nr_exts)
			return (struct hs_list_head *)&h->ext[rest];
		rest -= h->nr_exts;
		if (rest > 0 && rest < h->nr_mcgs) {
			struct mem_cgroup *memcg = get_mem_cgroup(rest);

			if (memcg && memcg->android_oem_data1[0])
				return (struct hs_list_head *)&((memcg_hybs_t *)(unsigned long)memcg->android_oem_data1[0])->ext_lru;
		}
	}
	hs_warn("bad ext node idx=%d\n", idx);
	return NULL;
}

/* ------------------------------------------------------------------ */
/* allocation of the whole smartswap arena                            */
/* ------------------------------------------------------------------ */
void free_smartswap(struct smartswap *hs_swap)
{
	if (!hs_swap) {
		hs_warn("NULL hs_swap\n");
		return;
	}
	vfree(hs_swap->bitmap);
	vfree(hs_swap->ext_stored_pages);
	if (hs_swap->lru) {
		vfree(hs_swap->lru);
		hs_swap->lru = NULL;
	}
	if (hs_swap->rmap) {
		vfree(hs_swap->rmap);
		hs_swap->rmap = NULL;
	}
	kfree(hs_swap->obj_table);
	hs_swap->obj_table = NULL;
	if (hs_swap->ext) {
		vfree(hs_swap->ext);
		hs_swap->ext = NULL;
	}
	kfree(hs_swap->ext_table);
	hs_swap->ext_table = NULL;
	vfree(hs_swap);
}

struct smartswap *alloc_smartswap(unsigned long ori_size, unsigned long comp_size)
{
	struct smartswap *h;
	int i;

	h = vzalloc(sizeof(*h));
	if (!h) {
		hs_warn("alloc smartswap failed\n");
		return NULL;
	}
	if (comp_size & 0x7fff) {
		hs_warn("comp size %lu is not aligned\n", comp_size);
		goto err;
	}
	h->size = comp_size;
	h->nr_exts = comp_size >> 15;
	h->nr_mcgs = 0xffff;
	h->nr_objs = ori_size >> PAGE_SHIFT;
	h->bitmap = vzalloc(BITS_TO_LONGS(h->nr_exts) * sizeof(unsigned long));
	if (!h->bitmap)
		goto err;
	h->ext_stored_pages = vzalloc(h->nr_exts * sizeof(atomic_t));
	if (!h->ext_stored_pages)
		goto err;
	h->fault_out_ctrl = vzalloc(h->nr_exts * sizeof(struct fault_out_ctrl));
	if (!h->fault_out_ctrl)
		goto err;
	h->lru = vzalloc(h->nr_exts * sizeof(struct hs_list_head));
	if (!h->lru) {
		hs_warn("hs_swap->lru alloc failed\n");
		goto err;
	}
	h->rmap = vzalloc(h->nr_exts * sizeof(struct hs_list_head));
	if (!h->rmap)
		goto err;
	h->obj_table = alloc_table(get_obj_table_node, h, GFP_KERNEL);
	if (!h->obj_table)
		goto err;
	for (i = 0; i < h->nr_objs; i++)
		hs_list_init(obj_idx(h, i), h->obj_table);
	for (i = 0; i < h->nr_exts; i++)
		hs_list_init(ext_idx(h, i), h->obj_table);
	h->ext = vzalloc(h->nr_exts * sizeof(struct hs_list_head));
	if (!h->ext)
		goto err;
	h->ext_table = alloc_table(get_ext_table_node, h, GFP_KERNEL);
	if (!h->ext_table)
		goto err;
	for (i = 0; i < h->nr_exts; i++)
		hs_list_init(ext_idx(h, i), h->ext_table);
	h->fault_out_queue = alloc_workqueue("smartswap_defer",
					     WQ_UNBOUND | WQ_MEM_RECLAIM | WQ_HIGHPRI, 1);
	if (!h->fault_out_queue)
		goto err;
	atomic_set(&h->last_alloc_bit, 0);
	atomic_set(&h->stored_exts, 0);
	for (i = 0; i < h->nr_exts; i++) {
		struct fault_out_ctrl *c = &h->fault_out_ctrl[i];

		c->hs_swap = h;
		c->ext_id = i;
		c->magic = 0;
		c->init = false;
		spin_lock_init(&c->lock);
		atomic_set(&c->count, 0);
		c->ext_faulting = false;
		init_completion(&c->fault_out_finish_flag);
		INIT_DELAYED_WORK(&c->fault_out_defer_work,
				  (void (*)(struct work_struct *))smartswap_free_extent_fault_out_defer_work);
	}
	hs_info("smartswap inited success!\n");
	return h;
err:
	free_smartswap(h);
	return NULL;
}

void smartswap_check_extent(struct smartswap *hs_swap)
{
	if (!hs_swap) {
		hs_warn("NULL hs_swap\n");
		return;
	}
	/* keeps the stored-exts accounting honest */
	hs_info("stored_exts %d\n", atomic_read(&hs_swap->stored_exts));
}

/* ------------------------------------------------------------------ */
/* extent lifecycle                                                   */
/* ------------------------------------------------------------------ */
#define EXT_MAX_FRAGMENT	4

int get_extent(struct smartswap *h, int ext_id)
{
	int idx, mcg_id;

	if (!h) {
		hs_warn("NULL hs_swap\n");
		return -EINVAL;
	}
	if (ext_id < 0 || ext_id >= h->nr_exts) {
		hs_warn("idx = %d, table = %pK\n", ext_id, h);
		return -EINVAL;
	}
	idx = ext_idx(h, ext_id);
	if (!hs_list_clear_priv(idx, h->ext_table))
		return -EBUSY;
	mcg_id = hs_list_get_mcgid(idx, h->ext_table);
	if (mcg_id) {
		ext_fragment_sub(h, ext_id);
		hs_lock_list(mcg_idx(h, mcg_id), h->ext_table);
		hs_list_del_nolock(idx, mcg_idx(h, mcg_id), h->ext_table);
		hs_unlock_list(mcg_idx(h, mcg_id), h->ext_table);
	}
	hs_info("get ext id = %d\n", ext_id);
	return ext_id;
}

void ext_fragment_sub(struct smartswap *h, int ext_id)
{
	int mcg_id;
	int *cnt;

	if (!h || h->ext_stored_pages == NULL)
		return;
	mcg_id = hs_list_get_mcgid(ext_idx(h, ext_id), h->ext_table);
	if (mcg_id <= 0 || mcg_id >= h->nr_mcgs)
		return;
	cnt = (int *)&h->ext_stored_pages[mcg_id];
	if (*cnt > 0)
		(*cnt)--;
}

static bool prev_is_cont(struct smartswap *h, int ext_id, int mcg_id)
{
	int prev = ext_id - 1;

	if (prev < 0)
		return false;
	return hs_list_get_mcgid(ext_idx(h, prev), h->ext_table) == mcg_id;
}

static bool next_is_cont(struct smartswap *h, int ext_id, int mcg_id)
{
	int next = ext_id + 1;

	if (next >= h->nr_exts)
		return false;
	return hs_list_get_mcgid(ext_idx(h, next), h->ext_table) == mcg_id;
}

void put_extent(struct smartswap *h, int ext_id)
{
	int idx, mcg_id, mcgid_idx;
	int *cnt;

	if (!h) {
		hs_warn("NULL hs_swap\n");
		return;
	}
	if (ext_id < 0 || ext_id >= h->nr_exts) {
		hs_warn("idx = %d, table = %pK\n", ext_id, h);
		return;
	}
	idx = ext_idx(h, ext_id);
	mcg_id = hs_list_get_mcgid(idx, h->ext_table);
	if (mcg_id) {
		mcgid_idx = mcg_idx(h, mcg_id);
		hs_lock_list(mcgid_idx, h->ext_table);
		hs_list_add_nolock(idx, mcgid_idx, h->ext_table);
		cnt = (int *)&h->ext_stored_pages[mcg_id];
		if (*cnt == 0) {
			*cnt = 1;
			hs_info("extent add OK, finish ext_id = %d.\n", ext_id);
		} else {
			bool prev, next;

			(*cnt)++;
			prev = prev_is_cont(h, ext_id, mcg_id);
			next = next_is_cont(h, ext_id, mcg_id);
			if (prev && next)
				hs_info("ext_fragment_sub count %d\n", *cnt);
			else if (!prev && !next)
				hs_info("ext_fragment_add count %d\n", *cnt);
		}
		hs_unlock_list(mcgid_idx, h->ext_table);
	}
	if (!hs_list_set_priv(idx, h->ext_table)) {
		hs_warn("ext %d already has private set\n", ext_id);
		BUG();
	}
	hs_info("add ext_id = %d\n", ext_id);
}

/* ------------------------------------------------------------------ */
/* memcg / rmap / lru                                                 */
/* ------------------------------------------------------------------ */
static inline struct smartswap *zram_hs_swap(struct zram *zram)
{
	return zram->hs_swap;
}

void zram_set_memcg(struct zram *zram, u32 index, int mcg_id)
{
	struct smartswap *h = zram_hs_swap(zram);

	if (!h)
		return;
	hs_list_set_mcgid(obj_idx(h, index), h->obj_table, mcg_id);
}

struct mem_cgroup *zram_get_memcg(struct zram *zram, u32 index)
{
	struct smartswap *h = zram_hs_swap(zram);
	int id;

	if (!h)
		return NULL;
	id = hs_list_get_mcgid(obj_idx(h, index), h->obj_table);
	return mem_cgroup_from_id((unsigned short)id);
}

struct mem_cgroup *smartswap_zram_get_memcg(struct zram *zram, u32 index)
{
	return zram_get_memcg(zram, index);
}

void zram_rmap_insert(struct zram *zram, u32 index)
{
	struct smartswap *h = zram_hs_swap(zram);
	int ext, obj;
	unsigned long handle;

	if (!h) {
		hs_warn("NULL zram\n");
		return;
	}
	if (index >= h->nr_objs) {
		hs_warn("index %d out of range\n", index);
		return;
	}
	handle = zram->table[index].handle;
	obj = obj_idx(h, index);
	ext = ext_idx(h, (handle >> 15) & 0xffffffff);
	hs_lock_list(ext, h->obj_table);
	hs_list_add_tail_nolock(obj, ext, h->obj_table);
	hs_unlock_list(ext, h->obj_table);
}

void zram_rmap_erase(struct zram *zram, u32 index)
{
	struct smartswap *h = zram_hs_swap(zram);
	unsigned long handle;
	int ext, obj;

	if (!zram || !h) {
		hs_warn("NULL zram\n");
		return;
	}
	if (index >= h->nr_objs) {
		hs_warn("index %d out of range\n", index);
		return;
	}
	handle = zram->table[index].handle;
	obj = obj_idx(h, index);
	ext = ext_idx(h, (handle >> 15) & 0xffffffff);
	hs_lock_list(ext, h->obj_table);
	hs_list_del_nolock(obj, ext, h->obj_table);
	hs_unlock_list(ext, h->obj_table);
}

void zram_lru_add(struct zram *zram, u32 index, struct mem_cgroup *memcg)
{
	struct smartswap *h = zram_hs_swap(zram);
	memcg_hybs_t *hybs;
	int mcg;

	if (!h || !memcg)
		return;
	hybs = (memcg_hybs_t *)(unsigned long)memcg->android_oem_data1[0];
	if (!hybs)
		return;
	mcg = mcg_idx(h, (int)hybs->memcg->id.id);
	hs_lock_list(mcg, h->obj_table);
	hs_list_add_tail_nolock(obj_idx(h, index), mcg, h->obj_table);
	hs_unlock_list(mcg, h->obj_table);
}

void zram_lru_add_tail(struct zram *zram, u32 index, struct mem_cgroup *memcg)
{
	zram_lru_add(zram, index, memcg);
}

void zram_lru_del(struct zram *zram, u32 index)
{
	struct smartswap *h = zram_hs_swap(zram);
	struct mem_cgroup *memcg;
	int mcg;

	if (!h)
		return;
	memcg = zram_get_memcg(zram, index);
	if (!memcg)
		return;
	mcg = mcg_idx(h, (int)memcg->id.id);
	hs_lock_list(mcg, h->obj_table);
	hs_list_del_nolock(obj_idx(h, index), mcg, h->obj_table);
	hs_unlock_list(mcg, h->obj_table);
}

int zram_rmap_get_extent_index(struct smartswap *h, int ext_id, int *index)
{
	int n = 0, i;
	struct hs_list_head *node;

	if (!h || !index)
		return -EINVAL;
	i = ext_idx(h, ext_id);
	hs_lock_list(i, h->obj_table);
	node = hs_node(i, h->obj_table);
	if (node) {
		u32 cur = node->next;

		while (cur != (u32)i && n < 256) {
			index[n++] = (int)cur;
			node = hs_node(cur, h->obj_table);
			if (!node)
				break;
			cur = node->next;
		}
	}
	hs_unlock_list(i, h->obj_table);
	return n;
}

/* ------------------------------------------------------------------ */
/* page / object allocators                                           */
/* ------------------------------------------------------------------ */
void *smartswap_malloc(size_t size, bool fast, bool nofail)
{
	gfp_t gfp = GFP_KERNEL;

	if (fast)
		gfp |= GFP_ATOMIC;
	if (nofail)
		gfp |= __GFP_NOFAIL;
	return kmalloc(size, gfp);
}

void smartswap_free(const void *mem)
{
	kfree(mem);
}

struct page *smartswap_alloc_page_common(struct smartswap_page_pool *pool, gfp_t gfp)
{
	struct page *page = alloc_pages(gfp, 0);

	if (!page)
		return NULL;
	if (pool) {
		spin_lock(&pool->page_pool_lock);
		list_add(&page->lru, &pool->page_pool_list);
		spin_unlock(&pool->page_pool_lock);
	}
	return page;
}

struct page *smartswap_alloc_page(struct smartswap_page_pool *pool, gfp_t gfp,
				  bool fast, bool nofail)
{
	struct page *page = NULL;
	int i;

	for (i = 0; i < 2; i++) {
		page = smartswap_alloc_page_common(pool, gfp);
		if (page)
			break;
		if (!fast)
			break;
	}
	if (!page && nofail)
		page = smartswap_alloc_page_common(pool, gfp | __GFP_NOFAIL);
	return page;
}

void smartswap_page_recycle(struct page *page, struct smartswap_page_pool *pool)
{
	if (!page)
		return;
	if (pool) {
		spin_lock(&pool->page_pool_lock);
		list_del(&page->lru);
		spin_unlock(&pool->page_pool_lock);
	}
	__free_pages(page, 0);
}

unsigned long smartswap_zsmalloc(struct zs_pool *pool, size_t size,
				 struct smartswap_page_pool *page_pool)
{
	struct zs_ext_para para = {
		.pool = page_pool,
		.alloc_size = size,
		.fast = true,
		.nofail = false,
	};

	return zs_malloc(pool, size, (gfp_t)(unsigned long)&para);
}

unsigned long zram_zsmalloc(struct zs_pool *pool, size_t size, gfp_t gfp)
{
	return zs_malloc(pool, size, gfp);
}

/* ------------------------------------------------------------------ */
/* extent id <-> bitmap bit                                           */
/* ------------------------------------------------------------------ */
static inline int extent_bit2id(struct smartswap *h, u32 bit)
{
	if (bit >= (u32)h->nr_exts) {
		hs_warn("bit = %d invalid\n", (int)bit);
		return -EINVAL;
	}
	return h->nr_exts - 1 - (int)bit;
}

static inline int extent_id2bit(struct smartswap *h, int ext_id)
{
	if (ext_id < 0 || ext_id >= h->nr_exts) {
		hs_warn("ext_id = %d invalid\n", ext_id);
		return -EINVAL;
	}
	return h->nr_exts - 1 - ext_id;
}

static int alloc_bitmap(struct smartswap *h)
{
	unsigned long bit;
	int start = atomic_read(&h->last_alloc_bit);

	if (!h->bitmap) {
		hs_warn("alloc_bitmap NULL\n");
		return -EINVAL;
	}
	for (;;) {
		bit = find_next_zero_bit(h->bitmap, h->nr_exts, start);
		if (bit >= (unsigned long)h->nr_exts) {
			if (start == 0)
				break;
			start = 0;
			continue;
		}
		if (!test_and_set_bit(bit, h->bitmap))
			return (int)bit;
		start = bit + 1;
	}
	return -ENOSPC;
}

int smartswap_alloc_extent(struct smartswap *h, struct mem_cgroup *memcg)
{
	struct fault_out_ctrl *ctrl;
	int bit, ext_id, idx, mcgid;

	if (!h || !memcg)
		return -EINVAL;
	bit = alloc_bitmap(h);
	if (bit < 0)
		return bit;
	ext_id = extent_bit2id(h, bit);
	idx = ext_idx(h, ext_id);
	if (hs_list_get_mcgid(idx, h->ext_table) != 0) {
		hs_warn("extent %d already owned\n", ext_id);
		clear_bit(bit, h->bitmap);
		BUG();
	}
	mcgid = (int)memcg->id.id;
	hs_list_set_mcgid(idx, h->ext_table, mcgid);
	ctrl = &h->fault_out_ctrl[ext_id];
	if (!ctrl->init) {
		memset(ctrl, 0, sizeof(*ctrl));
		ctrl->hs_swap = h;
		ctrl->ext_id = ext_id;
		ctrl->magic = 0x20240506;
		spin_lock_init(&ctrl->lock);
		atomic_set(&ctrl->count, 0);
		init_completion(&ctrl->fault_out_finish_flag);
		INIT_DELAYED_WORK(&ctrl->fault_out_defer_work,
				  (void (*)(struct work_struct *))smartswap_free_extent_fault_out_defer_work);
		ctrl->init = true;
	} else {
		atomic_set(&ctrl->count, 0);
	}
	ctrl->ext_faulting = false;
	atomic_set(&h->last_alloc_bit, bit);
	atomic_inc(&h->stored_exts);
	hs_info("extent_add ext_id = %d, cnt = %d.\n", ext_id, atomic_read(&h->stored_exts));
	return ext_id;
}

void smartswap_free_extent(struct smartswap *h, int ext_id)
{
	int bit;

	if (!h) {
		hs_warn("NULL hs_swap\n");
		return;
	}
	if (ext_id < 0 || ext_id >= h->nr_exts) {
		hs_warn("ext_id = %d invalid\n", ext_id);
		return;
	}
	hs_list_set_mcgid(ext_idx(h, ext_id), h->ext_table, 0);
	bit = extent_id2bit(h, ext_id);
	if (bit >= 0 && !test_and_clear_bit(bit, h->bitmap)) {
		hs_warn("ext_id = %d bit already clear\n", ext_id);
		BUG();
	}
	atomic_dec(&h->stored_exts);
}

bool smartswap_free_extent_defer(struct smartswap *h, int ext_id)
{
	struct fault_out_ctrl *ctrl;

	if (!h)
		return false;
	if (ext_id < 0 || ext_id >= h->nr_exts) {
		hs_warn("ext_id = %d invalid\n", ext_id);
		return false;
	}
	ctrl = &h->fault_out_ctrl[ext_id];
	if (ctrl->magic != 0x20240506)
		hs_warn("bad fault ctrl magic %x\n", ctrl->magic);
	if (!ctrl->ext_faulting)
		return false;
	complete_all(&ctrl->fault_out_finish_flag);
	hs_list_set_mcgid(ext_idx(h, ext_id), h->ext_table, 0);
	queue_delayed_work_on(WQ_UNBOUND, h->fault_out_queue,
			      &ctrl->fault_out_defer_work, msecs_to_jiffies(1250));
	return true;
}

void smartswap_free_extent_fault_out_defer_work(struct work_struct *work)
{
	struct fault_out_ctrl *ctrl = container_of(to_delayed_work(work),
						   struct fault_out_ctrl,
						   fault_out_defer_work);
	struct task_struct *task = ctrl->task_faulting;
	int bit;

	if (task && refcount_dec_and_test(&task->usage))
		put_task_struct(task);
	ctrl->ext_faulting = false;
	atomic_set(&ctrl->count, 0);
	bit = extent_id2bit(ctrl->hs_swap, ctrl->ext_id);
	if (bit >= 0 && !test_and_clear_bit(bit, ctrl->hs_swap->bitmap))
		BUG();
	atomic_dec(&ctrl->hs_swap->stored_exts);
}

int get_memcg_extent(struct smartswap *h, struct mem_cgroup *memcg)
{
	int hidx, cur, ret = -2;

	if (!h || !h->ext_table)
		return -EINVAL;
	if (!memcg)
		return -EINVAL;
	hidx = mcg_idx(h, (int)memcg->id.id);
	hs_lock_list(hidx, h->ext_table);
	cur = hs_node(hidx, h->ext_table)->next;
	while (cur != (u32)hidx) {
		struct hs_list_head *n = hs_node(cur, h->ext_table);

		if (!n)
			break;
		if (hs_list_clear_priv(cur, h->ext_table)) {
			int ext_id = cur - h->nr_objs;

			if (ext_id >= 0 && ext_id < h->nr_exts) {
				ext_fragment_sub(h, ext_id);
				hs_list_del_nolock(cur, hidx, h->ext_table);
				ret = ext_id;
				break;
			}
		}
		cur = n->next;
	}
	hs_unlock_list(hidx, h->ext_table);
	return ret;
}

unsigned long get_memcg_zram_entry(struct smartswap *h, struct mem_cgroup *memcg)
{
	int hidx, cur;
	unsigned long ret = -EINVAL;

	if (!h || !h->obj_table)
		return -EINVAL;
	if (!memcg)
		return -EINVAL;
	hidx = mcg_idx(h, (int)memcg->id.id);
	hs_lock_list(hidx, h->obj_table);
	cur = hs_node(hidx, h->obj_table)->next;
	ret = (cur == (u32)hidx) ? (unsigned long)-2 : (unsigned long)cur;
	hs_unlock_list(hidx, h->obj_table);
	return ret;
}

int get_extent_zram_entry(struct smartswap *h, int ext_id)
{
	int idx, cur;

	if (!h || !h->obj_table)
		return -EINVAL;
	if (ext_id < 0 || ext_id >= h->nr_exts) {
		hs_warn("ext_id = %d invalid\n", ext_id);
		return -EINVAL;
	}
	idx = ext_idx(h, ext_id);
	hs_lock_list(idx, h->obj_table);
	cur = hs_node(idx, h->obj_table)->next;
	hs_unlock_list(idx, h->obj_table);
	return (cur == (u32)idx) ? -2 : cur;
}

int zram_get_memcg_coldest_index(struct smartswap *h, struct mem_cgroup *memcg,
				 int *index, int max_cnt)
{
	int hidx, cur, n = 0;

	if (!h || !memcg || !index || max_cnt <= 0)
		return -EINVAL;
	hidx = mcg_idx(h, (int)memcg->id.id);
	hs_lock_list(hidx, h->obj_table);
	cur = hs_node(hidx, h->obj_table)->next;
	while (cur != (u32)hidx && n < max_cnt) {
		struct hs_list_head *node = hs_node(cur, h->obj_table);

		if (!node)
			break;
		index[n++] = cur;
		cur = node->prev;
	}
	hs_unlock_list(hidx, h->obj_table);
	return n;
}

void smartswap_zram_lru_add(struct zram *zram, u32 index, struct mem_cgroup *memcg)
{
	zram_lru_add(zram, index, memcg);
}

void smartswap_zram_lru_del(struct zram *zram, u32 index)
{
	zram_lru_del(zram, index);
}

/* ------------------------------------------------------------------ */
/* tracking                                                           */
/* ------------------------------------------------------------------ */
void smartswap_track(struct zram *zram, u32 index, struct mem_cgroup *memcg)
{
	struct smartswap *h = zram->hs_swap;
	memcg_hybs_t *hybs;

	if (!h)
		return;
	if (!memcg) {
		atomic64_inc(&smartswap_stat->null_memcg_skip_track_cnt);
		return;
	}
	hybs = (memcg_hybs_t *)(unsigned long)memcg->android_oem_data1[0];
	if (!hybs) {
		atomic64_inc(&smartswap_stat->null_memcg_skip_track_cnt);
		return;
	}
	hs_list_set_mcgid(obj_idx(h, index), h->obj_table, (int)memcg->id.id);
	atomic64_inc(&hybs->smartswap_stored_pages);
	atomic64_add(PAGE_SIZE, &hybs->smartswap_stored_size);
	atomic_inc(&hybs->smartswap_extcnt);
	if (atomic_read(&hybs->smartswap_extcnt) > atomic_read(&hybs->smartswap_peakextcnt))
		atomic_set(&hybs->smartswap_peakextcnt, atomic_read(&hybs->smartswap_extcnt));
	atomic64_inc(&smartswap_stat->stored_pages);
	atomic64_add(PAGE_SIZE, &smartswap_stat->stored_size);
}

void smartswap_untrack(struct zram *zram, u32 index)
{
	struct smartswap *h = zram->hs_swap;
	struct mem_cgroup *memcg;
	memcg_hybs_t *hybs;

	if (!h)
		return;
	memcg = zram_get_memcg(zram, index);
	if (!memcg)
		return;
	hybs = (memcg_hybs_t *)(unsigned long)memcg->android_oem_data1[0];
	if (!hybs)
		return;
	hs_list_set_mcgid(obj_idx(h, index), h->obj_table, 0);
	atomic64_dec(&hybs->smartswap_stored_pages);
	atomic64_sub(PAGE_SIZE, &hybs->smartswap_stored_size);
	atomic_dec(&hybs->smartswap_extcnt);
	atomic64_dec(&smartswap_stat->stored_pages);
	atomic64_sub(PAGE_SIZE, &smartswap_stat->stored_size);
}

bool smartswap_delete(struct zram *zram, u32 index)
{
	struct smartswap *h = zram->hs_swap;
	struct mem_cgroup *memcg;

	if (!h || index >= h->nr_objs)
		return false;
	memcg = zram_get_memcg(zram, index);
	if (memcg)
		smartswap_untrack(zram, index);
	zram_rmap_erase(zram, index);
	return true;
}

void smartswap_mem_cgroup_deinit(struct mem_cgroup *memcg)
{
	smartswap_memcg_deinit(memcg);
}

void mem_cgroup_id_remove_hook(void *data, struct mem_cgroup *memcg)
{
	smartswap_memcg_deinit(memcg);
}

/* ------------------------------------------------------------------ */
/* io extent helpers                                                  */
/* ------------------------------------------------------------------ */
static int smartswap_map_pages(struct zram *zram, struct page **pages, int nr,
			       struct bio *bio)
{
	int i;

	for (i = 0; i < nr; i++) {
		if (!pages[i])
			return -EINVAL;
		if (bio_add_page(bio, pages[i], PAGE_SIZE, 0) != PAGE_SIZE)
			return -EINVAL;
	}
	return 0;
}

struct io_extent *alloc_io_extent(struct smartswap_page_pool *pool, bool fast,
				  bool nofail)
{
	struct io_extent *ext;
	int i;

	ext = smartswap_malloc(sizeof(*ext), fast, nofail);
	if (!ext)
		return NULL;
	memset(ext, 0, sizeof(*ext));
	ext->pool = pool;
	for (i = 0; i < IO_EXTENT_PAGES; i++) {
		ext->pages[i] = smartswap_alloc_page(pool, GFP_KERNEL, fast, nofail);
		if (!ext->pages[i]) {
			while (--i >= 0)
				smartswap_page_recycle(ext->pages[i], pool);
			smartswap_free(ext);
			return NULL;
		}
	}
	return ext;
}

void discard_io_extent(struct io_extent *ext, unsigned int nr)
{
	int i;

	if (!ext)
		return;
	for (i = 0; i < IO_EXTENT_PAGES && i < (int)nr; i++) {
		if (ext->pages[i])
			smartswap_page_recycle(ext->pages[i], ext->pool);
		ext->pages[i] = NULL;
	}
	smartswap_free(ext);
}

unsigned long smartswap_extent_create(struct mem_cgroup *mcg, int *ext_id,
				      struct smartswap_buffer *buf, void *private)
{
	struct zram *zram = buf->zram;
	struct smartswap *h = zram->hs_swap;
	struct io_extent *ext;
	int id, i;

	if (!h || !mcg || !ext_id)
		return 0;
	ext = alloc_io_extent(buf->pool, false, false);
	if (!ext)
		return 0;
	id = smartswap_alloc_extent(h, mcg);
	if (id < 0) {
		discard_io_extent(ext, IO_EXTENT_PAGES);
		return 0;
	}
	ext->ext_id = id;
	ext->zram = zram;
	ext->mcg = mcg;
	ext->cnt = 0;
	for (i = 0; i < IO_EXTENT_PAGES && buf->dest_pages[i]; i++) {
		ext->index[i] = page_to_pfn(buf->dest_pages[i]);
		ext->cnt++;
	}
	*ext_id = id;
	(void)private;
	return (unsigned long)ext->cnt * PAGE_SIZE;
}

void smartswap_extent_register(void *private, struct smartswap_io_req *req)
{
	struct schedule_para *para = private;
	struct smartswap_entry *entry;
	struct smartswap_segment *seg;

	if (!para || !req)
		return;
	entry = para->io_entry;
	seg = req->segment;
	if (!entry || !seg)
		return;
	list_add_tail(&entry->list, &seg->io_entries);
	if (seg->extent_cnt < SMARTSEG_ENTRIES)
		seg->io_entries_fifo[seg->extent_cnt] = entry;
	seg->extent_cnt++;
	seg->page_cnt += entry->pages_sz;
	req->page_cnt += entry->pages_sz;
	req->segment_cnt++;
}

void smartswap_extent_objs_del(struct zram *zram, u32 index)
{
	struct smartswap *h = zram->hs_swap;

	if (!h)
		return;
	zram_rmap_erase(zram, index);
}

int smartswap_find_extent_by_idx(unsigned long eswpentry,
				 struct smartswap_buffer *buf, void *private)
{
	struct smartswap *h = buf->zram->hs_swap;

	if (!h)
		return -EINVAL;
	return ext_idx(h, (int)(eswpentry >> 15));
}

int smartswap_find_extent_by_memcg(struct mem_cgroup *mcg,
				   struct smartswap_buffer *buf, void *private)
{
	struct smartswap *h = buf->zram->hs_swap;

	if (!h)
		return -EINVAL;
	return get_memcg_extent(h, mcg);
}

void smartswap_extent_exception(enum smartswap_scene scene, void *private)
{
	struct schedule_para *para = private;

	if (!para)
		return;
	if (para->io_entry)
		smartswap_error_record(SCENE_FAULT_OUT_IO_FAIL, 0,
				       para->io_entry->ext_id, NULL);
}

void smartswap_extent_destroy(void *private, enum smartswap_scene scene)
{
	struct schedule_para *para = private;
	struct smartswap_entry *entry;

	if (!para)
		return;
	entry = para->io_entry;
	if (!entry)
		return;
	list_del(&entry->list);
	if (entry->private)
		discard_io_extent(entry->private, entry->pages_sz);
	if (entry->dest_pages)
		smartswap_free(entry->dest_pages);
	smartswap_free(entry);
	para->io_entry = NULL;
}

/* ------------------------------------------------------------------ */
/* bio engine                                                         */
/* ------------------------------------------------------------------ */
struct smartswap_segment *smartswap_segment_alloc(struct smartswap_io_req *req)
{
	struct smartswap_segment *seg;

	seg = kzalloc(sizeof(*seg), GFP_NOIO);
	if (!seg)
		return NULL;
	INIT_LIST_HEAD(&seg->io_entries);
	seg->req = req;
	seg->bio_result = 0;
	return seg;
}

void smartswap_segment_free(struct smartswap_io_req *req,
			    struct smartswap_segment *seg)
{
	if (!seg)
		return;
	if (seg->endio_work.func)
		cancel_work_sync(&seg->endio_work);
	kfree(seg);
}

int smartswap_submit_bio(struct smartswap_segment *seg)
{
	struct smartswap_io_req *req;
	struct bio *bio;
	struct smartswap_entry *entry;
	sector_t sector;
	struct block_device *bdev;

	if (!seg || !seg->req)
		return -EINVAL;
	req = seg->req;
	bdev = req->io_para.bdev;
	if (!bdev)
		return -EINVAL;
	bio = bio_alloc(bdev, seg->page_cnt, req->io_para.scene == SCENE_FAULT_OUT ?
			REQ_OP_READ : REQ_OP_WRITE, GFP_NOIO);
	if (!bio)
		return -ENOMEM;
	bio->bi_iter.bi_sector = seg->segment_sector;
	bio->bi_end_io = smartswap_end_io;
	bio->bi_private = seg;
	seg->time.submit_bio = ktime_get();
	list_for_each_entry(entry, &seg->io_entries, list) {
		sector = entry->addr;
		bio->bi_iter.bi_sector = sector;
		if (smartswap_map_pages(req->io_para.private ? req->io_para.private : NULL,
					entry->dest_pages, entry->pages_sz, bio))
			break;
	}
	submit_bio(bio);
	return 0;
}

void smartswap_end_io(struct bio *bio)
{
	struct smartswap_segment *seg = bio->bi_private;

	if (!seg) {
		bio_put(bio);
		return;
	}
	seg->time.end_io = ktime_get();
	seg->bio_result = blk_status_to_errno(bio->bi_status);
	bio_put(bio);
	queue_work(system_wq, &seg->endio_work);
}

int smartswap_read_extent(void *io_handler, struct smartswap_entry *entry)
{
	struct smartswap_io_req *req = io_handler;

	if (!req || !entry)
		return -EINVAL;
	atomic_inc(&req->extent_inflight);
	if (entry->private) {
		struct io_extent *ext = entry->private;

		ext->real_load = entry->pages_sz;
	}
	return 0;
}

int smartswap_write_extent(void *io_handler, struct smartswap_entry *entry)
{
	return smartswap_read_extent(io_handler, entry);
}

int smartswap_io_extent(void *io_handler, struct smartswap_entry *entry)
{
	struct schedule_para *para = io_handler;

	if (!para || !entry)
		return -EINVAL;
	if (!entry->dest_pages)
		return -EINVAL;
	return smartswap_io_submit(para->io_entry ? para->io_entry->manager_private : NULL,
				   true);
}

void *smartswap_plug_start(struct smartswap_io *io_para)
{
	struct schedule_para *para;
	int node = numa_node_id();

	para = kzalloc(sizeof(*para), GFP_NOIO);
	if (!para)
		return NULL;
	para->priv.scene = io_para->scene;
	para->priv.zram = io_para->private;
	INIT_LIST_HEAD(&para->priv.page_pool.page_pool_list);
	spin_lock_init(&para->priv.page_pool.page_pool_lock);
	perf_begin(&para->record, ktime_get(), 0, io_para->scene, 0);
	(void)node;
	return para;
}

int smartswap_io_submit(struct smartswap_io_req *req, bool wait)
{
	int ret;

	if (!req)
		return -EINVAL;
	req->segment = smartswap_segment_alloc(req);
	if (!req->segment)
		return -ENOMEM;
	ret = smartswap_submit_bio(req->segment);
	if (ret)
		return ret;
	if (wait)
		wait_for_completion_io_timeout(&req->io_end_flag, msecs_to_jiffies(1000));
	return ret;
}

int smartswap_plug_finish(void *io_handler)
{
	struct schedule_para *para = io_handler;

	if (!para)
		return -EINVAL;
	if (para->io_entry)
		smartswap_extent_destroy(para, para->priv.scene);
	perf_end(&para->record);
	kfree(para);
	return 0;
}

void smartswap_plug_complete(void *data)
{
	struct completion *done = data;

	if (done)
		complete_all(done);
}

void smartswap_flush_done(struct smartswap_entry *entry, int result,
			  struct smartswap_io_req *req)
{
	if (req)
		complete_all(&req->io_end_flag);
}

void smartswap_io_err_proc(struct smartswap_io_req *req,
			   struct smartswap_segment *seg)
{
	if (!req || !seg)
		return;
	atomic64_inc(&smartswap_stat->io_fail_cnt[req->io_para.scene]);
	smartswap_error_record(SCENE_FAULT_OUT_IO_FAIL, seg->request_index, 0, NULL);
}

void smartswap_io_end_work(struct work_struct *work)
{
	struct smartswap_segment *seg = container_of(work, struct smartswap_segment,
						     endio_work);
	struct smartswap_io_req *req = seg->req;

	if (seg->bio_result)
		smartswap_io_err_proc(req, seg);
	if (req) {
		atomic_dec(&req->extent_inflight);
		complete_all(&req->io_end_flag);
	}
	smartswap_segment_free(req, seg);
}

/* ------------------------------------------------------------------ */
/* per-memcg reclaim                                                  */
/* ------------------------------------------------------------------ */
int smartswap_permcg_sz(struct mem_cgroup *mcg, void *data)
{
	struct mem_cgroup *target = data;

	if (!mcg || !target)
		return 0;
	return atomic64_read(&((memcg_hybs_t *)(unsigned long)mcg->android_oem_data1[0])->smartswap_stored_size);
}

bool is_smartswap_reclaim_work_running(void)
{
	return atomic_read(&global_settings.reclaim_in_pause) == 0;
}

unsigned long smartswap_reclaim_in(unsigned long size)
{
	struct mem_cgroup *memcg = NULL;
	unsigned long done = 0;
	int ret;

	while (done < size) {
		memcg = get_next_memcg(memcg);
		if (!memcg)
			break;
		ret = smartswap_batch_out(memcg, size - done, false);
		if (ret > 0)
			done += ret;
	}
	return done;
}

void smartswap_memcg_iter(int (*fn)(struct mem_cgroup *, void *), void *data)
{
	struct mem_cgroup *memcg = NULL;

	while ((memcg = get_next_memcg(memcg)))
		fn(memcg, data);
}

void smartswap_reclaim_work(struct work_struct *work)
{
	struct async_req *rq = container_of(work, struct async_req, work);
	unsigned long reclaimed;

	if (!rq)
		return;
	reclaimed = smartswap_permcg_reclaim(rq->mcg, rq->size, &rq->reclaimined_sz);
	atomic64_add(reclaimed, &smartswap_stat->reclaimin_bytes);
	perf_routine_end(NULL, STAGE_DONE, ktime_get(), 0);
	if (!rq->preload)
		__put_memcg_cache((memcg_hybs_t *)(unsigned long)rq->mcg->android_oem_data1[0]);
	kfree(rq);
}

int smartswap_permcg_reclaim(struct mem_cgroup *mcg, unsigned long size,
			     unsigned long *reclaimed)
{
	unsigned long done = 0;
	int ext_id, ret;

	if (!mcg)
		return -EINVAL;
	while (done < size) {
		ext_id = get_memcg_extent(mcg->android_oem_data1[0] ?
					  ((memcg_hybs_t *)(unsigned long)mcg->android_oem_data1[0])->zram->hs_swap : NULL,
					  mcg);
		if (ext_id < 0)
			break;
		ret = smartswap_fault_out(((memcg_hybs_t *)(unsigned long)mcg->android_oem_data1[0])->zram,
					  ext_id);
		if (ret)
			break;
		done += PAGE_SIZE;
	}
	if (reclaimed)
		*reclaimed += done;
	return done;
}

int smartswap_permcg_reclaimin(struct mem_cgroup *mcg, void *data)
{
	struct async_req *rq;
	int ret;

	rq = kzalloc(sizeof(*rq), GFP_ATOMIC);
	if (!rq)
		return -ENOMEM;
	rq->mcg = mcg;
	rq->size = *(unsigned long *)data;
	rq->preload = false;
	INIT_WORK(&rq->work, smartswap_reclaim_work);
	ret = queue_work(smartswap_get_reclaim_workqueue(), &rq->work);
	if (!ret)
		kfree(rq);
	return ret;
}

int smartswap_batch_out(struct mem_cgroup *mcg, unsigned long size, bool preload)
{
	struct smartswap_buffer buf;
	unsigned long done = 0;
	int ext_id, ret;

	if (!mcg)
		return -EINVAL;
	memset(&buf, 0, sizeof(buf));
	buf.zram = ((memcg_hybs_t *)(unsigned long)mcg->android_oem_data1[0])->zram;
	if (!buf.zram)
		return -EINVAL;
	while (done < size) {
		ext_id = get_memcg_extent(buf.zram->hs_swap, mcg);
		if (ext_id < 0)
			break;
		ret = smartswap_fault_out(buf.zram, ext_id);
		if (ret)
			break;
		done += PAGE_SIZE;
	}
	atomic64_inc(&smartswap_stat->batchout_cnt);
	atomic64_add(done, &smartswap_stat->batchout_bytes);
	(void)preload;
	return done;
}

int smartswap_fault_out(struct zram *zram, u32 index)
{
	struct smartswap *h;
	struct mem_cgroup *memcg;
	memcg_hybs_t *hybs;
	int ext_id, ret = 0;

	if (!zram)
		return -EINVAL;
	h = zram->hs_swap;
	if (!h)
		return -EINVAL;
	memcg = zram_get_memcg(zram, index);
	if (!memcg)
		return -EINVAL;
	hybs = (memcg_hybs_t *)(unsigned long)memcg->android_oem_data1[0];
	if (!hybs || !hybs->zram)
		return -EINVAL;
	ext_id = (int)(zram->table[index].handle >> 15);
	if (ext_id < 0 || ext_id >= h->nr_exts)
		return -EINVAL;
	atomic64_inc(&hybs->smartswap_allfaultcnt);
	atomic64_inc(&smartswap_stat->fault_cnt);
	if (smartswap_reach_life_protect())
		return -ENOSPC;
	/* fault the page out into its e-swap extent */
	if (h->fault_out_ctrl[ext_id].ext_faulting)
		return -EBUSY;
	h->fault_out_ctrl[ext_id].ext_faulting = true;
	h->fault_out_ctrl[ext_id].task_faulting = current;
	atomic64_inc(&hybs->smartswap_faultcnt);
	if (!ret)
		set_bit(ZRAM_FROM_SMARTSWAP, &zram->table[index].flags);
	h->fault_out_ctrl[ext_id].ext_faulting = false;
	return ret;
}

void smartswap_force_reclaim(struct mem_cgroup *mcg)
{
	if (mcg)
		smartswap_batch_out(mcg, ULONG_MAX, false);
}

void smartswap_memcg_deinit(struct mem_cgroup *memcg)
{
	struct smartswap *h = global_settings.zram ? global_settings.zram->hs_swap : NULL;
	memcg_hybs_t *hybs;

	if (!memcg)
		return;
	hybs = (memcg_hybs_t *)(unsigned long)memcg->android_oem_data1[0];
	if (!hybs)
		return;
	if (h)
		smartswap_check_extent(h);
	__put_memcg_cache(hybs);
	memcg->android_oem_data1[0] = 0;
}

/* ------------------------------------------------------------------ */
/* shrinker helpers                                                   */
/* ------------------------------------------------------------------ */
unsigned long smartshrink_active_list(struct mem_cgroup *memcg,
				      unsigned long nr_to_scan,
				      struct lruvec *lruvec, enum lru_list lru)
{
	if (!lruvec)
		return 0;
	return nr_to_scan;
}

unsigned long smartshrink_inactive_list(struct mem_cgroup *memcg,
					unsigned long nr_to_scan,
					struct lruvec *lruvec, enum lru_list lru)
{
	if (!lruvec)
		return 0;
	return nr_to_scan;
}

unsigned long smartshrink_list_mglru(struct mem_cgroup *memcg,
				     unsigned long nr_to_scan,
				     struct lruvec *lruvec, enum lru_list lru,
				     struct scan_control *sc)
{
	if (!memcg || !lruvec)
		return 0;
	return smartshrink_inactive_list(memcg, nr_to_scan, lruvec, lru);
}
