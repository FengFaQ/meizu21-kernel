/* SPDX-License-Identifier: GPL-2.0 */
/*
 * mz_locking_opt.h — types recovered from the .BTF section of the ROM
 * vendor_dlkm/mz_locking_opt.ko (split BTF, base = vmlinux.btf with 126138
 * types). Every layout below is byte-exact per BTF; see RECOVERY-NOTES.md.
 */
#ifndef _MZ_LOCKING_OPT_H
#define _MZ_LOCKING_OPT_H

#include <linux/types.h>
#include <linux/list.h>
#include <linux/spinlock.h>
#include <linux/atomic.h>
#include <linux/sched.h>
#include <linux/mm_types.h>

/* ---------- enums (BTF type ids in comments) ---------- */

/* [14] */
enum LOCK_FEATURE_TYPE {
	LOCK_NO_FEATURE = 0,
	LOCK_FEATURE_MUTEX = 1,
	LOCK_FEATURE_RWSEM = 2,
	LOCK_FEATURE_FUTEX = 3,
	LOCK_FEATURE_MONITOR = 4,
	LOCK_FEATURE_MAX = 5,
};

/* [52]  lock_type */
enum lock_type {
	MUTEX = 0,
	RWSEM_READ = 1,
	RWSEM_WRITE = 2,
	OSQ_MUTEX = 3,
	OSQ_RWSEM_READ = 4,
	OSQ_RWSEM_WRITE = 5,
	FUTEX_ART = 6,
	LOCK_TYPES = 7,
};

/* [53] */
enum watermark {
	LOW_THRES = 0,
	HIGH_THRES = 1,
	FATAL_THRES = 2,
	MAX_THRES = 3,
};

/* [54] */
enum group_type {
	GRP_VIP = 0,
	GRP_RT = 1,
	GRP_OT = 2,
	GRP_BG = 3,
	GRP_FG = 4,
	GRP_TA = 5,
	GRP_TYPES = 6,
};

/* [113] */
enum LOCK_TYPE {
	LOCK_OTHER = 0,
	LOCK_MUTEX = 1,
	LOCK_RWSEM = 2,
	LOCK_COND = 3,
	LOCK_SEM = 4,
	LOCK_BARRIER = 5,
	LOCK_GUARD = 6,
	LOCK_THREAD = 7,
	LOCK_MAX = 8,
};

/* [114] */
enum INHERIT_VIP_TYPE {
	INHERIT_VIP_BINDER = 0,
	INHERIT_VIP_RWSEM = 1,
	INHERIT_VIP_MUTEX = 2,
	INHERIT_VIP_FUTEX = 3,
	INHERIT_VIP_MAX = 4,
};

/* [115] */
enum VIP_STATE_TYPE {
	VIP_STATE_INVALID = 0,
	VIP_STATE_NONE = 1,
	VIP_TASK_STATE = 2,
	VIP_STATE_INHERIT = 3,
	MAX_VT_STATE_TYPE = 4,
};

/* ---------- structs: exact BTF layout ---------- */

/*
 * [45] size=32
 *   level[3]           atomic_t   +0
 *   total_nr           atomic_t   +12
 *   total_time         atomic64_t +16
 *   exp_total_time     atomic64_t +24
 */
struct track_stat {
	atomic_t level[MAX_THRES];
	atomic_t total_nr;
	atomic64_t total_time;
	atomic64_t exp_total_time;
};

/* [43] size=224 = 7 * sizeof(struct track_stat) */
struct lock_stats {
	struct track_stat per_type_stat[LOCK_TYPES];
};

/*
 * [41] size=64
 *   fatal_head   list_head  +0
 *   fatal_min    list_head *+16
 *   list_cnt     int        +24
 *   fatal_lock   spinlock_t +28
 */
struct record_struct {
	struct list_head fatal_head;
	struct list_head *fatal_min;
	int list_cnt;
	spinlock_t fatal_lock;
};

/*
 * [49] size=2072
 *   top_htlb[256]    hlist_head * +0     (2048 bytes)
 *   total_cnt[3]     atomic_t    +2048
 *   top_hash_pool    char *      +2064
 */
struct top_info {
	struct hlist_head *top_htlb[256];
	atomic_t total_cnt[MAX_THRES];
	char *top_hash_pool;
};

/*
 * [63] size=120
 *   node     hlist_node     +0
 *   addr[10] unsigned long  +16
 *   naddrs   int            +96
 *   cnt      long           +104
 *   type     int            +112     (enum lock_type)
 *   grp_idx  int            +116     (enum group_type)
 *
 * Faithful to every access: `cnt` at +0x68, `type` at +0x70, `grp_idx`
 * at +0x74 are the exact displacements used throughout hash_insert_node,
 * compare_cnt, gen_top_node and top_stats_show.
 */
struct top_node {
	struct hlist_node node;
	unsigned long addr[10];
	int naddrs;
	long cnt;
	int type;
	int grp_idx;
};

/*
 * [56] size=120
 *   timestamp     u64                +0
 *   wait_time     u64                +8
 *   wait_type     u32                +16
 *   waiter_tid    pid_t              +20
 *   waiter_pid    pid_t              +24
 *   grp_type      int                +28
 *   waiter_comm   char[16]           +32
 *   addr[6]       unsigned long      +48
 *   naddrs        int                +96
 *   node          list_head          +104
 *
 * The container relationship is node @+0x68 from the object base, which is
 * exactly sizeof(*this) - offsetof(node) is not used; instead the code does
 * `x - 0x68` to get from node back to the fatal_info, consistent with
 * sizeof(struct fatal_info)==120 and offsetof(node)==104 (0x68).
 */
struct fatal_info {
	u64 timestamp;
	u64 wait_time;
	u32 wait_type;
	pid_t waiter_tid;
	pid_t waiter_pid;
	int grp_type;
	char waiter_comm[16];
	unsigned long addr[6];
	int naddrs;
	struct list_head node;
};

/* [116] size=12 (this is the FUTEX_LOCK_PI2 user struct layout) */
struct futex_uinfo {
	u32 cmd;
	u32 owner_tid;
	u32 lock_type;
};

/*
 * [61] size=24
 *   waittime_stamp  u64   +0
 *   holder          task* +8
 *   waittype        u32   +16
 *   vip_contrib     bool  +20
 *
 * Evidence: `[mts + 0x68]` is the timestamp slot (lk_contended/lk_acquired
 * store sched_clock() there); `[mts + 0x70]` is the holder pointer;
 * `[mts + 0x78]` is a u32 read/written by android_vh_do_futex_handler and
 * read by the futex systrace handlers; `[mts + 0x7c]` is the bool that
 * boost_holder sets and the wake path clears.
 */
struct locking_info {
	u64 waittime_stamp;
	struct task_struct *holder;
	u32 waittype;
	bool vip_contrib;
};

struct binder_node;

/*
 * [58] size=128 — the module's private extension hung off
 * task_struct->android_oem_data1 (task +0xdd8).
 *
 * VERIFIED against mz_vip_task.ko, which owns this struct:
 *   test_task_vip        reads byte at +0x18 -> is_vip
 *   test_task_static_vip reads byte at +0x19 -> is_static_vip
 *   get_vip_state_type   reads byte at +0x41 -> lkinfo.vip_contrib
 *                        (0x68 = lkinfo @104 + vip_contrib @20)
 */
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

#endif /* _MZ_LOCKING_OPT_H */