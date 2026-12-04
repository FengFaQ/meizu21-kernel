// SPDX-License-Identifier: GPL-2.0
/*
 * binder_sched.c -- Meizu binder scheduling strategy vendor hooks.
 *
 * Reconstruction of the ROM vendor_dlkm module mz_sched_strategy.ko
 * (Meizu 21 / M2461 / SM8650 / 6.1.25).  No source was published; every
 * function body, trace event, global object and module parameter below is
 * derived from the ROM machine code, the ROM split BTF, the ROM
 * .rodata.str1.1 string pool and the ROM relocation tables; see
 * 07-verify/REBUILD-mz_sched_strategy.md.
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/types.h>
#include <linux/err.h>
#include <linux/errno.h>
#include <linux/slab.h>
#include <linux/sched.h>
#include <linux/sched/signal.h>
#include <linux/pid.h>
#include <linux/string.h>
#include <linux/spinlock.h>
#include <linux/ktime.h>
#include <linux/rbtree.h>
#include <linux/list.h>
#include <linux/random.h>
#include <linux/tracepoint.h>
#include <trace/hooks/binder.h>
#include <uapi/linux/android/binder.h>
#include "binder_internal.h"
#include "binder_sched.h"

#define CREATE_TRACE_POINTS
#include "binder_sched_trace.h"

/* forward declarations (ROM .text order) */
void binder_unset_inherit_vip(struct task_struct *thread_task, bool sync);
void binder_set_inherit_vip(struct task_struct *thread_task,
			    struct task_struct *from_task, bool sync);
void binder_vip_state_systrace(struct task_struct *from,
			       struct task_struct *target, int vip_state,
			       int systrace_lvl);
void android_vh_binder_restore_priority_handler(void *unused,
						struct binder_transaction *t,
						struct task_struct *task);
void android_vh_binder_wait_for_work_handler(void *unused, bool do_proc_work,
					     struct binder_thread *tsk,
					     struct binder_proc *proc);
void android_vh_sync_txn_recvd_handler(void *unused, struct task_struct *tsk,
				       struct task_struct *from);
void android_vh_binder_priority_skip_handler(void *unused,
					     struct task_struct *task,
					     bool *skip);
void android_vh_binder_proc_transaction_finish_handler(void *unused,
						       struct binder_proc *proc,
						       struct binder_transaction *t,
						       struct task_struct *binder_th_task,
						       bool pending_async,
						       bool sync);
void binder_set_inherit_vip(struct task_struct *thread_task,
			    struct task_struct *from_task, bool sync)
{
	struct mz_task_struct *mts;
	int type;
	int depth;
	int state;

	if (sync) {
		if (!from_task) {
			type = get_vip_state_type(thread_task);
			if ((type & ~VIP_TASK_STATE) != VIP_STATE_NONE) {
				trace_binder_inherit_ux(NULL, thread_task, 0, 0,
						type, -1, true,
						"sync_set type not expected");
				binder_vip_state_systrace(current, thread_task,
						STATE_SYNC_TYPE_UNEXPECTED, 2);
				return;
			}
			trace_binder_inherit_ux(NULL, thread_task, 0, 0, type,
					-1, true,
					"sync_set end do nothing");
			binder_vip_state_systrace(current, thread_task,
					STATE_SYNC_NOT_SET, 2);
			return;
		}

		depth = 0;
		state = 0;
		if (from_task->pid) {
			mts = MZ_OEM(from_task);
			if (mts && !IS_ERR(mts)) {
				depth = mts->vip_depth;
				state = mts->vip_state;
			}
		}

		type = get_vip_state_type(thread_task);
		if ((type & ~VIP_TASK_STATE) != VIP_STATE_NONE) {
			trace_binder_inherit_ux(from_task, thread_task, depth,
					state, type, -1, true,
					"sync_set type not expected");
			binder_vip_state_systrace(current, thread_task,
					STATE_SYNC_TYPE_UNEXPECTED, 2);
			return;
		}

		if (test_set_inherit_vip(from_task)) {
			if (test_inherit_vip(thread_task, INHERIT_VIP_BINDER)) {
				reset_inherit_vip(thread_task, from_task,
						  INHERIT_VIP_BINDER);
				trace_binder_inherit_ux(from_task, thread_task,
						depth, state, type, -1, true,
						"sync_set ux reset");
				if (g_sched_debug & LOG_SET_SYNC_UX)
					printk(KERN_INFO "sync_set ux reset, from(%d %d %s) set(%d %d %s)\n",
					       from_task->pid, from_task->tgid,
					       from_task->comm, thread_task->pid,
					       thread_task->tgid,
					       thread_task->comm);
				binder_vip_state_systrace(current, thread_task,
						STATE_SYNC_RESET_UX, 1);
				return;
			}

			set_inherit_vip(thread_task, INHERIT_VIP_BINDER, depth,
					state);
			trace_binder_inherit_ux(from_task, thread_task, depth,
					state, type, -1, true,
					"sync_set ux set");
			if (g_sched_debug & LOG_SET_SYNC_UX)
				printk(KERN_INFO "sync_set ux set, from(%d %d %s) set(%d %d %s)\n",
				       from_task->pid, from_task->tgid,
				       from_task->comm, thread_task->pid,
				       thread_task->tgid, thread_task->comm);
			binder_vip_state_systrace(current, thread_task,
					STATE_SYNC_SET_UX, 1);
			return;
		}

		if (!test_task_is_rt(from_task)) {
			trace_binder_inherit_ux(from_task, thread_task, depth,
					state, type, -1, true,
					"sync_set end do nothing");
			binder_vip_state_systrace(current, thread_task,
					STATE_SYNC_NOT_SET, 2);
			return;
		}

		if (!test_inherit_vip(thread_task, INHERIT_VIP_BINDER)) {
			set_inherit_vip(thread_task, INHERIT_VIP_BINDER, depth,
					state);
			trace_binder_inherit_ux(from_task, thread_task, depth,
					state, type, -1, true,
					"sync_set ux rt");
			if (g_sched_debug & LOG_SET_SYNC_UX)
				printk(KERN_INFO "sync_set ux rt, from(%d %d %s) set(%d %d %s)\n",
				       from_task->pid, from_task->tgid,
				       from_task->comm, thread_task->pid,
				       thread_task->tgid, thread_task->comm);
			binder_vip_state_systrace(current, thread_task,
					STATE_SYNC_RT_SET_UX, 1);
			return;
		}

		trace_binder_inherit_ux(from_task, thread_task, depth, state,
				type, -1, true, "sync_set rt none");
		binder_vip_state_systrace(current, thread_task,
				STATE_SYNC_RT_NOT_SET, 2);
		return;
	}

