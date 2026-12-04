// SPDX-License-Identifier: GPL-2.0
/*
 * Meizu binary print (mzbp) singleton instance and mzid allocator.
 *
 * Reconstructed from the M2461 vendor_dlkm mzbp.ko (no source available).
 */

#include "mzbp.h"

struct mzbp_singleton {
	bool inited;
	void *mgr;
	spinlock_t mtx;
};

static struct mzbp_singleton g_trigger_mgr_instance;
static struct mzbp_singleton g_logger_mgr_instance;
static struct mzbp_singleton g_format_mgr_instance;
static atomic_t g_tid_pool;

int open_mzbp_mzid_allocator(struct mzbp_mzid_allocator *allocator)
{
	allocator->idpool.atomic.counter = 0;
	allocator->mid = 3;
	allocator->tid = (uint16_t)atomic_inc_return(&g_tid_pool);

	return 0;
}

mzid_t mzbp_mzid_allocator_alloc_mzid(struct mzbp_mzid_allocator *allocator)
{
	union __mzid id;

	id.sid = (uint32_t)atomic_fetch_inc(&allocator->idpool.atomic);
	id.tid = allocator->tid;
	id.mid = allocator->mid;

	return id;
}

void close_mzbp_mzid_allocator(struct mzbp_mzid_allocator *allocator)
{
}

static struct mzbp_trigger_mgr *trigger_mgr_instance_get(void)
{
	unsigned long flags;

	spin_lock_irqsave(&g_trigger_mgr_instance.mtx, flags);
	if (!g_trigger_mgr_instance.inited) {
		g_trigger_mgr_instance.mgr = alloc_mzbp_trigger_mgr();
		BUG_ON(!g_trigger_mgr_instance.mgr);
		g_trigger_mgr_instance.inited = true;
	}
	spin_unlock_irqrestore(&g_trigger_mgr_instance.mtx, flags);

	return mzbp_trigger_mgr_get((struct mzbp_trigger_mgr *)g_trigger_mgr_instance.mgr);
}

struct mzbp_trigger_mgr *mzbp_trigger_mgr_get_instance(void)
{
	return trigger_mgr_instance_get();
}

static struct mzbp_logger_mgr *logger_mgr_instance_get(void)
{
	unsigned long flags;

	spin_lock_irqsave(&g_logger_mgr_instance.mtx, flags);
	if (!g_logger_mgr_instance.inited) {
		g_logger_mgr_instance.mgr = alloc_mzbp_logger_mgr();
		BUG_ON(!g_logger_mgr_instance.mgr);
		g_logger_mgr_instance.inited = true;
	}
	spin_unlock_irqrestore(&g_logger_mgr_instance.mtx, flags);

	return mzbp_logger_mgr_get((struct mzbp_logger_mgr *)g_logger_mgr_instance.mgr);
}

struct mzbp_logger_mgr *mzbp_logger_mgr_get_instance(void)
{
	return logger_mgr_instance_get();
}

static struct mzbp_binary_format_mgr *format_mgr_instance_get(void)
{
	unsigned long flags;

	spin_lock_irqsave(&g_format_mgr_instance.mtx, flags);
	if (!g_format_mgr_instance.inited) {
		g_format_mgr_instance.mgr = alloc_mzbp_binary_format_mgr();
		BUG_ON(!g_format_mgr_instance.mgr);
		g_format_mgr_instance.inited = true;
	}
	spin_unlock_irqrestore(&g_format_mgr_instance.mtx, flags);

	return mzbp_binary_format_mgr_get((struct mzbp_binary_format_mgr *)g_format_mgr_instance.mgr);
}

struct mzbp_binary_format_mgr *mzbp_binary_format_mgr_get_instance(void)
{
	return format_mgr_instance_get();
}

void free_mzbp_singleton_instance(void)
{
	struct mzbp_trigger_mgr *trigger_mgr;
	struct mzbp_logger_mgr *logger_mgr;
	struct mzbp_binary_format_mgr *format_mgr;

	trigger_mgr = mzbp_trigger_mgr_get_instance();
	mzbp_trigger_mgr_put(trigger_mgr);
	mzbp_trigger_mgr_put(trigger_mgr);

	logger_mgr = mzbp_logger_mgr_get_instance();
	mzbp_logger_mgr_put(logger_mgr);
	mzbp_logger_mgr_put(logger_mgr);

	format_mgr = mzbp_binary_format_mgr_get_instance();
	mzbp_binary_format_mgr_put(format_mgr);
	mzbp_binary_format_mgr_put(format_mgr);
}
