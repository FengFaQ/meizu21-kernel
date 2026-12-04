// SPDX-License-Identifier: GPL-2.0
/*
 * mz_vip_task -- scheduler hooks, vendor-hook glue and procfs.
 *
 * Second translation unit of mz_vip_task.ko.  The ROM module is built from
 * more than one .o: proof is the two local copies of get_task_struct() and
 * put_task_struct() in its .symtab, plus the out-of-line calls to the query
 * helpers from mz_check_preempt_wakeup().  That is also why a single-TU -O2
 * build inlines far more than the ROM does.
 */

#include <linux/module.h>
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
#include <linux/prctl.h>
#include <linux/pid.h>
#include <linux/refcount.h>
#include <linux/thread_info.h>
#include <trace/hooks/vendor_hooks.h>
#include <trace/hooks/sched.h>
#include <trace/hooks/cgroup.h>
#include <trace/hooks/sys.h>

struct task_struct;
extern void account_group_exec_runtime(struct task_struct *task,
				       unsigned long long runtime);
extern void set_next_entity(struct cfs_rq *cfs_rq, struct sched_entity *se);
#include <kernel/sched/sched.h>

#include "mz_vip_task.h"

#define MZ_OEM(p)	((struct mz_task_struct *)(unsigned long)(p)->android_oem_data1[0])

#define MZ_INHERIT_MAX_US	64000001ULL
#define MZ_VIP_RUN_SLICE	4000000ULL
#define MZ_VIP_TOTAL_MAX	8000000ULL

DECLARE_PER_CPU(struct mz_rq, mz_rq);

static struct proc_dir_entry *d_mz_scheduler;
static struct proc_dir_entry *d_vip_task;

/* forward declarations (ROM .text order preserved below) */
static void enqueue_vip_task(struct rq *rq, struct task_struct *p);
static void dequeue_vip_task(struct rq *rq, struct task_struct *p);
static ssize_t proc_vip_task_debug_enabled_read(struct file *file, char __user *buf,
						size_t count, loff_t *ppos);
static ssize_t proc_vip_task_debug_enabled_write(struct file *file,
						 const char __user *buf,
						 size_t count, loff_t *ppos);
static ssize_t proc_vip_task_enabled_read(struct file *file, char __user *buf,
					  size_t count, loff_t *ppos);
static ssize_t proc_vip_task_enabled_write(struct file *file,
					   const char __user *buf,
					   size_t count, loff_t *ppos);
static ssize_t proc_vip_task_read(struct file *file, char __user *buf,
				  size_t count, loff_t *ppos);
static ssize_t proc_vip_task_write(struct file *file, const char __user *buf,
				   size_t count, loff_t *ppos);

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

/* android_vh_cgroup_set_task(unused, ret, task) */
void android_vh_cgroup_set_task_handler(void *unused, int ret,
					       struct task_struct *task)
{
	struct task_struct *t;
	struct mz_task_struct *mts, *tm;

	if (!task || !task->pid)
		return;

	mts = MZ_OEM(task);
	if (IS_ERR_OR_NULL(mts))
		return;

	if (ret)
		return;

	if (!mts->vip_entry.prev && !mts->vip_entry.next)
		INIT_LIST_HEAD(&mts->vip_entry);

	rcu_read_lock();
	if (task->cgroups && task->cgroups->dfl_cgrp &&
	    task->cgroups->dfl_cgrp->kn &&
	    task->cgroups->dfl_cgrp->kn->name &&
	    !strcmp(task->cgroups->dfl_cgrp->kn->name, "top-app")) {
		rcu_read_unlock();

		mts->is_vip = true;
		mts->is_static_vip = true;

		rcu_read_lock();
		for_each_thread(task, t) {
			if (t->pid && !strcmp(t->comm, "RenderThread")) {
				tm = MZ_OEM(t);
				if (!IS_ERR_OR_NULL(tm)) {
					tm->is_vip = true;
					tm->is_static_vip = true;
				}
			}
		}
		rcu_read_unlock();

		set_user_nice(task, -20);
		return;
	}
	rcu_read_unlock();