	/* async */
	if (!thread_task)
		return;

	if (!g_async_ux_enable)
		return;

	type = get_vip_state_type(thread_task);
	if ((type & ~VIP_TASK_STATE) != VIP_STATE_NONE) {
		trace_binder_inherit_ux(from_task, thread_task, -1, -1, type,
				-1, false, "async_set type not expected");
		return;
	}

	if (!thread_task->pid)
		goto async_no_mts;

	mts = MZ_OEM(thread_task);
	if (!mts || IS_ERR(mts))
		goto async_no_mts;

	trace_binder_inherit_ux(from_task, thread_task, -1, -1, type, -1,
			false, "async_set before set");
	mts->binder_async_ux_sts = true;
	set_inherit_vip(thread_task, INHERIT_VIP_BINDER, mts->vip_depth,
			mts->vip_state);
	depth = mts->vip_depth;
	state = mts->vip_state;
	trace_binder_inherit_ux(from_task, thread_task, depth, state, type,
			mts->binder_async_ux_sts, false, "async_set after set");
	if (g_sched_debug & LOG_SET_ASYNC_UX)
		printk(KERN_INFO "async_set_ux after set, thread(pid=%d tgid=%d comm=%s) ux_sts=%d vip_state=%d vip_depth=%d inherit_vip=%lld\n",
		       thread_task->pid, thread_task->tgid, thread_task->comm,
		       mts->binder_async_ux_sts, mts->vip_state,
		       mts->vip_depth, mts->inherit_vip.counter);
	binder_vip_state_systrace(current, thread_task, STATE_ASYNC_SET_UX, 1);
	return;

async_no_mts:
	trace_binder_inherit_ux(from_task, thread_task, -1, -1, type, -1,
			false, "async_set mts null");
}

void android_vh_binder_special_task_handler(void *unused,
					    struct binder_transaction *t,
					    struct binder_proc *proc,
					    struct binder_thread *thread,
					    struct binder_work *w,
					    struct list_head *target_list,
					    bool sync, bool *enqueue_task);
void android_vh_alloc_oem_binder_struct_handler(void *unused,
						struct binder_transaction_data *tr,
						struct binder_transaction *t,
						struct binder_proc *target_proc);
void android_vh_binder_transaction_received_handler(void *unused,
						    struct binder_transaction *t,
						    struct binder_proc *proc,
						    struct binder_thread *thread,
						    uint32_t cmd);
void android_vh_free_mz_binder_struct_handler(void *unused,
					      struct binder_transaction *t);
void android_vh_binder_free_buf_handler(void *unused,
					struct binder_proc *proc,
					struct binder_thread *thread,
					struct binder_buffer *buffer);

/* ------------------------------------------------------------------ */
/* module parameters and globals                                       */
/* ------------------------------------------------------------------ */

unsigned int g_sched_enable = 1;
unsigned int g_sched_debug;
unsigned int async_ux_test;
int g_async_ux_enable = 1;
int async_insert_queue = 1;
unsigned int sync_insert_queue = 1;
int g_set_last_async_ux = 1;
int g_set_async_ux_after_pending = 1;

module_param_named(binder_sched_enable, g_sched_enable, uint, 0660);
module_param_named(binder_sched_debug, g_sched_debug, uint, 0660);
module_param_named(binder_async_ux_test, async_ux_test, uint, 0660);
module_param_named(binder_ux_enable, g_async_ux_enable, int, 0660);
module_param_named(binder_async_insert_queue, async_insert_queue, int, 0660);
module_param_named(binder_sync_insert_queue, sync_insert_queue, uint, 0660);
module_param_named(binder_set_last_async_ux, g_set_last_async_ux, int, 0660);
module_param_named(binder_set_async_ux_after_pending,
		   g_set_async_ux_after_pending, int, 0660);

struct kmem_cache *mz_binder_struct_cachep;

/* async-insert ordering bookkeeping (ROM .bss+0x20/+0x24) */
static int insert_limit[NUM_INSERT_MAX];

/* async_ux_test random source counter (ROM .bss+0x28) */
static struct {
	int count;
} async_ux_test_debug;

/* ------------------------------------------------------------------ */
/* tracing helpers                                                     */
/* ------------------------------------------------------------------ */

int tracing_mark_write(const char *buf)
{
	__trace_puts(_THIS_IP_, buf, strlen(buf));

	return 0;
}

/* ------------------------------------------------------------------ */
/* mz_binder_struct lifetime                                           */
/* ------------------------------------------------------------------ */

