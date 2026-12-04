// SPDX-License-Identifier: GPL-2.0
/*
 * mz_vip_task -- Meizu "VIP task" scheduling extension.
 *
 * Reconstruction of the ROM vendor_dlkm module mz_vip_task.ko
 * (Meizu 21 / M2461 / SM8650 / 6.1.25).  No source was published; every
 * function body, string, global object and procfs node below is derived
 * from the ROM machine code, the ROM module BTF and the ROM __versions /
 * __ksymtab tables (see 07-verify/REBUILD-mz_vip_task.md).
 *
 * The module keeps a per-task "oem" record (struct mz_task_struct) hung off
 * task_struct.android_oem_data1[0], allocated from its own slab cache.  It
 * exports a small query/manipulation API used by the Meizu scheduler, mm and
 * locking modules, and registers ten vendor-hook handlers that keep the
 * record in sync with the task life cycle, cgroup moves, fork and the
 * scheduler enqueue/dequeue/pick paths.
 */

#include <linux/module.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/types.h>
#include <linux/err.h>
#include <linux/fs.h>
#include <linux/proc_fs.h>
#include <linux/uaccess.h>
#include <linux/string.h>
#include <linux/kstrtox.h>
#include <linux/slab.h>
#include <linux/mm.h>
#include <linux/mutex.h>
#include <linux/jiffies.h>
#include <linux/rculist.h>
#include <linux/rcupdate.h>
#include <linux/sched.h>
#include <linux/sched/signal.h>
#include <linux/sched/task.h>
#include <linux/cgroup.h>
#include <linux/percpu.h>
#include <linux/cpumask.h>
#include <linux/tracepoint.h>
#include <linux/prctl.h>
#include <linux/pid.h>
#include <linux/refcount.h>
#include <linux/thread_info.h>
#include <trace/hooks/vendor_hooks.h>
#include <trace/hooks/sched.h>
#include <trace/hooks/cgroup.h>
#include <trace/hooks/sys.h>

/*
 * The original module pulls in kernel/sched/sched.h (the ROM keeps
 * "arch/arm64/include/../../../kernel/sched/sched.h" in .rodata.str because
 * of the SCHED_WARN_ON() in rq_pin_lock()).  Out of tree we need that
 * internal header for struct rq / struct sched_entity, task_rq_lock() and
 * cfs_rq_of(); one helper it references only has a .c definition upstream,
 * so declare it first.
 */
struct task_struct;
extern void account_group_exec_runtime(struct task_struct *task,
				       unsigned long long runtime);
extern void set_next_entity(struct cfs_rq *cfs_rq, struct sched_entity *se);
#include <kernel/sched/sched.h>

#include "mz_vip_task.h"

/* ------------------------------------------------------------------ */
/* globals                                                            */
/* ------------------------------------------------------------------ */

/* exported data (ROM .bss order: cachep, enabled, debug, dir, dir) */
struct kmem_cache *mz_task_struct_cachep;
unsigned long global_vip_task_enabled;
int global_debug_enabled;


DEFINE_PER_CPU(struct mz_rq, mz_rq);

#define MZ_OEM(p)	((struct mz_task_struct *)(unsigned long)(p)->android_oem_data1[0])

#define MZ_SLAB_FLAGS	(SLAB_ACCOUNT | SLAB_PANIC)	/* ROM #0x04040000 */

#define MZ_INHERIT_MAX_US	64000001ULL	/* ROM #0x03d09001 ("> 64 s") */
#define MZ_VIP_RUN_SLICE	4000000ULL	/* 4 s  */
#define MZ_VIP_TOTAL_MAX	8000000ULL	/* 8 s  */
#define MZ_MAX_CPUS		0x20

/* forward declarations (ROM .text order is preserved below) */
void inherit_depth_systrace_c(struct task_struct *p);
void inherit_state_systrace_c(struct task_struct *p);
int mz_vip_task_proc_init(void);
static void init_mz_task_struct(void *ptr);
void android_vh_cgroup_set_task_handler(void *unused, int ret,
					       struct task_struct *task);
