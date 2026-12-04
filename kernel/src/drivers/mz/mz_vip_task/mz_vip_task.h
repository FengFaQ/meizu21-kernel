/* SPDX-License-Identifier: GPL-2.0 */
/*
 * mz_vip_task.h -- shared declarations of the Meizu VIP-task driver.
 *
 * Reconstruction of the ROM vendor_dlkm module mz_vip_task.ko (Meizu 21 /
 * M2461 / SM8650 / 6.1.25).  The layout below is taken verbatim from the
 * ROM module's own split BTF (struct mz_task_struct size 128, struct mz_rq
 * size 16, the three enums and struct locking_info); see
 * 07-verify/REBUILD-mz_vip_task.md.
 *
 * The composite types live in this header (not in the .c) on purpose:
 * genksyms only registers a composite type that the exporting TU sees via
 * #include (see 05-modules/mz_chg_manager/RECOVERY-NOTES.md).
 */
#ifndef _MZ_VIP_TASK_H
#define _MZ_VIP_TASK_H

#include <linux/types.h>
#include <linux/list.h>
#include <linux/atomic.h>
#include <linux/sched.h>

enum FEATURE_TYPE {
	NO_FEATURE_TYPE = 0,
	FEATURE_BINDER_TYPE = 1,
	FEATURE_SCHED_TYPE = 2,
	FEATURE_PREEMPT_TYPE = 3,
	FEATURE_MIGRATE_TYPE = 4,
	FEATURE_MAX = 5,
};

enum VIP_STATE_TYPE {
	VIP_STATE_INVALID = 0,
	VIP_STATE_NONE = 1,
	VIP_TASK_STATE = 2,
	VIP_STATE_INHERIT = 3,
	MAX_VT_STATE_TYPE = 4,
};

enum INHERIT_VIP_TYPE {
	INHERIT_VIP_BINDER = 0,
	INHERIT_VIP_RWSEM = 1,
	INHERIT_VIP_MUTEX = 2,
	INHERIT_VIP_FUTEX = 3,
	INHERIT_VIP_MAX = 4,
};

struct binder_node;

struct locking_info {
	u64 waittime_stamp;
	struct task_struct *holder;
	u32 waittype;
	bool vip_contrib;
};

struct mz_task_struct {
	struct task_struct *task;
	struct list_head vip_entry;
	bool is_vip;
	bool is_static_vip;
	u64 sum_exec_baseline;
	u64 total_exec;
	int vip_depth;
	atomic64_t inherit_vip;
	int vip_state;
	u64 inherit_vip_start;
	int binder_async_ux_enable;
	bool binder_async_ux_sts;
	int binder_thread_mode;
	struct binder_node *binder_thread_node;
	struct locking_info lkinfo;
};

struct mz_rq {
	struct list_head vip_list;
};

/* vip_state layout: bit8 = "inherit value installed", low byte = value */
#define MZ_VIP_STATE_INHERIT	0x00000100
#define MZ_VIP_STATE_MASK	0xffffff00
#define MZ_VIP_STATE_VALUE	0xff

extern struct kmem_cache *mz_task_struct_cachep;
extern unsigned long global_vip_task_enabled;
extern int global_debug_enabled;

bool test_task_vip(struct task_struct *task);
bool test_task_static_vip(struct task_struct *task);
bool test_task_is_rt(struct task_struct *task);
bool test_task_is_fair(struct task_struct *task);
bool test_task_inherit_vip(struct task_struct *task);
bool test_set_inherit_vip(struct task_struct *task);
bool test_inherit_vip(struct task_struct *task, int type);
bool test_task_vip_depth(int vip_depth);
int get_vip_state_type(struct task_struct *task);

void inherit_vip_inc(struct task_struct *task, int type);
void inherit_vip_sub(struct task_struct *task, int type, int value);
void set_inherit_vip(struct task_struct *task, int type, int depth, int inherit_val);
void reset_inherit_vip(struct task_struct *inherit_task, struct task_struct *vip_task,
		       int reset_type);
void unset_inherit_vip(struct task_struct *task, int type);
void unset_inherit_vip_value(struct task_struct *task, int type, int value);

/* cross-TU (module is built from two objects, like the ROM) */
struct rq;
void mz_check_preempt_wakeup(struct rq *rq, struct task_struct *p, bool *preempt,
			     bool *nopreempt);
void mz_replace_next_task_fair(struct rq *rq, struct task_struct **p,
			       struct sched_entity **se, bool *repick, bool simple);
struct list_head *mz_get_ux_entry(struct task_struct *p);
bool test_vip_task_exist(struct mz_task_struct *mts, struct list_head *head);
bool test_task_is_fair(struct task_struct *task);
void insert_vip_task_into_list(struct mz_task_struct *mts, struct mz_rq *mrq);
bool prio_higher(struct task_struct *task_a, struct task_struct *task_b);
void inherit_state_systrace_c(struct task_struct *p);
void inherit_depth_systrace_c(struct task_struct *p);
int tracing_mark_write(const char *buf);
bool is_binder_feature_enabled(void);
bool is_vip_sched_feature_enabled(void);
bool is_vip_preempt_feature_enabled(void);
bool is_migrate_feature_enabled(void);
void account_vip_runtime(struct rq *rq, struct task_struct *curr);
void init_mz_rq(void);
int mz_vip_task_proc_init(void);
int mz_oemdata_init(void);
void mz_oemdata_deinit(void);
int register_vip_task_vendor_hooks(void);
void android_vh_cgroup_set_task_handler(void *unused, int ret,
					struct task_struct *task);
void android_rvh_sched_fork_handler(void *unused, struct task_struct *p);
void android_rvh_dequeue_task_handler(void *unused, struct rq *rq,
				      struct task_struct *p, int flags);
void android_rvh_enqueue_task_handler(void *unused, struct rq *rq,
				      struct task_struct *p, int flags);
void android_rvh_finish_prio_fork_handler(void *ignore, struct task_struct *p);
void android_rvh_can_migrate_task_handler(void *unused, struct task_struct *p,
					  int dst_cpu, int *can_migrate);
void android_vh_scheduler_tick_handler(void *unused, struct rq *rq);
void android_vh_syscall_prctl_finished_handler(void *ignore, int option,
					       struct task_struct *p);

#endif /* _MZ_VIP_TASK_H */