struct mz_binder_struct *get_mz_binder_struct(struct binder_transaction *t,
					      bool alloc)
{
	struct mz_binder_struct *mbs;

	if (!t || IS_ERR(t))
		return NULL;

	mbs = (struct mz_binder_struct *)(unsigned long)t->android_vendor_data1;

	if (!alloc) {
		trace_binder_get_mbs(t, mbs, 0, "no alloc");
		return mbs;
	}

	trace_binder_get_mbs(t, mbs, 1, "before alloc");

	if (!mbs || IS_ERR(mbs) || mbs == ERR_PTR(-ENOTBLK)) {
		mbs = mz_binder_struct_cachep ?
			kmem_cache_alloc(mz_binder_struct_cachep, GFP_ATOMIC) :
			NULL;
		t->android_vendor_data1 = (unsigned long)mbs;
		trace_binder_get_mbs(t, mbs, 1, "after alloc");
	}

	return mbs;
}

/* ------------------------------------------------------------------ */
/* procfs-ish helpers reaching a task by pid                           */
/* ------------------------------------------------------------------ */

void set_task_async_ux_enable(pid_t pid, int enable)
{
	struct task_struct *task;
	struct mz_task_struct *mts;

	if (!g_async_ux_enable)
		return;

	if (enable >= ASYNC_UX_ENABLE_MAX) {
		trace_binder_set_get_ux(NULL, pid, enable, "set, enable error");
		return;
	}

	if (pid == -1) {
		task = current;
		if (!task) {
			goto no_mts;
		}
	} else if ((unsigned int)pid > 0x8000) {
		trace_binder_set_get_ux(NULL, pid, enable, "set, pid error");
		return;
	} else {
		task = find_task_by_vpid(pid);
		if (!task || IS_ERR(task)) {
			trace_binder_set_get_ux(NULL, pid, enable,
						"set, task null");
			return;
		}
	}

	if (!task->pid)
		goto no_mts;

	mts = MZ_OEM(task);
	if (IS_ERR_OR_NULL(mts))
		goto no_mts;

	mts->binder_async_ux_enable = enable;
	trace_binder_set_get_ux(task, pid, enable, "set enable end");

	if (g_sched_debug & LOG_SET_ASYNC_UX)
		printk(KERN_INFO "(set_pid=%d task_pid=%d comm=%s) enable=%d ux_sts=%d set enable end\n",
		       pid, task->pid, task->comm, mts->binder_async_ux_enable,
		       mts->binder_async_ux_sts);
	return;

no_mts:
	trace_binder_set_get_ux(task, pid, enable, "set, mts null");
}

bool get_task_async_ux_enable(pid_t pid)
{
	struct task_struct *task;
	struct mz_task_struct *mts;
	int enable;

	if (!g_async_ux_enable)
		return false;

	if (pid == -1) {
		task = current;
		if (!task) {
			goto no_mts;
		}
	} else if ((unsigned int)pid > 0x8000) {
		trace_binder_set_get_ux(NULL, pid, 0, "get, pid error");
		return false;
	} else {
		task = find_task_by_vpid(pid);
		if (!task || IS_ERR(task)) {
			trace_binder_set_get_ux(NULL, pid, 0, "get, task null");
			return false;
		}
	}

	if (!task->pid)
		goto no_mts;

	mts = MZ_OEM(task);
	if (IS_ERR_OR_NULL(mts))
		goto no_mts;

	enable = mts->binder_async_ux_enable;
	trace_binder_set_get_ux(task, pid, enable, "get end");

	return enable != 0;

no_mts:
	trace_binder_set_get_ux(task, pid, 0, "get, mts null");
	return false;
}

void get_all_tasks_async_ux_enable(void)
{
	struct task_struct *g, *t;
	struct mz_task_struct *mts;
	bool found = false;

	for_each_process_thread(g, t) {
		if (!t || !t->pid || !(mts = MZ_OEM(t)) || IS_ERR(mts)) {
			printk(KERN_INFO "[async_ux_tasks] mts err, pid=%d tgid=%d comm=%s async_ux_enable=unknown\n",
			       t->pid, t->tgid, t->comm);
			trace_binder_set_get_ux(t, -1, -1,
						"[async_ux_tasks] mts err");
			continue;
		}

		if (!mts->binder_async_ux_enable)
			continue;

		printk(KERN_INFO "[async_ux_tasks] pid=%d tgid=%d comm=%s async_ux_enable=%d\n",
		       t->pid, t->tgid, t->comm, mts->binder_async_ux_enable);
		trace_binder_set_get_ux(t, -1, mts->binder_async_ux_enable,
					"[async_ux_tasks]");
		found = true;
	}

	if (!found) {
		printk(KERN_INFO "[async_ux_tasks] no async_ux task\n");
		trace_binder_set_get_ux(NULL, -1, -1,
					"[async_ux_tasks] no task");
	}
}

/* ------------------------------------------------------------------ */
/* vendor hook handlers                                                */
/* ------------------------------------------------------------------ */

void android_vh_binder_restore_priority_handler(void *unused,
						struct binder_transaction *t,
						struct task_struct *task)
{
	if (!t)
		return;

	if (!g_sched_enable)
		return;

	if (task->prio < 100 && !t->saved_priority.prio &&
	    !t->saved_priority.sched_policy) {
		t->saved_priority.sched_policy = task->policy;
		t->saved_priority.prio = task->prio;
	}

	trace_binder_ux_task(1, -1, -1, task, -1, t, NULL,
			     "sync_ux unset priority");
	binder_unset_inherit_vip(task, 1);
}