	mts->is_vip = false;
	mts->is_static_vip = false;

	rcu_read_lock();
	for_each_thread(task, t) {
		if (t->pid && !strcmp(t->comm, "RenderThread")) {
			tm = MZ_OEM(t);
			if (!IS_ERR_OR_NULL(tm)) {
				tm->is_vip = false;
				tm->is_static_vip = false;
			}
		}
	}
	rcu_read_unlock();
}

/* android_rvh_enqueue_task(unused, rq, p, flags) */
void android_rvh_enqueue_task_handler(void *unused, struct rq *rq,
					     struct task_struct *p, int flags)
{
	if (is_vip_sched_feature_enabled())
		enqueue_vip_task(rq, p);
}

static void enqueue_vip_task(struct rq *rq, struct task_struct *p)
{
	struct mz_task_struct *mts;
	struct mz_rq *mrq;

	if (!p || !p->pid)
		return;

	mts = MZ_OEM(p);
	if (IS_ERR_OR_NULL(mts))
		return;

	if (!test_task_is_fair(p))
		return;

	if (mts->vip_entry.next == &mts->vip_entry) {
		if (!mts->vip_entry.prev)
			INIT_LIST_HEAD(&mts->vip_entry);
	} else if (!mts->vip_entry.next && !mts->vip_entry.prev) {
		INIT_LIST_HEAD(&mts->vip_entry);
	} else {
		return;
	}

	mrq = per_cpu_ptr(&mz_rq, rq->cpu);

	if (test_task_vip(p) || test_task_inherit_vip(p)) {
		if (p->__state)
			return;
		if (test_vip_task_exist(mts, &mrq->vip_list))
			return;
		insert_vip_task_into_list(mts, mrq);
		get_task_struct(p);
	}

	if (!mts->total_exec)
		mts->sum_exec_baseline = p->se.sum_exec_runtime;

	if (global_debug_enabled)
		trace_printk("[mvt] enqueue %s : %d, tsk->__state:0x%x, pid_alive(p):%d, p->cpu %d, mts->sum_exec_baseline: %ld\n",
			     p->comm, p->pid, p->__state,
			     p->thread_pid != NULL,
			     task_thread_info(p)->cpu,
			     mts->sum_exec_baseline);
}

/* android_rvh_dequeue_task(unused, rq, p, flags) */
void android_rvh_dequeue_task_handler(void *unused, struct rq *rq,
					     struct task_struct *p, int flags)
{
	if (is_vip_sched_feature_enabled())
		dequeue_vip_task(rq, p);
}

static void dequeue_vip_task(struct rq *rq, struct task_struct *p)
{
	struct mz_task_struct *mts;
	u64 now, start;

	mts = mz_mts_of(p);

	if (!p || !rq || !mts)
		return;

	if (!mts->vip_entry.next && !mts->vip_entry.prev)
		goto tail;
	if (mts->vip_entry.next == &mts->vip_entry)
		goto tail;

	now = jiffies_to_usecs(jiffies);
	list_del_init(&mts->vip_entry);

	if (test_task_inherit_vip(p)) {
		start = mts->inherit_vip_start;
		if (now - start >= MZ_INHERIT_MAX_US) {
			mts->inherit_vip.counter = 0;
			mts->vip_depth = 0;
			mts->vip_state = 0;

			if (global_debug_enabled) {
				inherit_state_systrace_c(p);
				inherit_depth_systrace_c(p);
				trace_printk("dequeue and unset inherit ux task=%-12s pid=%d tgid=%d now=%llu inherit_start=%llu\n",
					     p->comm, p->pid, p->tgid,
					     (unsigned long long)now,
					     (unsigned long long)start);
			}
		}
	}

	if (global_debug_enabled)
		trace_printk("[mvt] dequeue %s : %d, p->on_cpu %d p->cpu:%d\n",
			     p->comm, p->pid, p->on_cpu,
			     task_thread_info(p)->cpu);

	put_task_struct(p);

tail:
	if (p->__state)
		mts->total_exec = 0;
}

