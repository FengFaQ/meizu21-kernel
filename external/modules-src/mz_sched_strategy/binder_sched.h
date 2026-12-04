/* SPDX-License-Identifier: GPL-2.0 */
/*
 * binder_sched.h -- shared declarations of the Meizu binder scheduling
 * strategy module (ROM vendor_dlkm module mz_sched_strategy.ko).
 *
 * Reconstruction of Meizu 21 (M2461 / SM8650 / 6.1.25) mz_sched_strategy.
 * Every structure layout below is taken verbatim from the ROM module's own
 * split BTF (struct mz_task_struct 128 B, struct mz_binder_struct 8 B,
 * struct locking_info 24 B and the enums); see
 * 07-verify/REBUILD-mz_sched_strategy.md.
 */
#ifndef _BINDER_SCHED_H
#define _BINDER_SCHED_H

#include <linux/types.h>
#include <linux/list.h>
#include <linux/sched.h>
#include <linux/atomic.h>

/* ---- enums (ROM .BTF order/values) ---- */
enum MBS_STATUS {
	MBS_INVALID = 0,
	MBS_VALID = 1,
	MBS_NOT_ASYNC_UX = 2,
};

enum ASYNC_UX_ENABLE_ITEM {
	ASYNC_UX_DISABLE = 0,
	ASYNC_UX_ENABLE_ENQUEUE = 1,
	ASYNC_UX_ENABLE_INSERT_QUEUE = 2,
	ASYNC_UX_ENABLE_MAX = 3,
};

/* anonymous log-level bitmap (module_param binder_sched_debug) */
enum {
	LOG_BINDER_SYSTRACE_LVL0 = 0x1,
	LOG_BINDER_SYSTRACE_LVL1 = 0x2,
	LOG_SET_ASYNC_UX = 0x4,
	LOG_TRACK_ASYNC_UX = 0x8,
	LOG_SET_SYNC_UX = 0x10,
	LOG_GET_LAST_ASYNC = 0x20,
	LOG_TRACK_LAST_ASYNC = 0x40,
	LOG_SET_ASYNC_AFTER_PENDING = 0x80,
	LOG_SET_SF_UX = 0x100,
};

enum INHERIT_VIP_TYPE {
	INHERIT_VIP_BINDER = 0,
	INHERIT_VIP_RWSEM = 1,
	INHERIT_VIP_MUTEX = 2,
	INHERIT_VIP_FUTEX = 3,
	INHERIT_VIP_MAX = 4,
};

/* anonymous binder ux state enum */
enum {
	STATE_BINDER_UX_NONE = 0,
	STATE_SYNC_UNSET_UX = 1,
	STATE_SYNC_RT_NOT_SET = 2,
	STATE_SYNC_TYPE_UNEXPECTED = 3,
	STATE_SYNC_NOT_SET = 4,
	STATE_ASYNC_UNSET_UX = 5,
	STATE_ASYNC_NOT_SET_LAST_UX = 6,
	STATE_NO_BINDER_THREAD = 7,
	STATE_ASYNC_NO_THREAD_NO_PENDING = 8,
	STATE_SYNC_INSERT_QUEUE = 9,
	STATE_ASYNC_INSERT_QUEUE = 10,
	STATE_SYNC_SET_UX = 20,
	STATE_SYNC_RESET_UX = 21,
	STATE_SYNC_RT_SET_UX = 22,
	STATE_ASYNC_SET_UX = 23,
	STATE_ASYNC_SET_LAST_UX = 24,
	STATE_ASYNC_SET_UX_AFTER_PENDING = 25,
};

enum VIP_STATE_TYPE {
	VIP_STATE_INVALID = 0,
	VIP_STATE_NONE = 1,
	VIP_TASK_STATE = 2,
	VIP_STATE_INHERIT = 3,
	MAX_VT_STATE_TYPE = 4,
};

/* anonymous insert-limit index */
enum {
	NUM_INSERT_ID1 = 0,
	NUM_INSERT_ID2 = 1,
	NUM_INSERT_MAX = 2,
};

enum ASYNC_UX_TEST_ITEM {
	ASYNC_UX_TEST_DISABLE = 0,
	ASYNC_UX_RANDOM_LOW_INSERT_TEST = 1,
	ASYNC_UX_RANDOM_HIGH_INSERT_TEST = 2,
	ASYNC_UX_RANDOM_LOW_ENQUEUE_TEST = 3,
	ASYNC_UX_RANDOM_HIGH_ENQUEUE_TEST = 4,
	ASYNC_UX_INORDER_TEST = 5,
};

/* ---- structures (ROM .BTF layout) ---- */
struct binder_node;
struct binder_transaction;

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

struct mz_binder_struct {
	int async_ux_enable;
	bool pending_async;
};

/* imported from mz_vip_task.ko */
extern bool test_task_vip(struct task_struct *task);
extern bool test_task_is_rt(struct task_struct *task);
extern bool test_inherit_vip(struct task_struct *task, int type);
extern bool test_set_inherit_vip(struct task_struct *task);
extern int get_vip_state_type(struct task_struct *task);
extern void set_inherit_vip(struct task_struct *task, int type, int depth,
			    int inherit_val);
extern void reset_inherit_vip(struct task_struct *inherit_task,
			      struct task_struct *vip_task, int reset_type);
extern void unset_inherit_vip(struct task_struct *task, int type);

/* module parameters / globals (defined in binder_sched.c) */
extern unsigned int g_sched_enable;
extern unsigned int g_sched_debug;
extern unsigned int async_ux_test;
extern int g_async_ux_enable;
extern int async_insert_queue;
extern unsigned int sync_insert_queue;
extern int g_set_last_async_ux;
extern int g_set_async_ux_after_pending;
extern struct kmem_cache *mz_binder_struct_cachep;

int tracing_mark_write(const char *buf);
void binder_vip_state_systrace(struct task_struct *from,
			       struct task_struct *target, int vip_state,
			       int systrace_lvl);
void set_binder_thread_node(struct binder_transaction *t,
			    struct task_struct *task, bool sync, bool reset);
bool check_sf_thread_async_ux(struct task_struct *task,
			      struct binder_transaction *t,
			      struct mz_binder_struct *mbs);

#define MZ_OEM(p)	((struct mz_task_struct *)(unsigned long)(p)->android_oem_data1[0])
#define MZ_BINDER(t)	((struct mz_binder_struct *)(unsigned long)(t)->android_vendor_data1)

#endif /* _BINDER_SCHED_H */