void binder_unset_inherit_vip(struct task_struct *thread_task, bool sync)
{
	struct mz_task_struct *mts;
	bool sts;
	int depth;
	int vip_state;

	mts = NULL;
	if (thread_task && thread_task->pid) {
		mts = MZ_OEM(thread_task);
		if (!mts || IS_ERR(mts))
			mts = NULL;
	}

	if (!test_inherit_vip(thread_task, INHERIT_VIP_BINDER)) {
		trace_binder_inherit_ux(NULL, thread_task, -1, -1, -1, -1, sync,
					"unset_ux do nothing");
		return;
	}

	if (!mts || IS_ERR(mts)) {
		unset_inherit_vip(thread_task, INHERIT_VIP_BINDER);
		goto systrace;
	}

	depth = mts->vip_depth;
	vip_state = mts->vip_state;
	sts = mts->binder_async_ux_sts;
	trace_binder_inherit_ux(NULL, thread_task, depth, vip_state, -1, sts,
				sync, "unset_ux before unset");

	unset_inherit_vip(thread_task, INHERIT_VIP_BINDER);

	if (!sync) {
		mts->binder_async_ux_sts = false;
		sts = false;
	} else {
		sts = mts->binder_async_ux_sts;
	}
	depth = mts->vip_depth;
	vip_state = mts->vip_state;
	trace_binder_inherit_ux(NULL, thread_task, depth, vip_state, -1, sts,
				sync, "unset_ux after unset");

	if (sync) {
		if (g_sched_debug & LOG_SET_SYNC_UX)
			printk(KERN_INFO "sync_unset_ux after unset, thread(pid = %d tgid = %d comm = %s) \t\t\t\t\t vip_state = %d vip_depth = %d inherit_vip = %lld\n",
			       thread_task->pid, thread_task->tgid,
			       thread_task->comm, mts->vip_state,
			       mts->vip_depth, mts->inherit_vip.counter);
		binder_vip_state_systrace(current, thread_task,
					  STATE_SYNC_UNSET_UX, 1);
	} else {
		if (g_sched_debug & LOG_SET_ASYNC_UX)
			printk(KERN_INFO "async_unset_ux after unset, thread(pid = %d tgid = %d comm = %s) \t\t\t\t\t mts_enable = %d ux_sts = %d vip_state = %d vip_depth = %d inherit_vip = %lld\n",
			       thread_task->pid, thread_task->tgid,
			       thread_task->comm,
			       mts->binder_async_ux_enable,
			       mts->binder_async_ux_sts, mts->vip_state,
			       mts->vip_depth, mts->inherit_vip.counter);
		binder_vip_state_systrace(current, thread_task,
					  STATE_ASYNC_UNSET_UX, 1);
	}
	return;

systrace:
	if (sync)
		binder_vip_state_systrace(current, thread_task,
					  STATE_SYNC_UNSET_UX, 1);
	else
		binder_vip_state_systrace(current, thread_task,
					  STATE_ASYNC_UNSET_UX, 1);
}

void android_vh_binder_wait_for_work_handler(void *unused, bool do_proc_work,
					     struct binder_thread *tsk,
					     struct binder_proc *proc)
{
	if (!g_sched_enable)
		return;

	if (!do_proc_work)
		return;

	trace_binder_ux_task(1, -1, -1, tsk->task, -1, NULL, NULL,
			     "sync_ux unset wait_for_work");
	binder_unset_inherit_vip(tsk->task, 1);
}

void android_vh_sync_txn_recvd_handler(void *unused, struct task_struct *tsk,
				       struct task_struct *from)
{
	if (!g_sched_enable)
		return;

	trace_binder_ux_task(1, -1, -1, from, -1, NULL, NULL,
			     "sync_ux set txn_recvd");
	binder_set_inherit_vip(tsk, from, 1);
}


void android_vh_binder_priority_skip_handler(void *unused, struct task_struct *task,
					     bool *skip)
{
	if (task->prio < 100)
		*skip = true;
}

/*
 * get_current_async_thread: walk proc->threads looking for the binder thread
 * whose mz_task_struct->binder_thread_node equals the transaction's target
 * node.  Inlined into the caller in the ROM (its two static counters appear in
 * the ROM .bss as get_current_async_thread.get_{null,thread}_count).
 */