void android_vh_scheduler_tick_handler(void *unused, struct rq *rq);
void android_rvh_sched_fork_handler(void *unused, struct task_struct *p);
void android_rvh_dequeue_task_handler(void *unused, struct rq *rq,
					     struct task_struct *p, int flags);
void android_rvh_enqueue_task_handler(void *unused, struct rq *rq,
					     struct task_struct *p, int flags);
void android_rvh_finish_prio_fork_handler(void *ignore,
						 struct task_struct *p);
void android_rvh_can_migrate_task_handler(void *unused,
						 struct task_struct *p,
						 int dst_cpu, int *can_migrate);
void android_vh_syscall_prctl_finished_handler(void *ignore, int option,
						      struct task_struct *p);


/* ------------------------------------------------------------------ */
/* small helpers                                                      */
/* ------------------------------------------------------------------ */

static inline bool mz_mts_ok(const struct mz_task_struct *mts)
{
	return mts && !IS_ERR(mts);
}

static inline struct mz_task_struct *mz_mts_of(struct task_struct *task)
{
	struct mz_task_struct *mts;

	if (!task || !task->pid)
		return NULL;

	mts = MZ_OEM(task);
	if (IS_ERR_OR_NULL(mts))
		return NULL;

	return mts;
}

static inline struct list_head *mz_entry_of(struct mz_task_struct *mts)
{
	if (IS_ERR_OR_NULL(mts))
		return NULL;

	return &mts->vip_entry;
}

/* list_head of the vip record, NULL when the record is absent/invalid */
struct list_head *mz_get_ux_entry(struct task_struct *p)
{
	return mz_entry_of(mz_mts_of(p));
}

/* ------------------------------------------------------------------ */
/* oem record life cycle                                              */
/* ------------------------------------------------------------------ */

/* android_vh_dup_task_struct(unused, tsk, orig) */
void android_vh_dup_task_struct_handler(void *unused,
					       struct task_struct *tsk,
					       struct task_struct *orig)
{
	struct mz_task_struct *mts;

	if (!tsk || !orig)
		return;

	mts = MZ_OEM(tsk);
	if (!IS_ERR_OR_NULL(mts))
		return;

	mts = kmem_cache_alloc(mz_task_struct_cachep, GFP_ATOMIC);
	if (IS_ERR_OR_NULL(mts))
		return;

	mts->task = tsk;
	smp_mb();
	tsk->android_oem_data1[0] = (unsigned long)mts;
}

/* android_vh_free_task(unused, tsk) */
void android_vh_free_task_handler(void *unused, struct task_struct *tsk)
{
	struct mz_task_struct *mts;

	if (!tsk)
		return;

	mts = MZ_OEM(tsk);
	if (IS_ERR_OR_NULL(mts))
		return;

	tsk->android_oem_data1[0] = 0;
	list_del_init(&mts->vip_entry);
	mts->task = NULL;
	smp_mb();
	kmem_cache_free(mz_task_struct_cachep, mts);
}

int mz_oemdata_init(void)
{
	struct task_struct *g, *t;
	struct mz_task_struct *mts;
	int ret;

	mz_task_struct_cachep = kmem_cache_create("mz_task_struct",
						  sizeof(struct mz_task_struct),
						  0, MZ_SLAB_FLAGS,
						  init_mz_task_struct);
	if (!mz_task_struct_cachep)
		return -ENOMEM;

	read_lock(&tasklist_lock);
	for_each_process_thread(g, t) {
		mts = MZ_OEM(t);
		if (IS_ERR_OR_NULL(mts)) {
			mts = kmem_cache_alloc(mz_task_struct_cachep, GFP_ATOMIC);
			if (IS_ERR_OR_NULL(mts))
				continue;
			mts->task = t;
			smp_mb();
			t->android_oem_data1[0] = (unsigned long)mts;
		}
	}
	read_unlock(&tasklist_lock);

	ret = tracepoint_probe_register(&__tracepoint_android_vh_dup_task_struct,
					android_vh_dup_task_struct_handler, NULL);
	if (ret)
		printk(KERN_ERR "failed to register_trace_android_vh_dup_task_struct, ret=%d\n",
		       ret);

	ret = tracepoint_probe_register(&__tracepoint_android_vh_free_task,
					android_vh_free_task_handler, NULL);
	if (ret)
		printk(KERN_ERR "failed to register_trace_android_vh_free_task, ret=%d\n",
		       ret);

	return 0;
}

