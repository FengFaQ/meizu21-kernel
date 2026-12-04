// SPDX-License-Identifier: GPL-2.0
/*
 * cnss_prealloc - Qualcomm CNSS pre-allocated memory pool (vendor module).
 *
 * Reconstructed from the vendor cnss_prealloc.ko (ROM image).  The module owns
 * a small set of mempools backed by dedicated kmem caches; WLAN modules call
 * wcnss_prealloc_get()/wcnss_prealloc_put() instead of the regular allocator
 * for buffers that must be available in atomic context after cold boot.
 *
 * Pool sizes, counts, cache names, chip ids and every message string below are
 * read straight out of the ROM .data/.rodata; the state machine follows its
 * disassembly.  See 07-verify/REBUILD-cnss_prealloc.md.
 */

#include <linux/kernel.h>
#include <linux/mempool.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/slab.h>
#include <linux/types.h>

/* Number of entries in every pool description table. */
#define CNSS_PREALLOC_POOL_SIZE		5

/*
 * Per-pool description.  sizeof() is fixed at 0x50 by the ROM ABI: the mempool
 * pointer sits at offset 0x40 and the cache pointer at 0x48, i.e. the name
 * array (starting at 0x0c) has to be padded up to 0x40.  Any name length in
 * [45, 52] yields the same layout and the same .data bytes.
 */
#define CNSS_PREALLOC_NAME_LEN		48

struct cnss_prealloc_pool {
	unsigned long size;
	unsigned int count;
	char name[CNSS_PREALLOC_NAME_LEN];
	mempool_t *mempool;
	struct kmem_cache *cache;
};

/* Device ids accepted by cnss_assign_prealloc_pool(). */
#define CNSS_DEVICE_ID_WCN6750		0x6750
#define CNSS_DEVICE_ID_ADRASTEA		0xabcd

/* Active pool table and its entry count (both are global in the ROM). */
struct cnss_prealloc_pool *cnss_pools;
unsigned int cnss_prealloc_pool_size = CNSS_PREALLOC_POOL_SIZE;

static struct cnss_prealloc_pool cnss_pools_wcn6750[] = {
	{ .size = SZ_8K,   .count = 2,  .name = "cnss-pool-8k" },
	{ .size = SZ_16K,  .count = 8,  .name = "cnss-pool-16k" },
	{ .size = SZ_32K,  .count = 11, .name = "cnss-pool-32k" },
	{ .size = SZ_64K,  .count = 15, .name = "cnss-pool-64k" },
	{ .size = SZ_128K, .count = 4,  .name = "cnss-pool-128k" },
};

static struct cnss_prealloc_pool cnss_pools_adrastea[] = {
	{ .size = SZ_8K,   .count = 2,  .name = "cnss-pool-8k" },
	{ .size = SZ_16K,  .count = 10, .name = "cnss-pool-16k" },
	{ .size = SZ_32K,  .count = 8,  .name = "cnss-pool-32k" },
	{ .size = SZ_64K,  .count = 4,  .name = "cnss-pool-64k" },
	{ .size = SZ_128K, .count = 2,  .name = "cnss-pool-128k" },
};

static struct cnss_prealloc_pool cnss_pools_default[] = {
	{ .size = SZ_8K,   .count = 16, .name = "cnss-pool-8k" },
	{ .size = SZ_16K,  .count = 16, .name = "cnss-pool-16k" },
	{ .size = SZ_32K,  .count = 22, .name = "cnss-pool-32k" },
	{ .size = SZ_64K,  .count = 38, .name = "cnss-pool-64k" },
	{ .size = SZ_128K, .count = 10, .name = "cnss-pool-128k" },
};

/*
 * Pick the pool table for a chip.  0xabcd selects the Adrastea table, 0x6750
 * the WCN6750 table, anything else the generic table.
 */
void cnss_assign_prealloc_pool(unsigned long device_id)
{
	pr_info("cnss_prealloc: assign cnss pool for device id 0x%lx",
		device_id);

	if (device_id == CNSS_DEVICE_ID_ADRASTEA)
		cnss_pools = cnss_pools_adrastea;
	else if (device_id == CNSS_DEVICE_ID_WCN6750)
		cnss_pools = cnss_pools_wcn6750;
	else
		cnss_pools = cnss_pools_default;

	cnss_prealloc_pool_size = ARRAY_SIZE(cnss_pools_default);
}

/*
 * Create the kmem cache and the mempool of every pool entry.  Failure of one
 * entry never aborts the loop: the pool simply stays unavailable.
 */
void cnss_initialize_prealloc_pool(unsigned long device_id)
{
	int i;

	cnss_assign_prealloc_pool(device_id);

	for (i = 0; i < cnss_prealloc_pool_size; i++) {
		cnss_pools[i].cache = kmem_cache_create_usercopy(
			cnss_pools[i].name, cnss_pools[i].size, 0,
			SLAB_ACCOUNT, 0, cnss_pools[i].size, NULL);
		if (!cnss_pools[i].cache) {
			pr_err("cnss_prealloc: cache %s failed\n",
			       cnss_pools[i].name);
			continue;
		}

		cnss_pools[i].mempool = mempool_create(cnss_pools[i].count,
						       mempool_alloc_slab,
						       mempool_free_slab,
						       cnss_pools[i].cache);
		if (!cnss_pools[i].mempool) {
			pr_err("cnss_prealloc: mempool %s failed\n",
			       cnss_pools[i].name);
			kmem_cache_destroy(cnss_pools[i].cache);
			cnss_pools[i].cache = NULL;
			continue;
		}

		pr_info("cnss_prealloc: created mempool %s of min size %d * %zu\n",
			cnss_pools[i].name, cnss_pools[i].count,
			cnss_pools[i].size);
	}
}