static struct task_struct *get_current_async_thread(struct binder_proc *proc,
						    struct binder_node *node,
						    struct binder_transaction *t,
						    int *has_async)
{
	static int get_null_count;
	static int get_thread_count;
	struct mz_task_struct *mts;
	struct binder_thread *thread = NULL;
	struct task_struct *task;
	struct task_struct *tt;
	struct rb_node *n;
	ktime_t start = 0;
	int count = 0;

	*has_async = 1;
	if (g_sched_debug & LOG_GET_LAST_ASYNC)
		start = ktime_get();

	for (n = rb_first(&proc->threads); n; n = rb_next(n)) {
		thread = rb_entry(n, struct binder_thread, rb_node);
		tt = thread->task;
		mts = NULL;
		if (tt && tt->pid) {
			mts = MZ_OEM(tt);
			if (mts && IS_ERR(mts))
				mts = NULL;
		}

		if (mts && mts->binder_thread_node == node) {
			if (g_sched_debug & LOG_GET_LAST_ASYNC) {
				start = ktime_sub(ktime_get(), start);
				get_thread_count++;
			}
			trace_get_async_thread(proc, thread, count,
					mts->binder_thread_node, node, 1, start,
					"async_thread got");
			if (g_sched_debug & LOG_GET_LAST_ASYNC)
				printk(KERN_INFO "proc(pid:%d tgid:%d comm:%s) thread(pid:%d tgid:%d comm:%s) \t\t\t\t\tmax_threads:%d request:%d started:%d count:%d node:0x%llx time:%lldns got get_thread: %d get_null: %d\n",
				       proc->tsk->pid, proc->tsk->tgid,
				       proc->tsk->comm, thread->task->pid,
				       thread->task->tgid, thread->task->comm,
				       proc->max_threads,
				       proc->requested_threads,
				       proc->requested_threads_started, count,
				       (unsigned long long)(unsigned long)node,
				       start, get_thread_count, get_null_count);
			task = thread->task;
			if (!task) {
				*has_async = 0;
				return NULL;
			}
			binder_vip_state_systrace(current, task,
					STATE_ASYNC_SET_LAST_UX, 1);
			*has_async = 1;
			return task;
		}

		if (!node->has_async_transaction) {
			*has_async = 0;
			break;
		}
		if (count == 400) {
			count = 401;
			break;
		}
		count++;
		if (!(g_sched_debug & LOG_GET_LAST_ASYNC))
			continue;
		if (!tt || !mts)
			continue;
		trace_get_async_thread(proc, thread, count,
				mts->binder_thread_node, node, 1, start,
				"async_thread search");
		printk(KERN_INFO "proc(pid:%d tgid:%d comm:%s) thread(pid:%d tgid:%d comm:%s) \t\t\t\tmax_threads:%d request:%d started:%d count:%d mts_node:0x%llx node:0x%llx time:%lldns get_null: %d\n",
		       proc->tsk->pid, proc->tsk->tgid, proc->tsk->comm,
		       thread->task->pid, thread->task->tgid,
		       thread->task->comm, proc->max_threads,
		       proc->requested_threads, proc->requested_threads_started,
		       count,
		       (unsigned long long)(unsigned long)mts->binder_thread_node,
		       (unsigned long long)(unsigned long)node, start,
		       get_null_count);
	}

	if (g_sched_debug & LOG_GET_LAST_ASYNC) {
		start = ktime_sub(ktime_get(), start);
		get_null_count++;
	}
	trace_get_async_thread(proc, thread, count, NULL, node, *has_async,
			start, "async_thread get null");
	if (g_sched_debug & LOG_GET_LAST_ASYNC)
		printk(KERN_INFO "proc(pid:%d tgid:%d comm:%s) max_threads:%d request:%d \t\tstarted:%d count:%d node:0x%llx has_async:%d time:%lldns end get_null: %d, get_thread: %d\n",
		       proc->tsk->pid, proc->tsk->tgid, proc->tsk->comm,
		       proc->max_threads, proc->requested_threads,
		       proc->requested_threads_started, count,
		       (unsigned long long)(unsigned long)node, *has_async,
		       start, get_null_count, get_thread_count);

	return NULL;
}

void android_vh_binder_proc_transaction_finish_handler(void *unused,
						       struct binder_proc *proc,
						       struct binder_transaction *t,
						       struct task_struct *binder_th_task,
						       bool pending_async,
						       bool sync)
{
	struct mz_binder_struct *mbs;
	struct task_struct *task = binder_th_task;
	struct task_struct *from;
	struct task_struct *ots;
	int has_async = 1;
	bool sf;
	bool flag;
	int set_ux;

	if (!g_sched_enable)
		return;

	if (!task)
		binder_vip_state_systrace(current, NULL,
					  STATE_NO_BINDER_THREAD, 1);

	set_binder_thread_node(t, task, sync, false);

	if (sync) {
		if (!g_sched_enable)
			return;

		if (!strncmp(proc->tsk->comm, "servicemanager", 16) ||
		    !strncmp(proc->tsk->comm, "hwservicemanage", 16)) {
			binder_set_inherit_vip(proc->tsk, current, true);
			trace_binder_proc_thread(proc->tsk, task, 1, -1, t,
					proc, "sync_ux set servicemg");
		}

		if (!task)
			return;

		trace_binder_proc_thread(proc->tsk, task, 1, -1, t, proc,
					 "sync_ux set ux");
		binder_set_inherit_vip(task, current, sync);
		return;
	}

	/* async */
	if (!g_sched_enable)
		return;

	if (!g_async_ux_enable) {
		if (check_sf_thread_async_ux(task, t, NULL)) {
			binder_set_inherit_vip(task, current, true);
			return;
		}
		return;
	}

	mbs = get_mz_binder_struct(t, false);
	sf = check_sf_thread_async_ux(task, t, mbs);

	if (sf) {
		from = NULL;
		flag = true;
		goto state;
	}

	if (!mbs || IS_ERR(mbs) || mbs == ERR_PTR(-ENOTBLK)) {
		trace_binder_ux_task(0, pending_async & 1, 0, task, -1, t, mbs,
				     "async_ux mbs invalid");
		from = NULL;
		flag = false;
		goto state;
	}

	if (mbs->async_ux_enable) {
		if (task) {
			trace_binder_ux_task(0, pending_async & 1, 1, task,
					mbs->async_ux_enable, t, mbs,
					"async_ux set ux");
			from = NULL;
			flag = true;
			goto state;
		}

		/* look for the last async ux thread of this proc */
		ots = NULL;
		from = NULL;
		flag = false;
		if (pending_async & 1) {
			if (g_set_last_async_ux && t && proc->max_threads >= 1 &&
			    t->buffer && t->buffer->target_node) {
				from = get_current_async_thread(proc,
						t->buffer->target_node, t,
						&has_async);
				flag = from != NULL;
			}
			if (!from)
				binder_vip_state_systrace(current, NULL,
						STATE_ASYNC_NOT_SET_LAST_UX, 1);
		} else {
			binder_vip_state_systrace(current, NULL,
					STATE_ASYNC_NO_THREAD_NO_PENDING, 1);
		}

		mbs->pending_async = true;
		trace_binder_ux_task(0, 1, flag, from,
				     mbs->async_ux_enable, t, mbs,
				     "async_ux set last");
		task = from;
		goto state;
	}

	trace_binder_ux_task(0, pending_async & 1, 0, task, 0, t, mbs,
			     "async_ux not enable");
	from = NULL;
	flag = false;

state:
	trace_binder_ux_task(0, pending_async & 1, flag,
			     task ? task : from, -1, t, mbs, "async_ux end");

	if (!flag) {
		if (!from)
			return;
		set_ux = 0;
		goto last;
	}

	if (sf) {
		binder_set_inherit_vip(binder_th_task, current, true);
		if (!from)
			return;
		set_ux = 1;
		goto last;
	}

	if (!from) {
		binder_set_inherit_vip(binder_th_task, current, false);
		return;
	}

	binder_set_inherit_vip(from, current, false);
	set_ux = 1;

last:
	trace_binder_ux_task(0, pending_async & 1, set_ux, from, -1, t, NULL,
			     "ux t_finish last");
}