void parse_writelist(struct task_struct *p)
{
	struct mz_task_struct *mts, *lm;
	struct task_struct *leader;

	if (!p || !p->pid)
		return;

	mts = MZ_OEM(p);
	if (IS_ERR_OR_NULL(mts))
		return;

	if (!strcmp(p->comm, "RenderThread")) {
		leader = p->group_leader;
		if (!leader || !leader->pid)
			goto check_thread_name;

		lm = MZ_OEM(leader);
		if (IS_ERR_OR_NULL(lm))
			goto check_thread_name;

		if (lm->is_static_vip) {
			mts->is_vip = true;
			mts->is_static_vip = true;
		}
		return;
	}

check_thread_name:
	if (strncmp(p->comm, "Thread-", 7))
		return;

	if (!strcmp(p->group_leader->comm, "tutu.ABenchMark")) {
		mts->is_vip = true;
		mts->is_static_vip = true;
	}
}

/* android_vh_syscall_prctl_finished(ignore, option, p) */
void android_vh_syscall_prctl_finished_handler(void *ignore, int option,
						      struct task_struct *p)
{
	if (option != PR_SET_NAME)
		return;

	parse_writelist(p);
}

/* android_rvh_finish_prio_fork(ignore, p) */
void android_rvh_finish_prio_fork_handler(void *ignore,
						 struct task_struct *p)
{
	struct mz_task_struct *mts;

	if (!p || !p->pid)
		return;

	mts = MZ_OEM(p);
	if (IS_ERR_OR_NULL(mts))
		return;

	if (!strncmp(p->comm, "cbench_v8a", 10)) {
		mts->is_vip = true;
		mts->is_static_vip = true;
	}
}

/* android_rvh_sched_fork(unused, p) */
void android_rvh_sched_fork_handler(void *unused, struct task_struct *p)
{
	struct mz_task_struct *mts;

	if (!p || !p->pid)
		return;

	mts = MZ_OEM(p);
	if (IS_ERR_OR_NULL(mts))
		return;

	mts->is_vip = false;
	mts->is_static_vip = false;
}

void init_mz_rq(void)
{
	struct mz_rq *mrq;
	struct rq *rq;
	int cpu;

	for_each_possible_cpu(cpu) {
		rq = cpu_rq(cpu);
		if (!rq) {
			printk(KERN_ERR "failed to init mz rq(%d)", cpu);
			continue;
		}

		mrq = per_cpu_ptr(&mz_rq, rq->cpu);
		INIT_LIST_HEAD(&mrq->vip_list);
	}
}

bool can_task_migrate_this_cpu(struct task_struct *task, unsigned int dst_cpu)
{
	struct mz_rq *mrq;

	if (test_task_static_vip(task))
		return false;

	if (!test_task_is_fair(task))
		return false;

	mrq = per_cpu_ptr(&mz_rq, dst_cpu);
	if (list_empty(&mrq->vip_list))
		return false;

	if (global_debug_enabled)
		trace_printk("[mvt] non-vip task=%-12s pid=%d can not migrate vip_cpu=%d\n",
			     task->comm, task->pid, dst_cpu);

	return true;
}