void mz_oemdata_deinit(void)
{
	tracepoint_probe_unregister(&__tracepoint_android_vh_dup_task_struct,
				    android_vh_dup_task_struct_handler, NULL);
	tracepoint_probe_unregister(&__tracepoint_android_vh_free_task,
				    android_vh_free_task_handler, NULL);
	kmem_cache_destroy(mz_task_struct_cachep);
}

int register_vip_task_vendor_hooks(void)
{
	int ret;

	ret = tracepoint_probe_register(&__tracepoint_android_vh_cgroup_set_task,
					android_vh_cgroup_set_task_handler, NULL);
	if (ret) {
		printk(KERN_ERR "failed to register_trace_android_vh_cgroup_set_task, ret=%d\n",
		       ret);
		return ret;
	}

	ret = android_rvh_probe_register(&__tracepoint_android_rvh_sched_fork,
					 android_rvh_sched_fork_handler, NULL);
	if (ret) {
		printk(KERN_ERR "failed to register_trace_android_rvh_sched_fork, ret=%d\n",
		       ret);
		return ret;
	}

	ret = android_rvh_probe_register(&__tracepoint_android_rvh_dequeue_task,
					 android_rvh_dequeue_task_handler, NULL);
	if (ret) {
		printk(KERN_ERR "failed to register_trace_android_rvh_dequeue_task, ret=%d\n",
		       ret);
		return ret;
	}

	ret = android_rvh_probe_register(&__tracepoint_android_rvh_enqueue_task,
					 android_rvh_enqueue_task_handler, NULL);
	if (ret) {
		printk(KERN_ERR "failed to register_trace_android_rvh_enqueue_task, ret=%d\n",
		       ret);
		return ret;
	}

	ret = tracepoint_probe_register(&__tracepoint_android_vh_scheduler_tick,
					android_vh_scheduler_tick_handler, NULL);
	if (ret) {
		printk(KERN_ERR "failed to register_trace_android_vh_scheduler_tick, ret=%d\n",
		       ret);
		return ret;
	}

	ret = android_rvh_probe_register(&__tracepoint_android_rvh_finish_prio_fork,
					 android_rvh_finish_prio_fork_handler, NULL);
	if (ret) {
		printk(KERN_ERR "failed to register_trace_android_rvh_finish_prio_fork, ret=%d\n",
		       ret);
		return ret;
	}

	ret = android_rvh_probe_register(&__tracepoint_android_rvh_can_migrate_task,
					 android_rvh_can_migrate_task_handler, NULL);
	if (ret) {
		printk(KERN_ERR "failed to register_trace_android_rvh_can_migrate_task, ret=%d\n",
		       ret);
		return ret;
	}

	ret = tracepoint_probe_register(&__tracepoint_android_vh_syscall_prctl_finished,
					android_vh_syscall_prctl_finished_handler, NULL);
	if (ret) {
		printk(KERN_ERR "failed to register_trace_android_vh_syscall_prctl_finished, ret=%d\n",
		       ret);
		return ret;
	}

	return ret;
}

/* ------------------------------------------------------------------ */
/* queries and state changes                                          */
/* ------------------------------------------------------------------ */

int tracing_mark_write(const char *buf)
{
	if (unlikely(global_debug_enabled))
		__trace_puts(_THIS_IP_, buf, strlen(buf));

	return 0;
}

void inherit_state_systrace_c(struct task_struct *p)
{
	char buf[256] = {0};
	int state;

	if (!p || !p->pid)
		return;

	state = test_set_inherit_vip(p);

	if (IS_ERR(MZ_OEM(p)))
		return;

	snprintf(buf, sizeof(buf), "C|10000|comm:%s pid:%d state|%d\n",
		 p->comm, p->pid, state);
	tracing_mark_write(buf);
}