void android_vh_binder_special_task_handler(void *unused,
					    struct binder_transaction *t,
					    struct binder_proc *proc,
					    struct binder_thread *thread,
					    struct binder_work *w,
					    struct list_head *target_list,
					    bool sync, bool *enqueue_task)
{
	struct mz_binder_struct *mbs;
	struct binder_transaction *tmp;
	struct binder_work *work;
	struct list_head *pos = NULL;
	bool insert = false;
	int ux_count = 0;

	if (!g_sched_enable || !g_async_ux_enable || !async_insert_queue)
		return;

	if (sync) {
		if (!proc || !t)
			return;
		if (!sync_insert_queue)
			return;
		if (target_list != &proc->todo)
			return;
		if (!proc->tsk)
			return;
		if (!t->from)
			return;
		if (!test_set_inherit_vip(t->from->task) &&
		    !test_task_is_rt(t->from->task))
			return;
		if (strncmp(proc->tsk->comm, "system_server", 16))
			return;
	} else {
		if (!w || !target_list)
			return;
		mbs = get_mz_binder_struct(t ? t :
				(struct binder_transaction *)((char *)w - 8),
				false);
		if (!mbs || IS_ERR(mbs) || mbs == ERR_PTR(-ENOTBLK))
			return;
		if (mbs->async_ux_enable != ASYNC_UX_ENABLE_INSERT_QUEUE)
			return;
	}

	if (!g_sched_enable || !g_async_ux_enable)
		return;

	trace_binder_ux_work(w, target_list, NULL, false, 0, "dynamic begin");

	if (!insert_limit[NUM_INSERT_ID1] || insert_limit[NUM_INSERT_ID2]) {
		trace_binder_ux_work(w, target_list, NULL, false, 0,
				     "dynamic break");
		return;
	}

	BUG_ON(!target_list);
	if (w->entry.next && w->entry.next != &w->entry)
		BUG();

	if (!list_empty(target_list)) {
		list_for_each(pos, target_list) {
			work = list_entry(pos, struct binder_work, entry);

			if (ux_count == 20) {
				ux_count++;
				goto tail;
			}
			ux_count++;
			if (!work || IS_ERR(work))
				goto tail;
			if (work->type != BINDER_WORK_TRANSACTION)
				continue;
			tmp = container_of(work, struct binder_transaction, work);
			if (!tmp || IS_ERR(tmp))
				goto tail;

			if (sync) {
				if (tmp->flags & TF_ONE_WAY)
					continue;
				if (!tmp->from)
					continue;
				if (test_task_vip(tmp->from->task))
					continue;
				if (test_task_is_rt(tmp->from->task))
					continue;
				binder_vip_state_systrace(current, NULL,
						STATE_SYNC_INSERT_QUEUE, 1);
			} else {
				if (!(tmp->flags & TF_ONE_WAY))
					continue;
				mbs = MZ_BINDER(tmp);
				trace_binder_get_mbs(tmp, mbs, 0, "no alloc");
				if (!mbs || IS_ERR(mbs) ||
				    mbs == ERR_PTR(-ENOTBLK))
					goto found;
				if (mbs->async_ux_enable)
					continue;
				binder_vip_state_systrace(current, NULL,
						STATE_ASYNC_INSERT_QUEUE, 1);
			}
found:
			list_add(&w->entry, pos);
			if (!insert_limit[NUM_INSERT_ID1]) {
				if (tmp->debug_id != insert_limit[NUM_INSERT_ID2])
					insert_limit[NUM_INSERT_ID1] = tmp->debug_id;
			} else if (!insert_limit[NUM_INSERT_ID2]) {
				if (tmp->debug_id != insert_limit[NUM_INSERT_ID1])
					insert_limit[NUM_INSERT_ID2] = tmp->debug_id;
			}
			insert = true;
			goto out;
		}
	}

tail:
	list_add_tail(&w->entry, target_list);
	insert = false;
out:
	if (!pos || IS_ERR(pos))
		pos = NULL;
	trace_binder_ux_work(w, target_list, pos, insert, ux_count,
			     "dynamic end");
	*enqueue_task = false;
}

void android_vh_alloc_oem_binder_struct_handler(void *unused,
						struct binder_transaction_data *tr,
						struct binder_transaction *t,
						struct binder_proc *target_proc)
{
	struct mz_binder_struct *mbs;
	struct mz_task_struct *mts;
	int ots_ux_enable;
	int ux_enable = 0;
	bool use_ots_ux = false;