void mz_replace_next_task_fair(struct rq *rq, struct task_struct **p,
			       struct sched_entity **se, bool *repick,
			       bool simple)
{
	struct mz_task_struct *mts;
	struct list_head *it, *next;
	struct mz_rq *mrq;
	struct rq *task_rq;
	struct sched_entity *s;
	int cpu;

	if (!is_vip_sched_feature_enabled())
		return;

	mrq = per_cpu_ptr(&mz_rq, rq->cpu);
	if (list_empty(&mrq->vip_list))
		return;

	it = mrq->vip_list.next;
	while (it != &mrq->vip_list) {
		mts = list_entry(it, struct mz_task_struct, vip_entry);
		next = it->next;
		it = next;

		if (mts->task->on_rq != 1) {
			list_del_init(&mts->vip_entry);
			if (global_debug_enabled)
				trace_printk("%s, NOT QUEUED vip task: %s, pid: %d, state: 0x%x, is_vip:%d\n",
					     "mz_replace_next_task_fair",
					     mts->task->comm, mts->task->pid,
					     mts->task->__state, mts->is_vip);
			goto drop;
		}

		cpu = task_thread_info(mts->task)->cpu;
		task_rq = cpu_rq(cpu);
		if (task_rq != rq) {
			if (global_debug_enabled)
				trace_printk("task %d on another rq\n",
					     mts->task->pid);
			list_del_init(&mts->vip_entry);
			goto drop;
		}

		if (cpu != rq->cpu) {
			list_del_init(&mts->vip_entry);
			if (global_debug_enabled)
				trace_printk("%s, TASK IS NOT ON RQ CPU vip task: %s, pid: %d, state: 0x%x, is_vip:%d task_cpu(temp) %d, rd->cpu:%d\n",
					     "mz_replace_next_task_fair",
					     mts->task->comm, mts->task->pid,
					     mts->task->__state, mts->is_vip,
					     task_thread_info(mts->task)->cpu, rq->cpu);
			goto drop;
		}

		if (test_task_vip(mts->task) ||
		    test_task_inherit_vip(mts->task)) {
			*p = mts->task;
			*se = &mts->task->se;
			*repick = true;

			if (global_debug_enabled)
				trace_printk("[mvt] PICK vip task: %s, pid: %d, state: 0x%x, is_vip:%d, se->on_rq: %d, rq->cpu:%d, task cpu:%d\n",
					     mts->task->comm, mts->task->pid,
					     mts->task->__state, mts->is_vip,
					     mts->task->se.on_rq, rq->cpu,
					     task_thread_info(mts->task)->cpu);

			if (simple) {
				for (s = *se; s; s = s->parent) {
					set_next_entity(cfs_rq_of(s), s);
					*se = s->parent;
				}
			}
			return;
		}

		list_del_init(&mts->vip_entry);
		if (global_debug_enabled)
			trace_printk("%s, NOT VIP task: %s, pid: %d, state: 0x%x, is_vip:%d\n",
				     "mz_replace_next_task_fair",
				     mts->task->comm, mts->task->pid,
				     mts->task->__state, mts->is_vip);
drop:
		put_task_struct(mts->task);
	}
}

void account_vip_runtime(struct rq *rq, struct task_struct *curr)
{
	struct mz_task_struct *mts;
	s64 delta;
	u64 total;

	mts = mz_mts_of(curr);

	if (!(rq->clock_update_flags & RQCF_UPDATED))
		update_rq_clock(rq);

	delta = (s64)curr->se.sum_exec_runtime - (s64)mts->sum_exec_baseline;
	if (delta < 0)
		delta = 0;

	total = (rq_clock_task(rq) + delta) - curr->se.exec_start;

	if (global_debug_enabled)
		trace_printk("[mvt] vip task: %s, pid:%d, cpu:%d, delta:%ld, curr->se.sum_exec_runtime:%ld, mts->sum_exec_baseline:%ld\n",
			     curr->comm, curr->pid, task_thread_info(curr)->cpu,
			     delta, curr->se.sum_exec_runtime,
			     mts->sum_exec_baseline);

	if ((s64)total < MZ_VIP_RUN_SLICE)
		return;

	mts->sum_exec_baseline += total;
	mts->total_exec += total;

	if (global_debug_enabled)
		trace_printk("[mvt] vip task: %s, pid:%d, cpu:%d, total_exec:%ld\n",
			     curr->comm, curr->pid, task_thread_info(curr)->cpu,
			     mts->total_exec);

	if (mts->total_exec > MZ_VIP_TOTAL_MAX) {
		list_del_init(&mts->vip_entry);
		if (global_debug_enabled)
			trace_printk("[mvt] expire total_exec, vip task: %s, pid:%d, cpu:%d, total_exec:%ld\n",
				     curr->comm, curr->pid,
				     task_thread_info(curr)->cpu,
				     mts->total_exec);
		put_task_struct(curr);
		return;
	}

	list_del_init(&mts->vip_entry);
	insert_vip_task_into_list(mts, per_cpu_ptr(&mz_rq, rq->cpu));

	if (global_debug_enabled)
		trace_printk("%s, requeue to exec, vip task: %s, pid:%d, cpu:%d\n",
			     "account_vip_runtime", curr->comm, curr->pid,
			     task_thread_info(curr)->cpu);
}