bool test_set_inherit_vip(struct task_struct *task)
{
	struct mz_task_struct *mts;
	int depth;

	if (!task || !task->pid)
		return false;

	mts = MZ_OEM(task);
	if (!IS_ERR_OR_NULL(mts))
		depth = mts->vip_depth;
	else
		depth = 0;

	if (test_task_vip(task))
		return test_task_vip_depth(depth);

	if (!test_task_is_fair(task))
		return false;

	if (test_task_inherit_vip(task))
		return test_task_vip_depth(depth);

	return false;
}

void inherit_depth_systrace_c(struct task_struct *p)
{
	char buf[256] = {0};
	struct mz_task_struct *mts;
	int depth = 0;

	if (!p || !p->pid)
		return;

	mts = MZ_OEM(p);
	if (!IS_ERR_OR_NULL(mts))
		depth = mts->vip_depth;

	if (IS_ERR(mts))
		return;

	snprintf(buf, sizeof(buf), "C|10000|comm:%s pid:%d depth|%d\n",
		 p->comm, p->pid, depth);
	tracing_mark_write(buf);
}

bool is_binder_feature_enabled(void)
{
	return ((unsigned char)global_vip_task_enabled >> FEATURE_BINDER_TYPE) & 1;
}

bool is_vip_sched_feature_enabled(void)
{
	return ((unsigned char)global_vip_task_enabled >> FEATURE_SCHED_TYPE) & 1;
}

bool is_vip_preempt_feature_enabled(void)
{
	return ((unsigned char)global_vip_task_enabled >> FEATURE_PREEMPT_TYPE) & 1;
}

bool is_migrate_feature_enabled(void)
{
	return ((unsigned char)global_vip_task_enabled >> FEATURE_MIGRATE_TYPE) & 1;
}

bool test_task_vip(struct task_struct *task)
{
	struct mz_task_struct *mts = mz_mts_of(task);

	if (!mts)
		return false;

	return mts->is_vip != 0;
}

bool test_task_static_vip(struct task_struct *task)
{
	struct mz_task_struct *mts = mz_mts_of(task);

	if (!mts)
		return false;

	return mts->is_static_vip != 0;
}

bool test_vip_task_exist(struct mz_task_struct *mts, struct list_head *head)
{
	struct list_head *pos;

	for (pos = head->next; pos != head && pos != &mts->vip_entry; pos = pos->next)
		;

	return pos != head;
}

bool test_task_is_fair(struct task_struct *task)
{
	BUG_ON(!task);

	return (unsigned int)(task->prio - MAX_RT_PRIO) < (MAX_PRIO - MAX_RT_PRIO);
}

bool test_task_is_rt(struct task_struct *task)
{
	BUG_ON(!task);

	return task->prio < MAX_RT_PRIO;
}

bool test_task_inherit_vip(struct task_struct *task)
{
	struct mz_task_struct *mts;

	if (!task || !test_task_is_fair(task))
		return false;

	mts = MZ_OEM(task);
	if (IS_ERR_OR_NULL(mts))
		return false;

	return mts->vip_state & MZ_VIP_STATE_INHERIT;
}

int get_vip_state_type(struct task_struct *task)
{
	struct mz_task_struct *mts;

	if (!task || !test_task_is_fair(task))
		return VIP_STATE_INVALID;

	if (!task->pid)
		return VIP_STATE_NONE;

	if (test_task_inherit_vip(task))
		return VIP_STATE_INHERIT;

	mts = MZ_OEM(task);
	if (IS_ERR_OR_NULL(mts))
		return VIP_STATE_NONE;

	if (mts->is_vip)
		return VIP_TASK_STATE;

	return VIP_STATE_NONE;
}

bool prio_higher(struct task_struct *task_a, struct task_struct *task_b)
{
	struct mz_task_struct *a, *b;

	if (!task_a)
		return false;

	if (!task_a->pid)
		return false;

	a = MZ_OEM(task_a);
	if (!IS_ERR_OR_NULL(a) && a->is_vip) {
		if (!task_b || !task_b->pid)
			return true;

		b = MZ_OEM(task_b);
		if (IS_ERR_OR_NULL(b))
			return true;
		if (!b->is_vip)
			return true;
		return false;
	}

	if (!test_task_is_fair(task_a))
		return false;

	if (!test_task_inherit_vip(task_a))
		return false;

	if (!task_b || !test_task_is_fair(task_b) || !task_b->pid)
		return true;

	b = MZ_OEM(task_b);
	if (IS_ERR_OR_NULL(b))
		return true;

	return !test_task_inherit_vip(task_b);
}