	if (!g_sched_enable || !g_async_ux_enable)
		return;

	if (!tr || IS_ERR(tr))
		goto trace_err;
	if (!t || IS_ERR(t))
		goto trace_err;

	if (!(tr->flags & TF_ONE_WAY))
		return;

	mbs = get_mz_binder_struct(t, false);
	if (mbs == ERR_PTR(-ENOTBLK)) {
		trace_binder_ux_enable(current, 0, t, mbs, "tr NOT_ASYNC_UX");
		return;
	}
	if (!mbs || IS_ERR(mbs))
		goto decide;
	if (mbs->async_ux_enable) {
		trace_binder_ux_enable(current, mbs->async_ux_enable, t, mbs,
				       "tr async_ux has enable");
		return;
	}

decide:
	if (!current || !current->pid)
		goto trace_mts_null;
	mts = MZ_OEM(current);
	if (!mts || IS_ERR(mts))
		goto trace_mts_null;
	ots_ux_enable = mts->binder_async_ux_enable;

	switch (async_ux_test) {
	case ASYNC_UX_RANDOM_LOW_INSERT_TEST:
		get_random_bytes(&async_ux_test_debug.count, sizeof(int));
		ux_enable = async_ux_test_debug.count % 6;
		if (ux_enable > 2)
			ux_enable = 0;
		break;
	case ASYNC_UX_RANDOM_HIGH_INSERT_TEST:
		get_random_bytes(&async_ux_test_debug.count, sizeof(int));
		ux_enable = async_ux_test_debug.count % 3;
		break;
	case ASYNC_UX_RANDOM_LOW_ENQUEUE_TEST:
		get_random_bytes(&async_ux_test_debug.count, sizeof(int));
		ux_enable = async_ux_test_debug.count % 6;
		if (ux_enable > 1)
			ux_enable = 0;
		break;
	case ASYNC_UX_RANDOM_HIGH_ENQUEUE_TEST:
		get_random_bytes(&async_ux_test_debug.count, sizeof(int));
		ux_enable = async_ux_test_debug.count & 1;
		break;
	case ASYNC_UX_INORDER_TEST:
		async_ux_test_debug.count++;
		if ((async_ux_test_debug.count % 10 & 0xb) == 1) {
			ux_enable = 1;
			use_ots_ux = ots_ux_enable != 0;
			goto alloc;
		}
		ux_enable = (async_ux_test_debug.count % 10 == 8) ? 2 : 0;
		break;
	default:
		ux_enable = 0;
		break;
	}

	if (!(ots_ux_enable | ux_enable)) {
		trace_binder_ux_enable(current, 0, t, mbs,
				       "tr async_ux not enable");
		t->android_vendor_data1 = (unsigned long)ERR_PTR(-ENOTBLK);
		return;
	}
	use_ots_ux = ots_ux_enable != 0;

alloc:
	mbs = get_mz_binder_struct(t, true);
	if (!mbs || IS_ERR(mbs) || mbs == ERR_PTR(-ENOTBLK))
		return;

	mbs->async_ux_enable = use_ots_ux ? ots_ux_enable : ux_enable;
	trace_binder_ux_enable(current, mbs->async_ux_enable, t, mbs,
			       "tr async_ux enable");
	return;

trace_mts_null:
	trace_binder_ux_enable(current, -1, t, mbs, "mts null");
	return;

trace_err:
	trace_binder_ux_enable(current, 0, t, NULL, "tr_buf t/tr err");
}

void android_vh_binder_free_buf_handler(void *unused, struct binder_proc *proc,
					struct binder_thread *thread,
					struct binder_buffer *buffer)
{
	struct mz_task_struct *mts;
	struct task_struct *task;
	struct binder_transaction *bt;

	if (!g_sched_enable || !g_async_ux_enable || !thread || IS_ERR(thread))
		return;

	task = thread->task;
	if (!task || IS_ERR(task))
		return;

	if (!buffer->async_transaction) {
		trace_binder_free_buf(proc, thread, buffer, "sync mode");
		return;
	}

	bt = buffer->transaction;
	mts = MZ_OEM(task);
	if (!task->pid || !mts || IS_ERR(mts)) {
		trace_binder_ux_task(0, -1, -1, task, -1, bt, NULL,
				     "async_ux mts null, go");
		binder_unset_inherit_vip(task, false);
	} else if (mts->binder_async_ux_sts) {
		trace_binder_ux_task(0, -1, -1, task, -1, bt, NULL,
				     "async_ux unset sts true");
		binder_unset_inherit_vip(task, false);
	} else {
		trace_binder_ux_task(0, -1, -1, task, -1, bt, NULL,
				     "async_ux unset sts false");
		goto set_node;
	}

	trace_binder_ux_task(0, -1, -1, task, -1, bt, NULL,
			     "async_ux unset [finished]");
set_node:
	set_binder_thread_node(NULL, thread->task, false, true);
	trace_binder_free_buf(proc, thread, buffer, "async mode");
}