void mz_check_preempt_wakeup(struct rq *rq, struct task_struct *p, bool *preempt,
			     bool *nopreempt)
{
	struct task_struct *curr = rq->curr;
	struct list_head *ux;
	bool p_static, c_static;

	if (!is_vip_preempt_feature_enabled())
		return;

	if (!strcmp(curr->comm, "RenderThread"))
		return;

	p_static = test_task_static_vip(p);
	c_static = test_task_static_vip(curr);

	if (p_static) {
		if (c_static || test_task_inherit_vip(curr))
			goto both;
		goto wake;
	}

	if (!(test_task_inherit_vip(p) || c_static)) {
		if (!test_task_inherit_vip(curr))
			return;
	}

	if (!(test_task_inherit_vip(p) || c_static)) {
		if (!test_task_inherit_vip(curr))
			goto wake;
	}

	if (!test_task_inherit_vip(p)) {
		if (c_static)
			goto nopreempt;
		if (test_task_inherit_vip(curr))
			goto both;
		goto nopreempt;
	}

both:
	if (prio_higher(p, curr))
		*preempt = true;
	goto account;

nopreempt:
	*nopreempt = true;

account:
	ux = mz_get_ux_entry(curr);
	if (ux && !list_empty(ux))
		account_vip_runtime(rq, curr);
	return;

wake:
	*preempt = true;
	if (global_debug_enabled)
		trace_printk("[mvt] vip wakeup preempt task: %s, pid: %d, state: 0x%x, curr task: %s, pid: %d, state: 0x%x, rq->cpu: %d\n",
			     p->comm, p->pid, p->__state, curr->comm, curr->pid,
			     curr->__state, rq->cpu);
}

/* android_vh_scheduler_tick(unused, rq) */
void android_vh_scheduler_tick_handler(void *unused, struct rq *rq)
{
	struct task_struct *curr;
	struct mz_task_struct *mts;

	curr = rq->curr;
	if (!curr || !curr->pid)
		return;

	mts = MZ_OEM(curr);
	if (IS_ERR_OR_NULL(mts))
		return;

	raw_spin_lock(&rq->__lock);
	if (!list_empty(&mts->vip_entry))
		account_vip_runtime(rq, rq->curr);
	raw_spin_unlock(&rq->__lock);
}

/* android_rvh_can_migrate_task(unused, p, dst_cpu, can_migrate) */
void android_rvh_can_migrate_task_handler(void *unused,
						 struct task_struct *p,
						 int dst_cpu, int *can_migrate)
{
	if (!is_migrate_feature_enabled())
		return;

	if (can_task_migrate_this_cpu(p, dst_cpu))
		*can_migrate = 0;
}

/* android_rvh_check_preempt_wakeup(unused, rq, p, preempt, nopreempt, ...) */
void android_rvh_check_preempt_wakeup_handler(void *unused, struct rq *rq,
						     struct task_struct *p,
						     bool *preempt,
						     bool *nopreempt,
						     int wake_flags,
						     struct sched_entity *se,
						     struct sched_entity *pse,
						     int next_buddy_marked,
						     unsigned int granularity)
{
	mz_check_preempt_wakeup(rq, p, preempt, nopreempt);
}

/* android_rvh_replace_next_task_fair(unused, rq, p, se, repick, simple, prev) */
void android_rvh_replace_next_task_fair_handler(void *unused,
						       struct rq *rq,
						       struct task_struct **p,
						       struct sched_entity **se,
						       bool *repick, bool simple,
						       struct task_struct *prev)
{
	mz_replace_next_task_fair(rq, p, se, repick, simple);
}

/* ------------------------------------------------------------------ */
/* procfs                                                             */
/* ------------------------------------------------------------------ */

static const struct proc_ops proc_vip_task_debug_enabled_fops = {
	.proc_read	= proc_vip_task_debug_enabled_read,
	.proc_write	= proc_vip_task_debug_enabled_write,
};

