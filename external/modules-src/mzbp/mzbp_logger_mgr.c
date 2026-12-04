// SPDX-License-Identifier: GPL-2.0
/*
 * Meizu binary print (mzbp) logger manager.
 *
 * Reconstructed from the M2461 vendor_dlkm mzbp.ko (no source available).
 */

#include "mzbp.h"

struct mzbp_logger_mgr *alloc_mzbp_logger_mgr(void)
{
	struct mzbp_logger_mgr *mgr;

	mgr = kmalloc(sizeof(*mgr), GFP_KERNEL);
	if (!mgr) {
		pr_err("%s: alloc memory faile..\n", __func__);
		return NULL;
	}

	if (open_mzbp_mzid_allocator(&mgr->idpool) < 0) {
		kfree(mgr);
		return NULL;
	}

	INIT_LIST_HEAD(&mgr->loggers);
	kref_init(&mgr->reference.kref);
	mutex_init(&mgr->loggers_lock.mtx);

	return mgr;
}

struct mzbp_logger_mgr *mzbp_logger_mgr_get(struct mzbp_logger_mgr *mgr)
{
	kref_get(&mgr->reference.kref);
	return mgr;
}

static void mzbp_logger_mgr_release(struct kref *kref)
{
	struct mzbp_logger_mgr *mgr = container_of(kref, struct mzbp_logger_mgr,
						   reference.kref);
	struct mzbp_logger *logger, *tmp;

	list_for_each_entry_safe(logger, tmp, &mgr->loggers, list) {
		list_del(&logger->list);
		mzbp_logger_put(logger);
	}

	close_mzbp_mzid_allocator(&mgr->idpool);
	kfree(mgr);
}

void mzbp_logger_mgr_put(struct mzbp_logger_mgr *mgr)
{
	kref_put(&mgr->reference.kref, mzbp_logger_mgr_release);
}

int mzbp_logger_mgr_register_logger(struct mzbp_logger_mgr *mgr,
				    struct mzbp_logger *logger)
{
	kref_get(&logger->reference.kref);
	BUG_ON(preempt_count());

	logger->rawdata.mzid = mzbp_mzid_allocator_alloc_mzid(&mgr->idpool);

	mutex_lock(&mgr->loggers_lock.mtx);
	list_add_tail(&logger->list, &mgr->loggers);
	mutex_unlock(&mgr->loggers_lock.mtx);

	return 0;
}

struct mzbp_logger *mzbp_logger_mgr_get_logger_by_mzid(struct mzbp_logger_mgr *mgr,
						       const mzid_t mzid)
{
	struct mzbp_logger *logger;

	mutex_lock(&mgr->loggers_lock.mtx);
	list_for_each_entry(logger, &mgr->loggers, list) {
		if (logger->rawdata.mzid.id == mzid.id) {
			kref_get(&logger->reference.kref);
			mutex_unlock(&mgr->loggers_lock.mtx);
			return logger;
		}
	}
	mutex_unlock(&mgr->loggers_lock.mtx);

	return NULL;
}

void mzbp_logger_mgr_iterator_start(struct mzbp_logger_mgr *mgr,
				    struct mzbp_logger_mgr_iterator *iterator)
{
	struct mzbp_logger *first;

	mutex_lock(&mgr->loggers_lock.mtx);
	if (list_empty(&mgr->loggers))
		first = NULL;
	else {
		first = list_first_entry(&mgr->loggers, struct mzbp_logger, list);
		kref_get(&first->reference.kref);
	}
	mutex_unlock(&mgr->loggers_lock.mtx);

	kref_get(&mgr->reference.kref);
	iterator->mgr = mgr;
	iterator->pos = first;
	iterator->first = 1;
}

struct mzbp_logger *mzbp_logger_mgr_iterator_next(struct mzbp_logger_mgr_iterator *iterator,
						  struct mzbp_logger **out)
{
	struct mzbp_logger *old, *new;

	if (!iterator->pos)
		return NULL;

	if (iterator->first) {
		iterator->first = 0;
		if (out)
			*out = iterator->pos;
		return iterator->pos;
	}

	old = iterator->pos;
	mutex_lock(&iterator->mgr->loggers_lock.mtx);
	if (old->list.next == &iterator->mgr->loggers) {
		mutex_unlock(&iterator->mgr->loggers_lock.mtx);
		return NULL;
	}
	new = list_entry(old->list.next, struct mzbp_logger, list);
	kref_get(&new->reference.kref);
	iterator->pos = new;
	mutex_unlock(&iterator->mgr->loggers_lock.mtx);

	mzbp_logger_put(old);
	if (out)
		*out = new;

	return new;
}

void mzbp_logger_mgr_iterator_end(struct mzbp_logger_mgr_iterator *iterator)
{
	if (iterator->pos)
		mzbp_logger_put(iterator->pos);
	iterator->pos = NULL;

	mzbp_logger_mgr_put(iterator->mgr);
	iterator->mgr = NULL;
}

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Even<chenyuwen1@meizu.com>");
