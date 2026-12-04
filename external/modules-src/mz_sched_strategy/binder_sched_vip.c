// SPDX-License-Identifier: GPL-2.0
/*
 * binder_sched_vip.c -- Meizu binder VIP-state / async-ux helpers.
 *
 * Second translation unit of the reconstructed Meizu 21 (M2461 / SM8650 /
 * 6.1.25) mz_sched_strategy.ko.  See binder_sched.c for the provenance of
 * every construct and 07-verify/REBUILD-mz_sched_strategy.md for the
 * per-function comparison against the ROM.
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/types.h>
#include <linux/err.h>
#include <linux/sched.h>
#include <linux/sched/signal.h>
#include <linux/pid.h>
#include <linux/string.h>
#include <linux/ktime.h>
#include <uapi/linux/android/binder.h>
#include "binder_internal.h"
#include "binder_sched.h"
#include "binder_sched_trace.h"

#define MZ_BINDER_NODE(p)	((struct binder_node *)(unsigned long)(p)->android_vendor_data1)

/* three systrace markers; the buffer is re-initialised per marker */
#define MZ_SYSTRACE(fmt, arg)				\
	do {						\
		char buf[128] = {0};			\
		snprintf(buf, sizeof(buf), fmt, arg);	\
		tracing_mark_write(buf);		\
	} while (0)

int tracing_mark_write(const char *buf);

void binder_vip_state_systrace(struct task_struct *from,
			       struct task_struct *target, int vip_state,
			       int systrace_lvl)
{
	int from_pid = 0;
	int target_pid = 0;

	if (!(g_sched_debug & (LOG_BINDER_SYSTRACE_LVL0 | LOG_BINDER_SYSTRACE_LVL1)))
		return;

	if (systrace_lvl == 2 && !(g_sched_debug & LOG_BINDER_SYSTRACE_LVL1))
		return;

	if (from && !IS_ERR(from))
		from_pid = from->pid;

	if (target && !IS_ERR(target))
		target_pid = target->pid;

	MZ_SYSTRACE("C|9999|z_binder_from|%d\n", from_pid);
	MZ_SYSTRACE("C|9999|z_binder_target|%d\n", target_pid);
	MZ_SYSTRACE("C|9999|z_binder_vip_state|%d\n", vip_state);
}

void set_binder_thread_node(struct binder_transaction *t,
			    struct task_struct *task, bool sync, bool reset)
{
	static int sf_async_ux;
	static int sf_sync_ux;
	struct mz_task_struct *mts;
	struct binder_node *node = NULL;
	struct binder_node *ots_node;
	bool set_node;

	(void)sf_async_ux;
	(void)sf_sync_ux;

	if (!g_sched_enable || !g_async_ux_enable || !g_set_last_async_ux)
		return;

	if (sync)
		return;

	if (!task || IS_ERR(task))
		return;

	if (t) {
		struct binder_buffer *buffer = t->buffer;

		if (buffer && !IS_ERR(buffer))
			node = buffer->target_node;
	}

	if (!task->pid)
		goto no_mts;

	mts = MZ_OEM(task);
	if (IS_ERR_OR_NULL(mts))
		goto no_mts;

	if (g_sched_debug & LOG_TRACK_LAST_ASYNC)
		printk(KERN_INFO "before set, thread(pid=%d tgid=%d comm=%s) sync: %d, reset: %d, mts_node: 0x%llx, node: 0x%llx\n",
		       task->pid, task->tgid, task->comm, sync, reset,
		       (unsigned long long)(unsigned long)mts->binder_thread_node,
		       (unsigned long long)(unsigned long)node);

	if (reset) {
		mts->binder_thread_node = NULL;
		trace_set_thread_node(task, NULL, sync, "async reset");
		set_node = true;
	} else {
		ots_node = mts->binder_thread_node;
		if (ots_node != node) {
			mts->binder_thread_node = node;
			trace_set_thread_node(task, node, sync, "async set");
			set_node = true;
		} else {
			set_node = false;
		}
	}

	if (g_sched_debug & LOG_TRACK_LAST_ASYNC)
		printk(KERN_INFO "after set, thread(pid=%d tgid=%d comm=%s) sync: %d, reset: %d, mts_node: 0x%llx, node: 0x%llx, set_node: %d\n",
		       task->pid, task->tgid, task->comm, sync, reset,
		       (unsigned long long)(unsigned long)mts->binder_thread_node,
		       (unsigned long long)(unsigned long)node, set_node);
	return;

no_mts:
	trace_set_thread_node(task, NULL, sync, "mts null");
}

bool check_sf_thread_async_ux(struct task_struct *task,
			      struct binder_transaction *t,
			      struct mz_binder_struct *mbs)
{
	static int sf_async_ux;
	static int sf_sync_ux;
	struct mz_task_struct *mts = NULL;
	int enable;

	if (!task || IS_ERR(task))
		return false;

	if (current && current->pid) {
		mts = MZ_OEM(current);
		if (IS_ERR_OR_NULL(mts))
			mts = NULL;
	}

	if (!task->group_leader)
		return false;

	if (!mts)
		return false;

	if (strcmp(current->comm, "surfaceflinger"))
		return false;

	if (!test_task_vip(task->group_leader))
		return false;

	if (mbs && mbs != ERR_PTR(-ENOTBLK) && !IS_ERR(mbs)) {
		enable = mbs->async_ux_enable;
		if ((unsigned int)(enable - 1) < 2) {
			if (g_sched_debug & LOG_SET_SF_UX)
				sf_async_ux++;
			trace_binder_ux_task(0, -1, 0, task, -1, t, NULL,
					     "async_ux set SF async");
			if (g_sched_debug & LOG_SET_SF_UX)
				printk(KERN_INFO "async current(%d) task(pid:%d tgid:%d comm:%s) sf_async:%d sf_sync: %d\n",
				       current->pid, task->pid, task->tgid,
				       task->comm, sf_async_ux, sf_sync_ux);
			return false;
		}
	}

	if (g_sched_debug & LOG_SET_SF_UX)
		sf_sync_ux++;
	trace_binder_ux_task(0, -1, 0, task, -1, t, NULL, "async_ux set SF sync");
	if (g_sched_debug & LOG_SET_SF_UX)
		printk(KERN_INFO "sync current(%d) ux_task(pid:%d tgid:%d comm:%s) sf_async:%d sf_sync: %d\n",
		       current->pid, task->pid, task->tgid, task->comm,
		       sf_async_ux, sf_sync_ux);

	return true;
}
