// SPDX-License-Identifier: GPL-2.0
/*
 * Meizu binary print (mzbp) fixed-slot memory pool.
 *
 * Reconstructed from the M2461 vendor_dlkm mzbp.ko (no source available).
 */

#include "mzbp.h"

struct mzbp_memory_pool *alloc_mzbp_memory_pool(const size_t slot_size, const size_t slot_count)
{
	struct mzbp_memory_pool *pool;
	size_t bitmap_size;

	pool = kmalloc(sizeof(*pool), GFP_KERNEL);
	if (!pool) {
		pr_err("%s: alloc memory failed.\n", __func__);
		return NULL;
	}

	pool->memory = vmalloc(slot_size * slot_count);
	if (!pool->memory) {
		kfree(pool);
		return NULL;
	}

	bitmap_size = ALIGN(slot_count, 64);
	pool->used_bitmap = vmalloc(bitmap_size);
	if (!pool->used_bitmap) {
		vfree(pool->memory);
		kfree(pool);
		return NULL;
	}
	memset(pool->used_bitmap, 0, bitmap_size);

	pool->mem_slot_size = slot_size;
	pool->mem_slot_count = slot_count;
	pool->alloc_slot_off = 0;
	pool->alloc_failed_slot_count = slot_count + 1;
	memset(&pool->memory_lock, 0, sizeof(pool->memory_lock));

	return pool;
}

/* ROM keeps this as a standalone symbol; prevent the compiler from inlining it. */
static noinline int mzbp_bitmap_search_zero(unsigned long *bitmap, size_t start,
				   size_t size, size_t bits, size_t *outoff)
{
	size_t i, j;

	if (start >= size)
		return 0;

	for (i = start; i + bits <= size; i++) {
		for (j = 0; j < bits; j++) {
			if (test_bit(i + j, bitmap))
				break;
		}
		if (j == bits) {
			*outoff = i;
			return 1;
		}
	}

	return 0;
}

void *mzbp_memory_pool_alloc_memory(struct mzbp_memory_pool *pool, const size_t size)
{
	size_t slot_size = pool->mem_slot_size;
	size_t slot_count = pool->mem_slot_count;
	size_t slots = (size + slot_size + 7) / slot_size;
	size_t off = 0;
	unsigned long flags;
	size_t i;

	if (slots > slot_count)
		return NULL;
	if (slots >= pool->alloc_failed_slot_count)
		return NULL;

	for (;;) {
		int found = 0;
		bool conflict = false;

		if (!found)
			found = mzbp_bitmap_search_zero(pool->used_bitmap,
							pool->alloc_slot_off,
							slot_count, slots, &off);
		if (!found)
			found = mzbp_bitmap_search_zero(pool->used_bitmap, 0,
							slot_count, slots, &off);
		if (!found) {
			pool->alloc_failed_slot_count = slots;
			return NULL;
		}

		pool->alloc_slot_off = off;

		spin_lock_irqsave(&pool->memory_lock.mtx, flags);
		for (i = 0; i < slots; i++) {
			if (test_bit(off + i, pool->used_bitmap)) {
				conflict = true;
				break;
			}
		}
		if (!conflict) {
			for (i = 0; i < slots; i++)
				set_bit(off + i, pool->used_bitmap);
			spin_unlock_irqrestore(&pool->memory_lock.mtx, flags);
			break;
		}
		spin_unlock_irqrestore(&pool->memory_lock.mtx, flags);
	}

	{
		char *mem = pool->memory + off * slot_size;

		*(uint64_t *)mem = slots;
		return mem + 8;
	}
}

void mzbp_memory_pool_free_memory(struct mzbp_memory_pool *pool, void *pt)
{
	unsigned long flags;
	size_t slot_size = pool->mem_slot_size;
	size_t slot_count = pool->mem_slot_count;
	size_t off, slots, i;

	if ((char *)pt < pool->memory + 8 ||
	    (char *)pt > pool->memory + slot_size * slot_count) {
		pr_err("%s: The memory address was mistake..\n", __func__);
		return;
	}

	off = ((char *)pt - pool->memory - 8) / slot_size;
	if (((char *)pt - pool->memory - 8) % slot_size) {
		pr_err("%s: The memory address was broken..\n", __func__);
		return;
	}

	spin_lock_irqsave(&pool->memory_lock.mtx, flags);
	slots = *(uint64_t *)((char *)pt - 8);
	if (off + slots > slot_count) {
		spin_unlock_irqrestore(&pool->memory_lock.mtx, flags);
		pr_err("%s: The slot size[%lu] was mistake..\n", __func__, slots);
		return;
	}
	for (i = off; i < off + slots; i++)
		clear_bit(i, pool->used_bitmap);
	spin_unlock_irqrestore(&pool->memory_lock.mtx, flags);

	pool->alloc_slot_off = off;
	pool->alloc_failed_slot_count = slot_count + 1;
}

void free_mzbp_memory_pool(struct mzbp_memory_pool *pool)
{
	size_t i;

	for (i = 0; i < pool->mem_slot_count; i++) {
		if (test_bit(i, pool->used_bitmap))
			BUG();
	}

	vfree(pool->used_bitmap);
	vfree(pool->memory);
	kfree(pool);
}