/* insert so that the list stays ordered by descending priority */
void insert_vip_task_into_list(struct mz_task_struct *mts, struct mz_rq *mrq)
{
	struct mz_task_struct *pos;
	struct list_head *it = mrq->vip_list.next, *prev;

	while (it != &mrq->vip_list) {
		pos = list_entry(it, struct mz_task_struct, vip_entry);
		if (mz_mts_ok(pos) && prio_higher(mts->task, pos->task))
			break;
		it = it->next;
	}

	if (it == &mrq->vip_list) {
		prev = mrq->vip_list.next;
	} else {
		prev = it->prev;
	}
	list_add(&mts->vip_entry, prev);

	if (global_debug_enabled)
		trace_printk("insert vip=%-12s pid=%d vip_state=%d\n",
			     mts->task->comm, mts->task->pid, mts->vip_state);
}

bool test_inherit_vip(struct task_struct *task, int type)
{
	struct mz_task_struct *mts;
	unsigned long v;

	if (!task || !task->pid)
		return false;

	mts = MZ_OEM(task);
	if (IS_ERR_OR_NULL(mts))
		v = 0;
	else
		v = (unsigned long)atomic64_read(&mts->inherit_vip);

	return ((v & (0xffUL << (type * 8))) >> (type * 8)) != 0;
}

void inherit_vip_inc(struct task_struct *task, int type)
{
	struct mz_task_struct *mts;

	if (!task || !task->pid)
		return;

	mts = MZ_OEM(task);
	if (IS_ERR_OR_NULL(mts))
		return;

	atomic64_add(1ULL << (type * 8), &mts->inherit_vip);
}

void inherit_vip_sub(struct task_struct *task, int type, int value)
{
	struct mz_task_struct *mts;

	if (!task || !task->pid)
		return;

	mts = MZ_OEM(task);
	if (IS_ERR_OR_NULL(mts))
		return;

	atomic64_sub((s64)value << (type * 8), &mts->inherit_vip);
}

bool test_task_vip_depth(int vip_depth)
{
	return vip_depth < INHERIT_VIP_MAX;
}

void set_inherit_vip(struct task_struct *task, int type, int depth, int inherit_val)
{
	struct rq_flags rf;
	struct rq *rq;
	struct mz_task_struct *mts;

	if (!task || type > INHERIT_VIP_FUTEX)
		return;

	rq = task_rq_lock(task, &rf);

	if (!test_task_is_fair(task))
		goto unlock;

	inherit_vip_inc(task, type);

	mts = MZ_OEM(task);
	if (!IS_ERR_OR_NULL(mts))
		mts->vip_depth = depth + 1;

	if (global_debug_enabled)
		inherit_depth_systrace_c(task);

	mts = MZ_OEM(task);
	if (!IS_ERR_OR_NULL(mts)) {
		mts->vip_state = MZ_VIP_STATE_INHERIT |
				 (inherit_val & MZ_VIP_STATE_VALUE);
		mts->inherit_vip_start = jiffies_to_usecs(jiffies) * 1000ULL;
	}

	if (global_debug_enabled)
		trace_printk("comm:%s type:%d state:%d depth:%d\n", task->comm,
			     type, mts->vip_state, mts->vip_depth);

	mts = MZ_OEM(task);
	if (task->on_rq && !IS_ERR_OR_NULL(mts) && list_empty(&mts->vip_entry)) {
		insert_vip_task_into_list(mts, per_cpu_ptr(&mz_rq, rq->cpu));
		get_task_struct(task);
	}

unlock:
	task_rq_unlock(rq, task, &rf);
}

void reset_inherit_vip(struct task_struct *inherit_task,
		       struct task_struct *vip_task, int reset_type)
{
	struct rq_flags rf;
	struct rq *rq;
	struct mz_task_struct *imts, *vmts;
	int value = 0, depth = 1;

	if (!inherit_task || !vip_task || reset_type > INHERIT_VIP_FUTEX)
		return;