void android_vh_binder_transaction_received_handler(void *unused,
						    struct binder_transaction *t,
						    struct binder_proc *proc,
						    struct binder_thread *thread,
						    uint32_t cmd)
{
	struct mz_binder_struct *mbs;
	struct mz_task_struct *ots;
	struct task_struct *task;

	if (!g_sched_enable || !g_async_ux_enable)
		return;

	if (!strncmp(proc->tsk->comm, "system_server", 16)) {
		if (t->debug_id == insert_limit[NUM_INSERT_ID1])
			insert_limit[NUM_INSERT_ID1] = 0;
		else if (t->debug_id == insert_limit[NUM_INSERT_ID2])
			insert_limit[NUM_INSERT_ID2] = 0;
	}

	if (!(t->flags & TF_ONE_WAY))
		return;

	if (g_set_last_async_ux && t && !IS_ERR(t) && thread &&
	    !IS_ERR(thread) && thread->task && !IS_ERR(thread->task)) {
		trace_set_thread_node(thread->task, NULL, false,
				      "set when br_received");
		if (g_sched_debug & LOG_TRACK_LAST_ASYNC)
			printk(KERN_INFO "set node when transaction_received\n");
		set_binder_thread_node(t, thread->task, false, false);
	}

	if (g_set_async_ux_after_pending && t && !IS_ERR(t) && thread &&
	    !IS_ERR(thread) && thread->task && !IS_ERR(thread->task)) {
		mbs = MZ_BINDER(t);
		trace_binder_get_mbs(t, mbs, 0, "no alloc");
		if (!mbs || IS_ERR(mbs) || mbs == ERR_PTR(-ENOTBLK)) {
			trace_binder_set_async_afterpending(t, NULL, NULL, mbs,
							    -1,
							    "mbs invalid");
			return;
		}

		if (!mbs->pending_async) {
			trace_binder_set_async_afterpending(t, NULL, NULL, mbs,
					mbs->async_ux_enable,
					"not pending_async");
			return;
		}

		task = thread->task;
		if (!task->pid)
			return;

		ots = MZ_OEM(task);
		if (!ots || IS_ERR(ots))
			return;

		if (ots->binder_async_ux_sts) {
			trace_binder_set_async_afterpending(t, task, ots, mbs,
					mbs->async_ux_enable, "ux_sts true");
			return;
		}

		trace_binder_set_async_afterpending(t, task, ots, mbs,
				mbs->async_ux_enable,
				"set when br_received");
		if (g_sched_debug & LOG_SET_ASYNC_AFTER_PENDING)
			printk(KERN_INFO "thread(pid=%d tgid=%d comm=%s) ux_en=%d pending_async=%d set_async_after_pending\n",
			       task->pid, task->tgid, task->comm,
			       mbs->async_ux_enable, mbs->pending_async);
		binder_vip_state_systrace(current, task,
					  STATE_ASYNC_SET_UX_AFTER_PENDING, 1);
		binder_set_inherit_vip(task, NULL, 0);
		mbs->pending_async = 0;
	}
}

void android_vh_free_mz_binder_struct_handler(void *unused,
					      struct binder_transaction *t)
{
	struct mz_binder_struct *mbs;

	if (!g_sched_enable || !g_async_ux_enable)
		return;

	if (t->flags & TF_ONE_WAY) {
		mbs = (struct mz_binder_struct *)(unsigned long)t->android_vendor_data1;
		trace_binder_t_mbs(t, mbs, "free_mbs");

		if (mbs != ERR_PTR(-ENOTBLK) && mz_binder_struct_cachep && mbs &&
		    !IS_ERR(mbs))
			kmem_cache_free(mz_binder_struct_cachep, mbs);
	}
}

void register_binder_sched_vendor_hooks(void)
{
	tracepoint_probe_register(&__tracepoint_android_vh_binder_restore_priority,
				  android_vh_binder_restore_priority_handler, NULL);
	tracepoint_probe_register(&__tracepoint_android_vh_binder_wait_for_work,
				  android_vh_binder_wait_for_work_handler, NULL);
	tracepoint_probe_register(&__tracepoint_android_vh_sync_txn_recvd,
				  android_vh_sync_txn_recvd_handler, NULL);
	tracepoint_probe_register(&__tracepoint_android_vh_binder_priority_skip,
				  android_vh_binder_priority_skip_handler, NULL);
	tracepoint_probe_register(&__tracepoint_android_vh_binder_proc_transaction_finish,
				  android_vh_binder_proc_transaction_finish_handler, NULL);
	tracepoint_probe_register(&__tracepoint_android_vh_binder_special_task,
				  android_vh_binder_special_task_handler, NULL);
	tracepoint_probe_register(&__tracepoint_android_vh_alloc_oem_binder_struct,
				  android_vh_alloc_oem_binder_struct_handler, NULL);
	tracepoint_probe_register(&__tracepoint_android_vh_binder_transaction_received,
				  android_vh_binder_transaction_received_handler, NULL);
	tracepoint_probe_register(&__tracepoint_android_vh_free_oem_binder_struct,
				  android_vh_free_mz_binder_struct_handler, NULL);
	tracepoint_probe_register(&__tracepoint_android_vh_binder_free_buf,
				  android_vh_binder_free_buf_handler, NULL);
}

/* ------------------------------------------------------------------ */
/* init                                                                */
/* ------------------------------------------------------------------ */

static void init_mz_binder_struct(void *ptr)
{
	memset(ptr, 0, sizeof(struct mz_binder_struct));
}

void mz_binder_sched_init(void)
{
	mz_binder_struct_cachep = kmem_cache_create("mz_binder_struct",
						    sizeof(struct mz_binder_struct),
						    0, SLAB_PANIC | SLAB_ACCOUNT,
						    init_mz_binder_struct);
	register_binder_sched_vendor_hooks();
}

int __init init_module(void)
{
	mz_binder_sched_init();
	printk(KERN_INFO "mz_binder:mz binder strategy init succeed\n");
	return 0;
}

MODULE_DESCRIPTION("mz Binder Strategy Vender Hooks Driver");
MODULE_LICENSE("GPL v2");