void cnss_deinitialize_prealloc_pool(void)
{
	int i;

	if (!cnss_pools || !cnss_prealloc_pool_size)
		return;

	for (i = 0; i < cnss_prealloc_pool_size; i++) {
		pr_info("cnss_prealloc: destroy mempool %s\n",
			cnss_pools[i].name);

		mempool_destroy(cnss_pools[i].mempool);
		kmem_cache_destroy(cnss_pools[i].cache);
		cnss_pools[i].mempool = NULL;
		cnss_pools[i].cache = NULL;
	}
}

/*
 * GFP flags for a pool allocation.  Sleeping flags are only safe outside
 * interrupt/atomic context, with IRQs enabled and outside an RCU read-side
 * critical section; everything else gets GFP_ATOMIC.  Both variants zero the
 * buffer.
 */
static gfp_t cnss_prealloc_gfp(void)
{
	if (in_interrupt() || in_atomic() || irqs_disabled() ||
	    rcu_preempt_depth())
		return GFP_ATOMIC | __GFP_ZERO;

	return GFP_KERNEL | __GFP_ZERO;
}

/*
 * Get a buffer of at least @size bytes from the smallest pool able to hold it,
 * or NULL if no pool does.  Requests smaller than the smallest pool are
 * rejected (they should use the regular allocator).
 */
void *wcnss_prealloc_get(size_t size)
{
	struct cnss_prealloc_pool *pool;
	gfp_t gfp;
	void *ret;
	int i;

	if (!cnss_pools)
		return NULL;

	gfp = cnss_prealloc_gfp();

	if (size < cnss_pools[0].size)
		return NULL;

	for (i = 0; i < cnss_prealloc_pool_size; i++) {
		pool = &cnss_pools[i];

		if (pool->size < size)
			continue;
		if (!pool->mempool)
			continue;

		ret = mempool_alloc(pool->mempool, gfp);
		if (ret)
			return ret;
	}

	return NULL;
}

/*
 * Return a buffer obtained from wcnss_prealloc_get().  The owning pool is
 * identified by the kmem cache of the slab backing the pointer; 1 is returned
 * when the buffer was freed to a pool, 0 when the pointer was not ours.
 *
 * struct slab reuses struct page storage and its kmem_cache pointer lives in
 * the word that struct page calls mapping (offset 0x18), so reading
 * folio->mapping for a slab folio yields the cache pointer -- exactly what the
 * ROM compares against each pool's cache.
 */
int wcnss_prealloc_put(void *ptr)
{
	struct folio *folio;
	struct kmem_cache *cache;
	int i;

	if (!ptr)
		return 0;
	if (!cnss_pools)
		return 0;

	if (!virt_addr_valid(ptr))
		return 0;

	folio = virt_to_folio(ptr);
	if (!folio_test_slab(folio) || !folio)
		return 0;

	cache = (struct kmem_cache *)folio->mapping;
	if (!cache)
		return 0;

	if (!cnss_prealloc_pool_size)
		return 0;

	i = 0;
	do {
		if (cnss_pools[i].cache == cache)
			break;
		i++;
	} while (i < cnss_prealloc_pool_size);

	if (i < 0 || i >= cnss_prealloc_pool_size)
		return 0;

	if (!cnss_pools[i].mempool)
		return 0;

	mempool_free(ptr, cnss_pools[i].mempool);

	return 1;
}

/* Kept for ABI compatibility with modules that call it; no state to check. */
void wcnss_prealloc_check_memory_leak(void)
{
}

int wcnss_pre_alloc_reset(void)
{
	return -EOPNOTSUPP;
}

int __init init_module(void)
{
	struct device_node *np;

	np = of_find_node_with_property(NULL, "qcom,wlan");
	if (!np)
		return -ENODEV;

	while (!of_device_is_available(np)) {
		np = of_find_node_with_property(np, "qcom,wlan");
		if (!np)
			return -ENODEV;
	}

	return 0;
}

void __exit cleanup_module(void)
{
}

static inline initcall_t __maybe_unused __inittest(void)
{
	return init_module;
}

static inline exitcall_t __maybe_unused __exittest(void)
{
	return cleanup_module;
}

___ADDRESSABLE(init_module, __initdata);
___ADDRESSABLE(cleanup_module, __exitdata);

/*
 * Export statements are grouped here so that __ksymtab keeps the ROM order.
 */
EXPORT_SYMBOL(cnss_initialize_prealloc_pool);
EXPORT_SYMBOL(cnss_deinitialize_prealloc_pool);
EXPORT_SYMBOL(wcnss_prealloc_get);
EXPORT_SYMBOL(wcnss_prealloc_put);
EXPORT_SYMBOL(wcnss_prealloc_check_memory_leak);
EXPORT_SYMBOL(wcnss_pre_alloc_reset);

MODULE_LICENSE("GPL v2");
MODULE_DESCRIPTION("CNSS prealloc driver");