static const struct proc_ops proc_vip_task_enabled_fops = {
	.proc_read	= proc_vip_task_enabled_read,
	.proc_write	= proc_vip_task_enabled_write,
};

static const struct proc_ops proc_vip_task_fops = {
	.proc_read	= proc_vip_task_read,
	.proc_write	= proc_vip_task_write,
};

int mz_vip_task_proc_init(void)
{
	d_mz_scheduler = proc_mkdir("mz_scheduler", NULL);
	if (!d_mz_scheduler) {
		printk(KERN_ERR "mvt: failed to create proc dir mz_scheduler\n");
		goto out;
	}

	d_vip_task = proc_mkdir("vip_task", d_mz_scheduler);
	if (!d_vip_task) {
		printk(KERN_ERR "mvt: failed to create proc dir vip_task\n");
		goto err_dir;
	}

	if (!proc_create("debug_enabled", 0666, d_vip_task,
			 &proc_vip_task_debug_enabled_fops)) {
		printk(KERN_ERR "mvt: failed to create proc node debug_enabled\n");
		goto err_debug;
	}

	if (!proc_create("enabled", 0666, d_vip_task,
			 &proc_vip_task_enabled_fops)) {
		printk(KERN_ERR "mvt: failed to create proc node enabled\n");
		goto err_enabled;
	}

	if (!proc_create("vip_task", 0666, d_vip_task, &proc_vip_task_fops)) {
		printk(KERN_ERR "mvt: failed to create proc node vip_task\n");
		goto err_node;
	}

	return 0;

err_node:
	remove_proc_entry("enabled", d_vip_task);
err_enabled:
	remove_proc_entry("debug_enabled", d_vip_task);
err_debug:
	remove_proc_entry("vip_task", d_mz_scheduler);
err_dir:
	remove_proc_entry("mz_scheduler", NULL);
out:
	return -ENOENT;
}

static ssize_t proc_vip_task_debug_enabled_read(struct file *file,
						char __user *buf, size_t count,
						loff_t *ppos)
{
	char kbuf[30] = {0};
	int len;

	len = snprintf(kbuf, sizeof(kbuf), "debug_enabled: %s\n",
		       global_debug_enabled ? "true" : "false");

	return simple_read_from_buffer(buf, count, ppos, kbuf, len);
}

static ssize_t proc_vip_task_debug_enabled_write(struct file *file,
						 const char __user *buf,
						 size_t count, loff_t *ppos)
{
	int val = 0;
	char kbuf[20] = {0};
	size_t size = count > sizeof(kbuf) - 1 ? sizeof(kbuf) - 1 : count;
	int ret;

	if (copy_from_user(kbuf, buf, size))
		return -EFAULT;

	kbuf[size] = '\0';

	ret = kstrtoint(strim(kbuf), 10, &val);
	if (ret)
		return ret;

	global_debug_enabled = val;

	return size;
}

static ssize_t proc_vip_task_enabled_read(struct file *file, char __user *buf,
					  size_t count, loff_t *ppos)
{
	char kbuf[300] = {0};
	int len;

	len = snprintf(kbuf, sizeof(kbuf),
		       "\n\nvip task feature list:\nFEATURE_BINDER    %s\nFEATURE_SCHED     %s\nFEATURE_PREEMPT   %s\nFEATURE_MIGRATE   %s\n\n\nenabled: 0x%x\n",
		       is_binder_feature_enabled() ? "TRUE" : "FALSE",
		       is_vip_sched_feature_enabled() ? "TRUE" : "FALSE",
		       is_vip_preempt_feature_enabled() ? "TRUE" : "FALSE",
		       is_migrate_feature_enabled() ? "TRUE" : "FALSE",
		       global_vip_task_enabled);

	printk(KERN_INFO "mvt: %s, global_vip_task_enabled=0x%x\n", __func__,
	       global_vip_task_enabled);

	return simple_read_from_buffer(buf, count, ppos, kbuf, len);
}