	if (vip_task->pid) {
		vmts = MZ_OEM(vip_task);
		if (!IS_ERR_OR_NULL(vmts)) {
			value = vmts->vip_state;
			depth = vmts->vip_depth + 1;
		}
	}

	if (!test_inherit_vip(inherit_task, reset_type))
		return;

	rq = task_rq_lock(inherit_task, &rf);

	imts = MZ_OEM(inherit_task);
	if (!IS_ERR_OR_NULL(imts)) {
		imts->vip_depth = depth;
		imts->vip_state = (imts->vip_state & MZ_VIP_STATE_MASK) |
				  (value & MZ_VIP_STATE_VALUE);
	}

	if (global_debug_enabled) {
		inherit_depth_systrace_c(inherit_task);

		imts = MZ_OEM(inherit_task);
		if (!IS_ERR_OR_NULL(imts))
			trace_printk("comm:%s state:%d depth:%d\n",
				     inherit_task->comm, imts->vip_state,
				     imts->vip_depth);
	}

	task_rq_unlock(rq, inherit_task, &rf);
}

void unset_inherit_vip_value(struct task_struct *task, int type, int value)
{
	struct rq_flags rf;
	struct rq *rq;
	struct mz_task_struct *mts;
	s64 v;

	if (!task || type > INHERIT_VIP_FUTEX)
		return;

	rq = task_rq_lock(task, &rf);

	inherit_vip_sub(task, type, value);

	mts = MZ_OEM(task);
	if (!IS_ERR_OR_NULL(mts)) {
		v = atomic64_read(&mts->inherit_vip);
		if (v < 1) {
			if (v < 0)
				atomic64_set(&mts->inherit_vip, 0);
			mts->vip_depth = 0;
			mts->vip_state = 0;
		}
	}

	if (global_debug_enabled) {
		inherit_depth_systrace_c(task);

		mts = MZ_OEM(task);
		if (!IS_ERR_OR_NULL(mts))
			trace_printk("comm:%s type:%d state:%d depth:%d\n",
				     task->comm, type, mts->vip_state,
				     mts->vip_depth);
	}

	task_rq_unlock(rq, task, &rf);
}

void unset_inherit_vip(struct task_struct *task, int type)
{
	unset_inherit_vip_value(task, type, 1);
}

/* ------------------------------------------------------------------ */
/* vendor hook handlers                                               */
/* ------------------------------------------------------------------ */

/* ------------------------------------------------------------------ */
/* module init                                                        */
/* ------------------------------------------------------------------ */

/* slab constructor: ROM zeroes 0x80 bytes then links vip_entry */
static void init_mz_task_struct(void *ptr)
{
	struct mz_task_struct *mts = ptr;

	memset(mts, 0, sizeof(*mts));
	INIT_LIST_HEAD(&mts->vip_entry);
}

static int __init mz_vip_task_init(void)
{
	int ret;

	ret = mz_oemdata_init();
	if (ret)
		return ret;

	init_mz_rq();

	global_vip_task_enabled |= 0x1c;
	global_debug_enabled = 0;

	ret = mz_vip_task_proc_init();
	if (ret)
		return ret;

	return register_vip_task_vendor_hooks();
}

module_init(mz_vip_task_init);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Meizu Vip Task Driver");

EXPORT_SYMBOL(test_task_static_vip);
EXPORT_SYMBOL(mz_task_struct_cachep);
EXPORT_SYMBOL(mz_replace_next_task_fair);
EXPORT_SYMBOL(mz_check_preempt_wakeup);
EXPORT_SYMBOL(global_vip_task_enabled);
EXPORT_SYMBOL(global_debug_enabled);

EXPORT_SYMBOL_GPL(get_vip_state_type);
EXPORT_SYMBOL_GPL(test_task_vip);
EXPORT_SYMBOL_GPL(test_task_is_rt);
EXPORT_SYMBOL_GPL(test_set_inherit_vip);
EXPORT_SYMBOL_GPL(test_inherit_vip);
EXPORT_SYMBOL_GPL(set_inherit_vip);
EXPORT_SYMBOL_GPL(reset_inherit_vip);
EXPORT_SYMBOL_GPL(unset_inherit_vip);
EXPORT_SYMBOL_GPL(unset_inherit_vip_value);