static ssize_t proc_vip_task_enabled_write(struct file *file,
					   const char __user *buf,
					   size_t count, loff_t *ppos)
{
	int val = 0;
	char kbuf[20] = {0};
	size_t size = count > sizeof(kbuf) - 1 ? sizeof(kbuf) - 1 : count;
	int ret;

	if (copy_from_user(kbuf, buf, size))
		return -EFAULT;

	kbuf[size] = '\0';

	ret = kstrtoint(strim(kbuf), 16, &val);
	if (ret)
		return ret;

	global_vip_task_enabled = val;

	return size;
}

static ssize_t proc_vip_task_read(struct file *file, char __user *buf,
				  size_t count, loff_t *ppos)
{
	char kbuf[1900] = {0};
	struct task_struct *g, *t;
	struct mz_task_struct *mts;
	char *p = kbuf;
	size_t len;

	rcu_read_lock();
	for_each_process_thread(g, t) {
		task_lock(g);

		mts = MZ_OEM(t);
		if (!IS_ERR_OR_NULL(mts) && (mts->is_vip ||
					     test_task_inherit_vip(t))) {
			p += snprintf(p, sizeof(kbuf) - 1 - (size_t)(p - kbuf),
				      "vip task: %s pid: %d\n", t->comm, t->pid);
			printk(KERN_INFO "mvt: vip task: %s pid: %d\n",
			       t->comm, t->pid);
		}

		task_unlock(g);
	}
	rcu_read_unlock();

	len = strnlen(kbuf, sizeof(kbuf));

	return simple_read_from_buffer(buf, count, ppos, kbuf, len);
}

static DEFINE_MUTEX(vip_mutex);

static ssize_t proc_vip_task_write(struct file *file, const char __user *buf,
				   size_t count, loff_t *ppos)
{
	char kbuf[20] = {0};
	char pid_buf[8] = "0";
	char mode_buf[8] = "0";
	int val = 0;
	size_t size;
	char *p, *tok;
	struct task_struct *t;
	struct mz_task_struct *mts;
	int ret;

	if (count == 0 || count > sizeof(kbuf)) {
		printk(KERN_INFO "mvt: size = %d EINVAL\n", (int)count);
		return -EINVAL;
	}

	size = count > sizeof(kbuf) - 1 ? sizeof(kbuf) - 1 : count;

	if (copy_from_user(kbuf, buf, size))
		return -EFAULT;

	kbuf[size] = '\0';

	p = strim(kbuf);

	tok = strsep(&p, " ");
	if (tok && *tok)
		strscpy(pid_buf, tok, sizeof(pid_buf));

	tok = strsep(&p, " ");
	if (tok && *tok)
		strscpy(mode_buf, tok, sizeof(mode_buf));

	ret = kstrtoint(pid_buf, 10, &val);
	if (ret)
		return ret;

	if (val > 0x8000) {
		printk(KERN_ERR "mvt: invail pid: %d\n", val);
		return -EINVAL;
	}

	mutex_lock(&vip_mutex);
	printk(KERN_INFO "mvt: otp_str[0] %s, %d\n", pid_buf, val);
	printk(KERN_INFO "mvt: otp_str[1] %s\n", mode_buf);

	rcu_read_lock();
	t = find_task_by_vpid(val);
	if (!t) {
		printk(KERN_ERR "mvt: can not find task pid: %d\n", val);
	} else {
		get_task_struct(t);
		mts = MZ_OEM(t);
		if (IS_ERR_OR_NULL(mts)) {
			put_task_struct(t);
		} else if (!strcmp(mode_buf, "true")) {
			mts->is_vip = true;
			printk(KERN_INFO "mvt: set task %s, pid: %d vip\n",
			       t->comm, val);
			put_task_struct(t);
		} else if (!strcmp(mode_buf, "false")) {
			mts->is_vip = false;
			printk(KERN_INFO "mvt: unset task %s, pid: %d vip\n",
			       t->comm, val);
			put_task_struct(t);
		} else {
			printk(KERN_ERR "mvt: invail true/false\n");
			put_task_struct(t);
		}
	}
	rcu_read_unlock();
	mutex_unlock(&vip_mutex);

	return size;
}
