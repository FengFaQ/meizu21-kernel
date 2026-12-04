// SPDX-License-Identifier: GPL-2.0
/*
 * mz_locking_opt_stat.c — kern_lock_stat engine, part of TU-A.
 *
 * Split out only for readability: every function here has a section-relative
 * (.text -> .text, no symbol) reference from or to code in mz_locking_opt.c,
 * which proves they were assembled into the same object file.
 *   e.g. .text+0x41bc (lk_acquired) -> track_stat_update  has NO reloc
 *        .text+0x2f74 (kern_lstat_init) -> 0x3628        has NO reloc
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/sort.h>
#include <linux/sched.h>
#include <linux/sched/clock.h>
#include <linux/sched/task.h>
#include <linux/sched/signal.h>
#include <linux/spinlock.h>
#include <linux/atomic.h>
#include <linux/ktime.h>
#include <linux/jiffies.h>
#include <linux/string.h>
#include <linux/tracepoint.h>
#include <linux/stacktrace.h>
#include <linux/kallsyms.h>
#include <linux/rcupdate.h>
#include <linux/futex.h>
#include <linux/rwsem.h>

#include <trace/hooks/dtask.h>
#include <trace/hooks/rwsem.h>
#include <trace/hooks/futex.h>

#include "mz_locking_opt.h"
#include "mz_locking_opt_vip.h"

/* ---- globals owned by mz_locking_opt.c ---- */
extern unsigned long global_lock_opt_enabled;
extern unsigned int global_lock_opt_debug;
extern struct proc_dir_entry *d_mz_locking;

/*
 * The futex lifetime counters. Declared here (definition lives in
 * mz_locking_opt_futex.c, which is where the increments are) because the
 * futex_stat proc handlers in TU-A read them.
 */
extern unsigned long futex_inherit_set_times;
extern unsigned long futex_inherit_unset_times;
extern unsigned long futex_inherit_useless_times;
extern unsigned long futex_low_count;
extern unsigned long futex_high_count;
extern unsigned long futex_all_wait_counts;
extern unsigned long futex_vip_wait_counts;
extern unsigned long futex_vip_insert_counts;
extern unsigned long futex_vip_wait_total_us;
extern unsigned long futex_vip_wait_max_us;
extern unsigned long futex_vip_wait_longer_than_100ms_counts;
extern unsigned long futex_vip_wait_longer_than_200ms_counts;
extern unsigned long futex_vip_insert_save_total_us;
extern unsigned long futex_vip_insert_save_max_us;

/* ================= engine-private state ================= */

/*
 * .data..read_mostly:0x0, 252 bytes.
 * Address arithmetic recovered from lock_thres_ctrl_write (0x50e0..0x5104):
 *   umaddl x8, w8(group), #0x54(84), &thres_array
 *   umaddl x8, w9(type),  #0xc(12),  x8
 *   str    w11, [x8, x10(level), lsl #2]
 * => [group][7 types][3 levels] of u32, stride 84 and 12. 252 = 3*84.
 * The show side uses exactly three group bases (+0x0, +0x54, +0xa8) and
 * labels them VIP / "RT " / "OT ". The write side additionally accepts
 * GRP_BG..GRP_TA names in the *switch*, but the group index it computes is
 * only 0/1/2 -- see RECOVERY-NOTES §7.3.
 */
static u32 thres_array[3][LOCK_TYPES][MAX_THRES] = {
	{	/* GRP_VIP */
		{ 8000000, 15000000, 30000000 },    /* MUTEX */
		{ 8000000, 15000000, 30000000 },    /* RWSEM_READ */
		{ 8000000, 15000000, 30000000 },    /* RWSEM_WRITE */
		{ 1000000, 4000000,  20000000 },    /* OSQ_MUTEX */
		{ 0,       0,        0 },           /* OSQ_RWSEM_READ */
		{ 1000000, 3000000,  15000000 },    /* OSQ_RWSEM_WRITE */
		{ 30000000, 50000000, 100000000 },  /* FUTEX_ART */
	},
	{	/* GRP_RT */
		{ 2000000, 5000000, 20000000 },
		{ 2000000, 5000000, 20000000 },
		{ 2000000, 5000000, 20000000 },
		{ 300000,  1000000, 5000000 },
		{ 0,       0,       0 },
		{ 300000,  1000000, 5000000 },
		{ 2000000, 5000000, 20000000 },
	},
	{	/* GRP_OT */
		{ 12000000, 25000000, 40000000 },
		{ 12000000, 25000000, 50000000 },
		{ 12000000, 25000000, 50000000 },
		{ 5000000,  8000000,  30000000 },
		{ 0,        0,        0 },
		{ 5000000,  8000000,  30000000 },
		{ 80000000, 160000000, 300000000 },
	},
};

/* .bss:0xc0, 448 = 7 * 64 */
static struct record_struct fatal_record[LOCK_TYPES];
/* .bss:0x290, 1344 = 6 * 224 */
static struct lock_stats stats_info[GRP_TYPES];
/* .bss:0x7d0, 2072 */
static struct top_info tinfo;
/* .bss:0xfe8, 28 = 7 * 4 */
static int proc_type[LOCK_TYPES];
/* .bss:0x280 / 0x288 */
/* ROM symtab: both GLOBAL (bind 1) in .bss at +0x280 and +0x288 */
struct proc_dir_entry *d_lock_monitor;
struct proc_dir_entry *d_lock_stats;
/* .bss:0x1008, 2400 = 3 * 800: 100 node pointers per group */
static struct top_node *vector[3][100];
/* .bss:0x1968, 666 bytes: sprint_symbol() scratch */
static char trace_str[666];

/* .data:0x0, 72 = 9 pointers */
static const char *const lock_type_str[LOCK_MAX + 1] = {
	"other", "mutex", "rwsem", "cond", "sem", "barrier", "guard",
	"thread", "unknown",
};
/* .data:0x48 = 1 — see RECOVERY-NOTES §7.2 */
static int fatal_record_mode = 1;
/* .data:0x50, 64 = 8 pointers, indexed by enum lock_type */
static const char *const kern_lock_type_str[LOCK_TYPES + 1] = {
	"MUTEX", "RWSEM_READ", "RWSEM_WRITE", "OSQ_MUTEX", "OSQ_RWSEM_READ",
	"OSQ_RWSEM_WRITE", "FUTEX_ART", "LOCK_TYPES",
};
/* .rodata:0x140, 48 = 6 pointers */
static const char *const group_str[GRP_TYPES] = {
	"VIP", "RT ", "OT ", "BG", "FG", "TA",
};
/* .rodata:0x420, 7 ints: stack_trace_save() depth for fatal_info */
static const int fatal_stack_entries[LOCK_TYPES] = { 4, 3, 3, 3, 3, 3, 3 };
/* .rodata:0x43c, 7 ints: stack_trace_save() depth for top_node */
static const int top_stack_entries[LOCK_TYPES] = { 3, 2, 2, 2, 2, 2, 2 };

/*
 * The ROM's mts accessor, inlined everywhere as
 *   mts = current->android_oem_data1 (task+0xdd8)
 *   valid iff current && current->pid && mts && !IS_ERR(mts)
 * The generated `cmn x8,#0x1,lsl #12 ; ccmp x8,#0,#4,ls ; csel x8,xzr,x8,eq`
 * is IS_ERR_OR_NULL() combined with the pid test.
 */
static inline struct mz_task_struct *mz_mts(struct task_struct *t)
{
	struct mz_task_struct *m;

	if (!t || !t->pid)
		return NULL;
	m = MZ_TASK_OEM_DATA(t);
	if (IS_ERR_OR_NULL(m))
		return NULL;
	return m;
}

/* ================= track_stat_update ================= */

/*
 * track_stat_update — .text:0x3b0c
 * BTF proto: int (int grp_idx, int type, struct track_stat *ts, u64 time)
 *
 * Guard sequence at 0x3b1c..0x3b3c: ts != NULL; type < 7; grp*84+type*12 <= 0xf0.
 * Then three descending threshold tests, each `cmp x12, x3 ; b.hs` (unsigned
 * >=) on thres_array[grp][type][level]:
 *   0x3b7c compares ts-relative? no: it compares [thres..+0x8] (HIGH) first,
 *   i.e. the code tests FATAL, then HIGH, then LOW and stores 2/1/0.
 * On success: atomic_inc(&ts->level[level]) and atomic64_add(time,
 * &ts->exp_total_time) (0x3bf0..0x3c9c), then the debug trace line.
 * Returns the level, or -1 when the time is below LOW.
 */
static int track_stat_update(int grp_idx, int type, void *ts, u64 time)
{
	struct track_stat *st = ts;
	int level;

	if (!st)
		return -1;
	if (type >= LOCK_TYPES || grp_idx >= 3)
		return -1;

	if (time >= thres_array[grp_idx][type][FATAL_THRES])
		level = FATAL_THRES;
	else if (time >= thres_array[grp_idx][type][HIGH_THRES])
		level = HIGH_THRES;
	else if (time >= thres_array[grp_idx][type][LOW_THRES])
		level = LOW_THRES;
	else
		return -1;

	atomic_inc(&st->level[level]);
	atomic64_add(time, &st->exp_total_time);

	if (global_lock_opt_debug)
		trace_printk("[kern_lock_stat] : add exceed low thres item, grp = %s,type = %s, time = %lu\n",
			     group_str[grp_idx], lock_type_str[type],
			     (unsigned long)time);
	return level;
}

/* ================= fatal_info ================= */

/*
 * gen_insert_fatal_info — .text:0x2a00
 * BTF proto: int (int type, u64 time)
 *
 * 0x2a20: kmalloc_trace(kmalloc_caches+0x38, GFP 0xa20, 0x78) -> sizeof
 * struct fatal_info == 120, matching BTF.
 * Fields written:
 *   +0x00 sched_clock()
 *   +0x08 time                    (str x22,[x19,#0x8])
 *   +0x10 wait_type = type        (str w20,[x19,#0x10])
 *   +0x14 waiter_tid = current->pid
 *   +0x18/+0x1c = stp wzr,w8 where w8 is the classify result -> grp_type at
 *        +0x1c (!) and the group's wait-type at +0x18. BTF says grp_type is
 *        at +28 (0x1c) and wait_type at +16 -- consistent.
 *   +0x20 waiter_comm from current->comm (0x848), 16 bytes
 *   +0x60 naddrs = stack_trace_save(+0x30, depth[type], skip 6)
 *   then inserted into fatal_record[type] under the spinlock.
 *
 * The list keeps at most 5 entries (0x2b50: ldr w8,[x25] where x25 is
 * &rec->list_cnt, compared to 4 with b.gt => ">= 5" takes the eviction path).
 * Eviction (0x2bb4..0x2c70): fatal_record_mode == 2 forces reject; otherwise
 * the oldest entry is dropped and the new one is inserted at the head.
 */
static int gen_insert_fatal_info(int type, u64 time)
{
	struct fatal_info *fi;
	struct record_struct *rec;
	struct task_struct *t = current;
	bool gated;

	fi = kmalloc(sizeof(*fi), GFP_KERNEL);
	if (!fi)
		return -ENOMEM;

	fi->timestamp = sched_clock();
	fi->wait_time = time;
	fi->wait_type = type;
	fi->waiter_tid = t->pid;
	fi->waiter_pid = t->tgid;
	memcpy(fi->waiter_comm, t->comm, sizeof(fi->waiter_comm));
	fi->grp_type = GRP_VIP;
	if (test_task_vip(t)) {
		gated = true;
	} else {
		struct mz_task_struct *mts = mz_mts(t);

		if (mts && mts->lkinfo.vip_contrib) {
			fi->grp_type = GRP_VIP;
			gated = true;
		} else if (t->prio < 100) {
			fi->grp_type = GRP_RT;
			gated = true;
		} else {
			fi->grp_type = GRP_OT;
			gated = false;
		}
	}
	(void)gated;

	/* group_leader reload guarded by RCU (0x2ad4..0x2ae8) */
	rcu_read_lock();
	if (t->group_leader)
		fi->waiter_pid = t->group_leader->pid;
	rcu_read_unlock();

	fi->naddrs = stack_trace_save(fi->addr, fatal_stack_entries[type], 6);
	if (fi->naddrs <= 0) {
		kfree(fi);
		return -1;
	}

	rec = &fatal_record[type];
	spin_lock(&rec->fatal_lock);

	if (rec->list_cnt < 5) {
		__list_add(&fi->node, rec->fatal_head.prev, &rec->fatal_head);
		rec->list_cnt++;
		spin_unlock(&rec->fatal_lock);
		return 0;
	}

	/* list is full: drop the least-recent and head-insert the new one */
	{
		struct list_head *victim_node = rec->fatal_head.next;

		if (fatal_record_mode == 2 || victim_node == &rec->fatal_head ||
		    victim_node == NULL) {
			spin_unlock(&rec->fatal_lock);
			kfree(fi);
			return -1;
		}
		__list_add(&fi->node, &rec->fatal_head, victim_node);
		{
			struct fatal_info *victim =
				(struct fatal_info *)((char *)victim_node - 0x68);

			__list_del_entry(&victim->node);
			kfree(victim);
		}
	}
	spin_unlock(&rec->fatal_lock);
	return 0;
}

/*
 * clear_fatal_info — .text:0x2798
 * For each of the 7 records: spin_lock, walk and free every node
 * (container = node - 0x68), re-init the head, clear list_cnt, unlock.
 */
void clear_fatal_info(void)
{
	int i;

	for (i = 0; i < LOCK_TYPES; i++) {
		struct record_struct *rec = &fatal_record[i];
		struct list_head *p, *n;

		spin_lock(&rec->fatal_lock);
		list_for_each_safe(p, n, &rec->fatal_head) {
			struct fatal_info *fi =
				(struct fatal_info *)((char *)p - 0x68);

			list_del(p);
			kfree(fi);
		}
		INIT_LIST_HEAD(&rec->fatal_head);
		rec->list_cnt = 0;
		rec->fatal_min = NULL;
		spin_unlock(&rec->fatal_lock);
	}
}

/* ================= top-node hash ================= */

/*
 * gen_top_node — .text:0x3ca4
 * BTF proto: struct top_node *(int type, int grp_idx)
 * 0x3cc0: kmalloc_trace(caches+0x38, 0xa20, 0x78) -> sizeof(top_node)==120.
 * 0x3ce8: type >= 7 -> pr_err + naddrs=-1 + kfree + NULL.
 * 0x3cf4: stack_trace_save(n->addr, top_stack_entries[type], skip 0xa)
 * 0x3d14: stp w21(type),w20(grp_idx),[n,#0x70] and n->cnt = 1 at +0x68.
 */
/*
 * noinline is evidence-driven, not defensive: the ROM's symtab contains a
 * distinct gen_top_node at .text:0x3ca4 (180 bytes) AND both
 * handle_wait_stats (0x2974) and lk_acquired (0x420c) carry `bl 0x3ca4`.
 * With two call sites clang would keep it out of line on its own; the ROM
 * additionally emits it as a standalone FUNC, so pin it here as well to keep
 * the reconstructed symtab identical.
 */
static noinline struct top_node *gen_top_node(int type, int grp_idx)
{
	struct top_node *n;

	if (type > GRP_TYPES)
		return NULL;
	n = kmalloc(sizeof(*n), GFP_KERNEL);
	if (!n)
		return NULL;
	if (type >= LOCK_TYPES) {
		pr_err("mz_lock: [kern_lock_stat]:Can not handle unknown type!\n");
		n->naddrs = -1;
		kfree(n);
		return NULL;
	}
	n->naddrs = stack_trace_save(n->addr, top_stack_entries[type], 0xa);
	if (n->naddrs <= 0) {
		kfree(n);
		return NULL;
	}
	n->cnt = 1;
	n->type = type;
	n->grp_idx = grp_idx;
	return n;
}

/*
 * hash_insert_node — .text:0x3d58
 * BTF proto: int (struct top_node *n)
 *
 * 0x3d64: n + 0x10 must be non-NULL (i.e. n != NULL).
 * Bucket computation (0x3d6c..0x3de8): sum of n->addr[0..naddrs-1], then
 * `ubfx x11, x11, #3, #8` => (sum >> 3) & 0xff.
 * Lookup (0x3df4..0x3f30): walks tinfo.top_htlb[bucket]->first comparing
 *   ++0x10 (addr[0]) first, then addr[1..naddrs-1], then
 *   ++0x70 (type) and ++0x74 (grp_idx).
 * Exact match -> merge (o->cnt += n->cnt; kfree(n); return 0).
 * Insert (0x3f40..0x3ff4): per-group atomic counter at
 *   tinfo + (grp_idx<<2) + 0x800  == &tinfo.total_cnt[grp_idx];
 * if >= 100 -> kfree + the "Top node reach max limit" trace + return 0;
 * else hlist_add_head + atomic_inc and return 1.
 */
static int hash_insert_node(struct top_node *n)
{
	struct hlist_head *head;
	struct hlist_node *cur;
	unsigned long sum = 0;
	unsigned int bucket;
	int i;

	if (!n)
		return -1;
	for (i = 0; i < n->naddrs; i++)
		sum += n->addr[i];
	bucket = (sum >> 3) & 0xff;

	head = tinfo.top_htlb[bucket];
	if (!head)
		return -1;

	for (cur = head->first; cur; cur = cur->next) {
		struct top_node *o = container_of(cur, struct top_node, node);
		int j;

		if (o->naddrs != n->naddrs)
			continue;
		for (j = 0; j < n->naddrs; j++) {
			if (o->addr[j] != n->addr[j])
				break;
		}
		if (j != n->naddrs)
			continue;
		if (o->type != n->type || o->grp_idx != n->grp_idx)
			continue;
		o->cnt += n->cnt;
		kfree(n);
		return 0;
	}

	if (n->grp_idx < 0 || n->grp_idx > 3)
		return -1;
	if (atomic_read(&tinfo.total_cnt[n->grp_idx]) >= 100) {
		kfree(n);
		trace_printk("mz_lock: [kern_lock_stat]:Top node reach max limit, ignore it.\n");
		return 0;
	}
	hlist_add_head(&n->node, head);
	atomic_inc(&tinfo.total_cnt[n->grp_idx]);
	return 1;
}

/* ================= handle_wait_stats / lk_contended / lk_acquired ======== */

/*
 * handle_wait_stats — .text:0x286c
 * BTF proto: void (int type, u64 time)
 *
 * grp computation (0x2898..0x28f8) is identical to lk_acquired's:
 *   test_task_vip(current)                  -> GRP_VIP, gated=1
 *   else mts->lkinfo.vip_contrib             -> GRP_VIP, gated=1
 *   else current->prio < 100                 -> GRP_RT,  gated=1
 *   else                                     -> GRP_OT,  gated=0
 * Then ts = &stats_info[grp].per_type_stat[type] (stride 0xe0 = 224 and
 * 0x20 = 32), track_stat_update(grp,type,ts,time), then atomic_inc of
 * ts->level[2]? -- no: 0x2930 stadd w9,[x8] where x8 = ts + 0xc, i.e.
 * total_nr at +0xc, and 0x2944 stadd x20,[x8] with x8 = ts+0x10, i.e.
 * total_time at +0x10. Finally, when level == FATAL and gated, calls
 * gen_insert_fatal_info and on success gen_top_node+hash_insert_node.
 */
void handle_wait_stats(int type, u64 time)
{
	struct task_struct *t = current;
	struct track_stat *st;
	struct top_node *n;
	int grp, level;
	bool gated;

	if (test_task_vip(t)) {
		grp = GRP_VIP;
		gated = true;
	} else {
		struct mz_task_struct *mts = mz_mts(t);

		if (mts && mts->lkinfo.vip_contrib) {
			grp = GRP_VIP;
			gated = true;
		} else if (t->prio < 100) {
			grp = GRP_RT;
			gated = true;
		} else {
			grp = GRP_OT;
			gated = false;
		}
	}

	st = &stats_info[grp].per_type_stat[type];
	level = track_stat_update(grp, type, st, time);
	atomic_inc(&st->total_nr);
	atomic64_add(time, &st->total_time);
	if (level < 0)
		return;

	if (level == FATAL_THRES && gated) {
		if (gen_insert_fatal_info(type, time))
			pr_err("mz_lock: [kern_lock_stat]:Failed to generate&insert fatal info \n");
	}
	n = gen_top_node(type, grp);
	if (!n) {
		pr_err("mz_lock: [kern_lock_stat]:Failed to update top node \n");
		return;
	}
	if (hash_insert_node(n) < 0) {
		kfree(n);
		pr_err("mz_lock: [kern_lock_stat]:Failed to update top node \n");
	}
}

/*
 * lk_contended — .text:0x3ff8
 * Sets lkinfo.waittime_stamp (mts+0x68) = sched_clock() unless already set.
 * Two fixed trace strings:
 *   "kern_lock_stat : error start, but mts == NULL !\n"
 *   "kern_lock_stat : error start,times_stamp not 0,type = %d !\n"
 */
static void lk_contended(int type)
{
	struct mz_task_struct *mts = mz_mts(current);

	if (!mts) {
		trace_printk("kern_lock_stat : error start, but mts == NULL !\n");
		return;
	}
	if (mts->lkinfo.waittime_stamp) {
		trace_printk("kern_lock_stat : error start,times_stamp not 0,type = %d !\n",
			     type);
		return;
	}
	mts->lkinfo.waittime_stamp = sched_clock();
}

/*
 * lk_acquired — .text:0x407c
 * If mts has no stamp, and type < 7, logs
 *   "kern_lock_stat : error end,no start recorded, type = %s !\n" with the
 * lock-type name; if type >= 7 it takes the "erro end, but mts == NULL" path
 * instead (see the b.hs at 0x4120 and the trace at 0x40ec).
 * Otherwise: time = sched_clock() - stamp; stamp = 0; handle_wait_stats().
 */
static void lk_acquired(int type)
{
	struct mz_task_struct *mts = mz_mts(current);
	u64 time;

	if (!mts) {
		trace_printk("kern_lock_stat : erro end, but mts == NULL !\n");
		return;
	}
	if (!mts->lkinfo.waittime_stamp) {
		if (type >= LOCK_TYPES) {
			trace_printk("kern_lock_stat : erro end, but mts == NULL !\n");
			return;
		}
		trace_printk("kern_lock_stat : error end,no start recorded, type = %s !\n",
			     lock_type_str[type]);
		return;
	}
	time = sched_clock() - mts->lkinfo.waittime_stamp;
	mts->lkinfo.waittime_stamp = 0;

	/*
	 * The ROM does NOT tail-call handle_wait_stats here: it contains a
	 * second, independent copy of the whole accounting body (0x4194..0x4244
	 * of lk_acquired is instruction-for-instruction identical to
	 * 0x28fc..0x29fc of handle_wait_stats), which is what keeps
	 * track_stat_update / gen_insert_fatal_info / gen_top_node /
	 * hash_insert_node out of line in the ROM's symtab. Reproducing the
	 * second call site (not the sharing) is therefore the faithful choice.
	 */
	{
		struct track_stat *st;
		struct top_node *node;
		int grp, level;
		bool gated;

		if (test_task_vip(current)) {
			grp = GRP_VIP;
			gated = true;
		} else if (mts->lkinfo.vip_contrib) {
			grp = GRP_VIP;
			gated = true;
		} else if (current->prio < 100) {
			grp = GRP_RT;
			gated = true;
		} else {
			grp = GRP_OT;
			gated = false;
		}

		st = &stats_info[grp].per_type_stat[type];
		level = track_stat_update(grp, type, st, time);
		atomic_inc(&st->total_nr);
		atomic64_add(time, &st->total_time);
		if (level < 0)
			return;

		if (level == FATAL_THRES && gated) {
			if (gen_insert_fatal_info(type, time))
				pr_err("mz_lock: [kern_lock_stat]:Failed to generate&insert fatal info \n");
		}
		node = gen_top_node(type, grp);
		if (!node) {
			pr_err("mz_lock: [kern_lock_stat]:Failed to update top node \n");
			return;
		}
		if (hash_insert_node(node) < 0) {
			kfree(node);
			pr_err("mz_lock: [kern_lock_stat]:Failed to update top node \n");
		}
	}
}

/*
 * The engine's own copies of the plain lock hooks. .text:0x3628/0x3684
 * dereference mts->lkinfo.waittype (mts+0x78) unconditionally (latent NULL
 * deref in the vendor binary), take bit 0, and pass waittype+5 as the lock
 * type — i.e. the OSQ_MUTEX.. range.
 */
static void android_vh_futex_wait_start_handler(void *unused, unsigned int flags,
				     u32 bitset)
{
	struct mz_task_struct *mts = mz_mts(current);

	if (mts->lkinfo.waittype & 0x1)
		lk_contended(mts->lkinfo.waittype + 5);
}

static void android_vh_futex_wait_end_handler(void *unused, unsigned int flags, u32 bitset)
{
	struct mz_task_struct *mts = mz_mts(current);

	if (mts->lkinfo.waittype & 0x1)
		lk_acquired(mts->lkinfo.waittype + 5);
}

static void android_vh_mutex_wait_start_handler(void *unused, struct mutex *lock)
{
	lk_contended(MUTEX);
}

static void android_vh_mutex_wait_finish_handler(void *unused, struct mutex *lock)
{
	lk_acquired(MUTEX);
}

static void android_vh_rwsem_read_wait_start_handler(void *unused, struct rw_semaphore *sem)
{
	lk_contended(RWSEM_READ);
}

static void android_vh_rwsem_read_wait_finish_handler(void *unused, struct rw_semaphore *sem)
{
	lk_acquired(RWSEM_READ);
}

static void android_vh_rwsem_write_wait_start_handler(void *unused, struct rw_semaphore *sem)
{
	lk_contended(RWSEM_WRITE);
}

static void android_vh_rwsem_write_wait_finish_handler(void *unused, struct rw_semaphore *sem)
{
	lk_acquired(RWSEM_WRITE);
}

/* ================= print_time ================= */

/*
 * print_time — .text:0x44b8
 * BTF proto: void (u64 t, char *pbuf, int len)
 * snprintf size is the literal 0x40 at every call site (0x45a0, 0x45c8), not
 * the BTF `len` argument — the ROM passes 64 unconditionally and ignores
 * `len`. Reproduced exactly.
 */
static void print_time(u64 t, char *pbuf, int len)
{
	(void)len;
	if (!pbuf)
		return;
	if (t > 9999999999ULL)
		snprintf(pbuf, 0x40, "%lu.%lu%s",
			 (unsigned long)(t / 1000000000ULL),
			 (unsigned long)((t / 100000000ULL) % 10ULL), "s");
	else if (t >= 1000000ULL)
		snprintf(pbuf, 0x40, "%lu.%lu%s",
			 (unsigned long)(t / 1000000ULL),
			 (unsigned long)((t / 100000ULL) % 10ULL), "ms");
	else if (t >= 1000ULL)
		snprintf(pbuf, 0x40, "%lu.%lu%s",
			 (unsigned long)(t / 1000ULL),
			 (unsigned long)((t / 100ULL) % 10ULL), "us");
	else
		snprintf(pbuf, 0x40, "%lu%s", (unsigned long)t, "ns");
}

/* ================= procfs tables ================= */

static int per_lock_stats_show(struct seq_file *m, void *v);
static int lock_stats_rclear_show(struct seq_file *m, void *v);
static int fatal_stats_show(struct seq_file *m, void *v);
static ssize_t lock_thres_ctrl_write(struct file *f, const char __user *u,
				     size_t c, loff_t *p);
static int lock_thres_ctrl_show(struct seq_file *m, void *v);
static int top_stats_show(struct seq_file *m, void *v);
static ssize_t clear_all_read(struct file *f, char __user *u, size_t c,
			      loff_t *p);
static ssize_t clear_all_write(struct file *f, const char __user *u, size_t c,
			       loff_t *p);
static int compare_cnt(const void *a, const void *b);

static int per_lock_stats_open(struct inode *inode, struct file *file)
{
	return single_open(file, per_lock_stats_show, pde_data(inode));
}

/* .rodata:0x1a8 — open@+0x1b0, read@+0x1b8(seq_read), lseek@+0x1d0(seq_lseek), release@+0x1d8 */
static const struct proc_ops per_lock_stat_fops = {
	.proc_open = per_lock_stats_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static int lock_stats_rclear_open(struct inode *inode, struct file *file)
{
	return single_open(file, lock_stats_rclear_show, inode);
}

/* .rodata:0x208 */
static const struct proc_ops lock_stat_rclear_fops = {
	.proc_open = lock_stats_rclear_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static int fatal_stats_open(struct inode *inode, struct file *file)
{
	return single_open(file, fatal_stats_show, inode);
}

/* .rodata:0x268 */
static const struct proc_ops fatal_stat_fops = {
	.proc_open = fatal_stats_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static int lock_thres_ctrl_open(struct inode *inode, struct file *file)
{
	return single_open(file, lock_thres_ctrl_show, pde_data(inode));
}

/* .rodata:0x2c8 — includes a write slot at +0x2e8 (.text+0x4d58) */
static const struct proc_ops lock_thres_ctrl_fops = {
	.proc_open = lock_thres_ctrl_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
	.proc_write = lock_thres_ctrl_write,
};

static int top_stats_open(struct inode *inode, struct file *file)
{
	return single_open(file, top_stats_show, inode);
}

/* .rodata:0x328 */
static const struct proc_ops top_stat_fops = {
	.proc_open = top_stats_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

/*
 * .rodata:0x388, sizeof(struct proc_ops)==96, only TWO relocations:
 *   +0x398 -> .text+0x5a6c   table offset 0x10 = proc_read
 *   +0x3a8 -> .text+0x5b0c   table offset 0x20 = proc_write
 * and no seq_read/single_release. A plain proc_ops exposing read+write.
 */
static const struct proc_ops clear_all_fops = {
	.proc_read = clear_all_read,
	.proc_write = clear_all_write,
};

/* ================= per_lock_stats ================= */

/*
 * per_lock_stats_show — .text:0x42b8
 * m->private comes from pde_data(inode) at open time, i.e. &proc_type[idx].
 * Row format "%-12s%-12u%-12u%-12u%-12u%-12s%-12s\n" with
 * type/low/high/fatal/total_nr/total_time/exp_total_time; the two time
 * columns are print_time() outputs. Prints one row per group 0..2 and emits
 * "type" etc. as the header. Note the 0x1000 kmalloc and the `-ENOMEM`
 * / `-EINVAL` return paths.
 */
static int per_lock_stats_show(struct seq_file *m, void *v)
{
	int *slot = m->private;
	struct track_stat *st;
	char *buf;
	char lo[64], hi[64];
	int type, g, n, total;

	if (!slot)
		return -ENOENT;
	type = *slot;
	buf = kmalloc(0x1000, GFP_KERNEL);
	if (!buf)
		return -ENOMEM;

	n = snprintf(buf, 0x1000, "%-12s%-12s%-12s%-12s%-12s%-12s%-12s\n",
		     "type", "low", "high", "fatal", "total_nr", "total_time",
		     "exp_total_time");
	if (n < 0 || n >= 0x1000) {
		kfree(buf);
		return -EINVAL;
	}
	total = n;

	for (g = 0; g < 3; g++) {
		st = &stats_info[g].per_type_stat[type];
		print_time(atomic64_read(&st->total_time), lo, 64);
		print_time(atomic64_read(&st->exp_total_time), hi, 64);
		n = snprintf(buf + total, 0x1000 - total,
			     "%-12s%-12u%-12u%-12u%-12u%-12s%-12s\n",
			     group_str[g],
			     (unsigned int)atomic_read(&st->level[LOW_THRES]),
			     (unsigned int)atomic_read(&st->level[HIGH_THRES]),
			     (unsigned int)atomic_read(&st->level[FATAL_THRES]),
			     (unsigned int)atomic_read(&st->total_nr), lo, hi);
		if (n < 0 || n >= 0x1000 - total)
			goto overflow;
		total += n;
	}

	buf[total] = '\0';
	seq_printf(m, "%s\n", buf);
	kfree(buf);
	return 0;

overflow:
	kfree(buf);
	return -EINVAL;
}

/* ================= lock_stats_rclear ================= */

/*
 * lock_stats_rclear_show — .text:0x4610
 * kmalloc_large(0x3000). Copies the 0x75-byte format blurb
 * ("format:\n\tgroup-{lockType_x:[...]}\n\n") verbatim, then per group
 * "%s-{" (+0xed0) with group_str, then per type
 * "%s:[%lu,%lu,%lu,%lu,%lu,%lu]" (+0xda0) with "," separators (+0x1208),
 * then "}\n" (+0x90f). After building it ZEROES stats_info (0x540 bytes at
 * .bss+0x290, the loop at 0x4858..0x491c), then seq_printf("%s\n").
 * The 0x3000 bound is re-checked with `lsr w8,w21,#12 ; cmp #0x2` before the
 * final print.
 */
static int lock_stats_rclear_show(struct seq_file *m, void *v)
{
	char *buf;
	int cap = 0x3000, total = 0, g, t, n;

	buf = kmalloc(cap, GFP_KERNEL);
	if (!buf)
		return -ENOMEM;

	n = snprintf(buf, cap,
		     "format:\n\tgroup-{lockType_x:[low_count,high_count,fatal_count,\t\ttotal_nr, total_time, exp_total_time]}\n\n");
	if (n < 0 || n >= cap)
		goto overflow;
	total = n;

	for (g = 0; g < 3; g++) {
		n = snprintf(buf + total, cap - total, "%s-{", group_str[g]);
		if (n < 0 || n >= cap - total)
			goto overflow;
		total += n;

		for (t = 0; t < LOCK_TYPES; t++) {
			struct track_stat *st = &stats_info[g].per_type_stat[t];

			n = snprintf(buf + total, cap - total,
				     "%s:[%lu,%lu,%lu,%lu,%lu,%lu]",
				     t ? "," : "",
				     (unsigned long)atomic_read(&st->level[LOW_THRES]),
				     (unsigned long)atomic_read(&st->level[HIGH_THRES]),
				     (unsigned long)atomic_read(&st->level[FATAL_THRES]),
				     (unsigned long)atomic_read(&st->total_nr),
				     (unsigned long)atomic64_read(&st->total_time),
				     (unsigned long)atomic64_read(&st->exp_total_time));
			if (n < 0 || n >= cap - total)
				goto overflow;
			total += n;
		}
		n = snprintf(buf + total, cap - total, "}\n");
		if (n < 0 || n >= cap - total)
			goto overflow;
		total += n;
	}

	/* the read path clears every per-lock counter */
	memset(stats_info, 0, sizeof(stats_info));

	if (((unsigned int)total >> 12) > 2)
		goto overflow;
	buf[total] = '\0';
	seq_printf(m, "%s\n", buf);
	kfree(buf);
	return 0;

overflow:
	kfree(buf);
	return -EINVAL;
}

/* ================= fatal_stats ================= */

/*
 * fatal_stats_show — .text:0x49ac
 * kmalloc_trace(caches+0x68, GFP 0xcc0, 0x2000). A 0x29a stack buffer is
 * memset for sprint_symbol. Per type t:
 *   "%s-{\n" (lock_type_str[t])
 *   "\twait_ms\tType\ttid\tpid\tgroup\tComm\t\ttimeStamp\n"
 *   per node: "\t%d.%03d\t%s\t%ld\t%ld\t%s\t%s\t%lu\n\tCall trace:\n"
 *      with wait_ms = wait_time/1000000 and the milliseconds remainder
 *      computed by the 0x431bde83 / 0xd1b75d17 reciprocals;
 *      Type = kern_lock_type_str[wait_type], group = group_str[grp_type];
 *   then up to naddrs (capped at 6, traps at 6) frames:
 *      sprint_symbol(sym, addr[i]); the ROM compares the symbol against the
 *      lock-type name (strncmp with strlen-1) to pick between
 *      "\t     %s\n" (+0x656) and "\t     %s\n\n" (+0xf3).
 *   "}\n\n"
 * Finally "%s\n" to the seq_file.
 * wait_type > 7 or grp_type > 5 hits a trapping bounds check in the ROM; the
 * guards below mirror that.
 */
static int fatal_stats_show(struct seq_file *m, void *v)
{
	char *buf, sym[666];
	int cap = 0x2000, total = 0, t, n;

	buf = kmalloc(cap, GFP_KERNEL);
	if (!buf)
		return -ENOMEM;

	for (t = 0; t < LOCK_TYPES; t++) {
		struct record_struct *rec = &fatal_record[t];
		struct list_head *p;

		n = snprintf(buf + total, cap - total, "%s-{\n", lock_type_str[t]);
		if (n < 0 || n >= cap - total)
			goto overflow;
		total += n;

		spin_lock(&rec->fatal_lock);
		n = snprintf(buf + total, cap - total,
			     "\twait_ms\tType\ttid\tpid\tgroup\tComm\t\ttimeStamp\n");
		if (n < 0 || n >= cap - total)
			goto unlock_overflow;
		total += n;

		for (p = rec->fatal_head.next; p != &rec->fatal_head; p = p->next) {
			struct fatal_info *fi =
				(struct fatal_info *)((char *)p - 0x68);
			u64 us = fi->wait_time;
			int i;

			if (fi->wait_type > LOCK_TYPES || fi->grp_type > GRP_TYPES)
				break;
			n = snprintf(buf + total, cap - total,
				     "\t%d.%03d\t%s\t%ld\t%ld\t%s\t%s\t%lu\n\tCall trace:\n",
				     (int)(us / 1000000),
				     (int)((us / 1000) % 1000),
				     kern_lock_type_str[fi->wait_type],
				     (long)fi->waiter_tid, (long)fi->waiter_pid,
				     group_str[fi->grp_type], fi->waiter_comm,
				     (unsigned long)fi->timestamp);
			if (n < 0 || n >= cap - total)
				goto unlock_overflow;
			total += n;

			for (i = 0; i < fi->naddrs; i++) {
				const char *fmt;

				if (i >= 6)
					break;
				sprint_symbol(sym, fi->addr[i]);
				fmt = (strncmp(kern_lock_type_str[fi->wait_type],
					       sym,
					       strlen(kern_lock_type_str[fi->wait_type]) - 1) == 0 &&
				       i != (int)fi->naddrs - 1) ?
				      "\t     %s\n\n" : "\t     %s\n";
				n = snprintf(buf + total, cap - total, fmt, sym);
				if (n < 0 || n >= cap - total)
					goto unlock_overflow;
				total += n;
			}
		}
		n = snprintf(buf + total, cap - total, "}\n\n");
		if (n < 0 || n >= cap - total)
			goto unlock_overflow;
		total += n;
		spin_unlock(&rec->fatal_lock);
	}

	if ((unsigned int)total >> 13)
		goto overflow;
	buf[total] = '\0';
	seq_printf(m, "%s\n", buf);
	kfree(buf);
	return 0;

unlock_overflow:
	spin_unlock(&fatal_record[t].fatal_lock);
overflow:
	kfree(buf);
	return -EINVAL;
}

/* ================= lock_thres_ctrl ================= */

/*
 * lock_thres_ctrl_write — .text:0x4d58
 * Length guard: `sub x8,x2,#0x40 ; cmn x8,#0x32 ; b.ls invalid` accepts
 * count in (0x40, 0x40+0x33] = (64, 115]. Then copy_from_user of `count`
 * bytes into a 0x70-byte stack buffer and NUL-terminate at index 63 at most
 * (0x4ea0 `cmp x19,#0x3f ; b.hi trap`). sscanf "%9s %19s %9s %10d" into
 * 4 fields at sp+0x38/0x20/0x10/0xc.
 *
 * group:  the three 4-byte word compares at 0x4ed0/0x4ee0/0x4ef8 decode to
 *         "VIP\0", "OT \0" (+3 => "RT "), and ("OT " - 3 == "RT \0") so the
 *         accepted names are VIP / RT / OT and they map to 0 / 1 / 2.
 * lock:   8-byte compares decode to "mutex", "rwsem_read", "rwsem_write",
 *         "osq_mutex", "osq_rwsem_read", "osq_rwsem_write", "futex_art"?
 *         -- the last compare at 0x5004 is "futex_ar"+'t' i.e. "futex_art"
 *         and maps to 6. Full list decoded in RECOVERY-NOTES §7.4.
 * level:  "low"/"high"/"fatal" -> 0/1/2.
 * Store:  thres_array[group][type][level] = value * 1000.
 */
static ssize_t lock_thres_ctrl_write(struct file *file,
				     const char __user *ubuf, size_t count,
				     loff_t *ppos)
{
	char buf[112], gname[10], lname[20], lvl[10];
	int val = 0, grp, type, level;
	size_t n = count < 0x3f ? count : 0x3f;
	int ret;

	if (count <= 0x40 || count > 0x73)
		goto invalid;

	memset(buf, 0, sizeof(buf));
	if (copy_from_user(buf, ubuf, n))
		return -EFAULT;
	buf[n] = '\0';

	if (sscanf(buf, "%9s %19s %9s %10d", gname, lname, lvl, &val) != 4) {
		pr_err("mz_lock: [kern_lock_stat]:Failed to execute sscanf\n");
		return -EINVAL;
	}

	if (!strcmp(gname, "VIP"))
		grp = GRP_VIP;
	else if (!strcmp(gname, "RT"))
		grp = GRP_RT;
	else if (!strcmp(gname, "OT"))
		grp = GRP_OT;
	else {
		pr_err("mz_lock: [kern_lock_stat]:Invalid Group\n");
		return -EINVAL;
	}

	if (!strcmp(lname, "mutex"))
		type = MUTEX;
	else if (!strcmp(lname, "rwsem_read"))
		type = RWSEM_READ;
	else if (!strcmp(lname, "rwsem_write"))
		type = RWSEM_WRITE;
	else if (!strcmp(lname, "osq_mutex"))
		type = OSQ_MUTEX;
	else if (!strcmp(lname, "osq_rwsem_read"))
		type = OSQ_RWSEM_READ;
	else if (!strcmp(lname, "osq_rwsem_write"))
		type = OSQ_RWSEM_WRITE;
	else if (!strcmp(lname, "futex_art"))
		type = FUTEX_ART;
	else {
		pr_err("mz_lock: [kern_lock_stat]:Invalid lock name\n");
		return -EINVAL;
	}

	if (!strcmp(lvl, "low"))
		level = LOW_THRES;
	else if (!strcmp(lvl, "high"))
		level = HIGH_THRES;
	else if (!strcmp(lvl, "fatal"))
		level = FATAL_THRES;
	else {
		pr_err("mz_lock: [kern_lock_stat]:Invalid level name\n");
		return -EINVAL;
	}

	thres_array[grp][type][level] = (u32)(val * 1000);
	ret = n;

	return ret;

invalid:
	pr_err("mz_lock: [kern_lock_stat]:Invailid argument \n");
	return -EINVAL;
}

/*
 * lock_thres_ctrl_show — .text:0x51bc
 * kmalloc_trace(caches+0x60, 0xcc0, 0x1000). memcpy 0x181 bytes of the
 * usage banner (.rodata.str1.1+0x153), then sprintf "%-20s%-15s%-15s%-15s\n"
 * with "lock-type","low(us)","high(us)","fatal(us)" (0xdcb/0xe60/0xae7/
 * 0xcd3/0x503). Then for group 0 ("VIP"), 1 ("RT "), 2 ("OT "):
 *   "\n%s:\n" then 7 rows "%-20s%-15lu%-15lu%-15lu\n" where each threshold is
 *   divided by 1000 via 0x10624dd3 (>>38). Every sprintf is bounds-checked
 *   against 0x1000 before continuing.
 */
static int lock_thres_ctrl_show(struct seq_file *m, void *v)
{
	static const char *const usage =
		"/*************************************************/\n"
		"Set Usage: \n"
		"echo group lock_type level value > THIS_FILE \n"
		"Example: echo GRP_VIP spinlock low 100000 > ${THIS_FILE} \n"
		"\n"
		"Note:Please refer to the output below for the group name and lock name,\n"
		"which are case-sensitive and strictly follow the format, otherwise the setting will fail.\n"
		"/*************************************************/\n\n";
	char *buf;
	int cap = 0x1000, total, g, t, n;

	buf = kmalloc(cap, GFP_KERNEL);
	if (!buf)
		return -ENOMEM;

	memcpy(buf, usage, 0x181);
	total = 0x181;

	n = sprintf(buf + total, "%-20s%-15s%-15s%-15s\n", "lock-type",
		    "low(us)", "high(us)", "fatal(us)");
	if (n < 0 || n > 0xe7f) {
		kfree(buf);
		return -EINVAL;
	}
	total += n;

	for (g = 0; g < 3; g++) {
		n = sprintf(buf + total, "\n%s:\n", group_str[g]);
		if (n < 0 || n >= cap - total)
			goto overflow;
		total += n;

		for (t = 0; t < LOCK_TYPES; t++) {
			n = sprintf(buf + total, "%-20s%-15lu%-15lu%-15lu\n",
				    lock_type_str[t],
				    (unsigned long)(thres_array[g][t][LOW_THRES] / 1000),
				    (unsigned long)(thres_array[g][t][HIGH_THRES] / 1000),
				    (unsigned long)(thres_array[g][t][FATAL_THRES] / 1000));
			if (n < 0 || n >= cap - total)
				goto overflow;
			total += n;
		}
	}

	if (total > 0xfff)
		goto overflow;
	buf[total] = '\n';
	seq_printf(m, "%s\n", buf);
	kfree(buf);
	return 0;

overflow:
	kfree(buf);
	return -EINVAL;
}

/* ================= top_stats ================= */

/*
 * compare_cnt — .text:0x5a20
 * sort() comparator over `struct top_node *`. Reads p1->cnt (node+0x68) and
 * p2->cnt and returns p2-p1 (descending). Both are 32-bit loads.
 */
static int compare_cnt(const void *a, const void *b)
{
	const struct top_node *p1 = *(struct top_node *const *)a;
	const struct top_node *p2 = *(struct top_node *const *)b;

	if (!p1 || !p2) {
		pr_err("mz_lock: [kern_lock_stat]:p1 or p2 is NULL in compare_cnt \n");
		return 0;
	}
	return (int)p2->cnt - (int)p1->cnt;
}

/*
 * top_stats_show — .text:0x5520
 * memset(vector, 0, 0x960) and memset(trace_str, 0, 0x29a); kmalloc_large
 * 0x7800. Header "%-10s%-18s%-10s%s\n" group/locktype/counts/CallTrace.
 * Harvest: walk tinfo.top_htlb[0..255], for each hlist walk its nodes,
 * bucketing by grp_idx into vector[grp_idx][] until 100 per group; overflow
 * prints "top node is more than %d" with 100.
 * Then per group sort(vector[g], n, 8, compare_cnt, NULL) and print the top
 * 20 as "%-10s%-18s%-10d" + up to 10 frames choosing "%s" (+0x638) for the
 * last frame and "%s <- " (+0x131c) otherwise, with sprint_symbol into
 * trace_str. Finally "\ntotal hash node = %lu, %lu, %lu \n" from
 * tinfo.total_cnt[0..2] and "total use time in show operation = %lu \n".
 */
static int top_stats_show(struct seq_file *m, void *v)
{
	char *buf;
	int cap = 0x7800, total = 0, g, i, n, cnt[3];
	u64 t0;

	memset(vector, 0, sizeof(vector));
	memset(trace_str, 0, sizeof(trace_str));
	cnt[0] = cnt[1] = cnt[2] = 0;

	buf = kmalloc(cap, GFP_KERNEL);
	if (!buf)
		return -ENOMEM;

	n = snprintf(buf, cap, "%-10s%-18s%-10s%s\n", "group", "locktype",
		     "counts", "CallTrace");
	if (((unsigned int)n >> 11) > 0xe)
		goto overflow;
	total = n;
	t0 = sched_clock();

	for (i = 0; i < 256; i++) {
		struct hlist_node *hn;

		if (!tinfo.top_htlb[i])
			continue;
		for (hn = tinfo.top_htlb[i]->first; hn; hn = hn->next) {
			struct top_node *node =
				container_of(hn, struct top_node, node);
			int gi = node->grp_idx;

			if (gi < 0 || gi > 2)
				continue;
			if (cnt[gi] >= 100) {
				pr_err("mz_lock: [kern_lock_stat]:top node is more than %d \n",
				       100);
				continue;
			}
			vector[gi][cnt[gi]++] = node;
		}
	}

	for (g = 0; g < 3; g++) {
		if (cnt[g] < 0)
			cnt[g] = 0;
		sort(vector[g], cnt[g], sizeof(struct top_node *), compare_cnt,
		     NULL);

		for (i = 0; i < cnt[g] && i < 20; i++) {
			struct top_node *node = vector[g][i];
			int j;

			if (!node)
				break;
			n = snprintf(buf + total, cap - total,
				     "%-10s%-18s%-10d", group_str[g],
				     node->type >= 0 && node->type <= 6 ?
					lock_type_str[node->type] : "unknown",
				     (int)node->cnt);
			if (n < 0 || n >= cap - total)
				goto overflow;
			total += n;

			for (j = 0; j < node->naddrs; j++) {
				if (j >= 0xa)
					break;
				sprint_symbol(trace_str, node->addr[j]);
				n = snprintf(buf + total, cap - total,
					     j == node->naddrs - 1 ? "%s" : "%s <- ",
					     trace_str);
				if (n < 0 || n >= cap - total)
					goto overflow;
				total += n;
			}
		}
	}

	n = snprintf(buf + total, cap - total,
		     "\ntotal hash node = %lu, %lu, %lu \n",
		     (unsigned long)atomic_read(&tinfo.total_cnt[0]),
		     (unsigned long)atomic_read(&tinfo.total_cnt[1]),
		     (unsigned long)atomic_read(&tinfo.total_cnt[2]));
	if (n < 0 || n >= cap - total)
		goto overflow;
	total += n;

	n = snprintf(buf + total, cap - total,
		     "total use time in show operation = %lu \n",
		     (unsigned long)(sched_clock() - t0));
	if (n < 0 || n >= cap - total)
		goto overflow;
	total += n;

	if (((unsigned int)total >> 11) > 0xe)
		goto overflow;
	buf[total] = '\0';
	seq_printf(m, "%s\n", buf);
	kfree(buf);
	return 0;

overflow:
	kfree(buf);
	return -EINVAL;
}

/* ================= clear_all ================= */

/*
 * clear_all_info — .text:0x2d30
 * zero stats_info; drain the 7 fatal lists INLINE (clear_fatal_info is not
 * called); drain all 256 top
 * buckets (kfree each node, then zero the bucket's first pointer); then
 * tinfo.total_cnt[0..2] = 0.
 */
void clear_all_info(void)
{
	int b, t;

	/*
	 * The ROM zeroes stats_info with six passes of exactly 42 stores each
	 * (0x2d4c..0x2e0c): per struct track_stat that is
	 *   level[0..2] u32 x3, total_nr u32, total_time u64, exp_total_time u64
	 *   => `str w` at +0x00/+0x04/+0x08/+0x0c, `str x` at +0x10/+0x18,
	 * i.e. 32 bytes = one track_stat, seven per struct lock_stats, six
	 * lock_stats. Written as explicit atomic_set/atomic64_set field zeroing
	 * so the store pattern and widths match the ROM exactly (a flat memset
	 * would be folded into a single call and lose that shape).
	 */
	{
		int g2, t2, l2;

		for (g2 = 0; g2 < GRP_TYPES; g2++) {
			for (t2 = 0; t2 < LOCK_TYPES; t2++) {
				struct track_stat *ts2 =
					&stats_info[g2].per_type_stat[t2];

				for (l2 = 0; l2 < MAX_THRES; l2++)
					atomic_set(&ts2->level[l2], 0);
				atomic_set(&ts2->total_nr, 0);
				atomic64_set(&ts2->total_time, 0);
				atomic64_set(&ts2->exp_total_time, 0);
			}
		}
	}
	/*
	 * The ROM does NOT call clear_fatal_info() here: 0x2e10..0x2ea8 is the
	 * drain loop written out inline (lock -> walk -> list_del -> kfree ->
	 * INIT_LIST_HEAD -> list_cnt=0 -> fatal_min=NULL -> unlock, for each of
	 * the 7 records). The separate clear_fatal_info() at .text:0x2798 has no
	 * relocation to it from anywhere, confirming the duplication. Reproduce
	 * the inline copy.
	 */
	for (t = 0; t < LOCK_TYPES; t++) {
		struct record_struct *rec = &fatal_record[t];
		struct list_head *p, *n;

		spin_lock(&rec->fatal_lock);
		list_for_each_safe(p, n, &rec->fatal_head) {
			struct fatal_info *fi =
				(struct fatal_info *)((char *)p - 0x68);

			list_del(p);
			kfree(fi);
		}
		INIT_LIST_HEAD(&rec->fatal_head);
		rec->list_cnt = 0;
		rec->fatal_min = NULL;
		spin_unlock(&rec->fatal_lock);
	}

	for (b = 0; b < 256; b++) {
		struct hlist_node *hn, *next;

		if (!tinfo.top_htlb[b])
			continue;
		for (hn = tinfo.top_htlb[b]->first; hn; hn = next) {
			struct top_node *node =
				container_of(hn, struct top_node, node);

			next = hn->next;
			kfree(node);
		}
		tinfo.top_htlb[b]->first = NULL;
	}

	atomic_set(&tinfo.total_cnt[0], 0);
	atomic_set(&tinfo.total_cnt[1], 0);
	atomic_set(&tinfo.total_cnt[2], 0);
}

/*
 * clear_all_read — .text:0x5a6c
 * clear_all_info() then simple_read_from_buffer("cleared\n", 8).
 */
static ssize_t clear_all_read(struct file *file, char __user *ubuf,
			      size_t count, loff_t *ppos)
{
	{
		/*
		 * ROM 0x5a9c..0x5ad4: zero three sub-word stack slots, call
		 * clear_all_info(), then form the 8-byte string on the stack:
		 * `ldr x8,[str1.1+0x11af]` ("cleared\n") + `strb wzr,[sp,#0x10]`
		 * and pass sp+0x8. i.e. a local `char buf[8] = "cleared\n";`
		 * whose address (not a .rodata pointer) reaches
		 * simple_read_from_buffer. That is why the ROM relocates
		 * .rodata.str1.1+0x11af with an LDST64 instead of an ADR.
		 */
		char buf[8] = "cleared\n";

		clear_all_info();
		return simple_read_from_buffer(ubuf, count, ppos, buf, 8);
	}
}

/* clear_all_write — .text:0x5b0c: clear_all_info() and return count. */
static ssize_t clear_all_write(struct file *file, const char __user *ubuf,
			       size_t count, loff_t *ppos)
{
	clear_all_info();
	return count;
}

/* ================= remove_stats_procs ================= */

/*
 * remove_stats_procs — .text:0x37b4
 * Removes, in this order, from d_lock_monitor: lock_count_clear, fatal_info,
 * thres_time_ctrl, top_info, clear_all, mutex, rwsem_read, rwsem_write,
 * osq_mutex, osq_rwsem_read, osq_rwsem_write, futex_art, lock_count_dir;
 * then lock_monitor from d_mz_locking.
 */
static void remove_stats_procs(void)
{
	static const char *const procs[] = {
		"lock_count_clear", "fatal_info", "thres_time_ctrl", "top_info",
		"clear_all", "mutex", "rwsem_read", "rwsem_write", "osq_mutex",
		"osq_rwsem_read", "osq_rwsem_write", "futex_art",
		"lock_count_dir",
	};
	int i;

	for (i = 0; i < ARRAY_SIZE(procs); i++)
		remove_proc_entry(procs[i], d_lock_monitor);
	remove_proc_entry("lock_monitor", d_mz_locking);
}

/* ================= kern_lstat_init / exit ================= */

/*
 * kern_lstat_init — .text:0x2f54
 * 1. Registers 8 tracepoints in this order: futex_wait_start(0x3628),
 *    futex_wait_end(0x3684), mutex_wait_start(0x36e0), mutex_wait_finish
 *    (0x3704), rwsem_read_wait_start(0x3728), rwsem_read_wait_finish(0x374c),
 *    rwsem_write_wait_start(0x3770), rwsem_write_wait_finish(0x3794).
 *    Each failure prints "Failed to#func_name" and unwinds in reverse.
 * 2. Initialises the 7 fatal_record lists and locks (0x304c..0x30c4).
 * 3. proc_mkdir("lock_monitor"), proc_mkdir("lock_count_dir").
 * 4. proc_create_data x7 with the lock names and &proc_type[i].
 * 5. proc_create lock_count_clear / fatal_info / thres_time_ctrl / top_info
 *    / clear_all.
 * 6. kmalloc_trace(caches+0x58, 0xcc0, 0x800) -> tinfo.top_hash_pool; then
 *    0x800/8 = 256 buckets threaded through it (0x3310..0x3338).
 * On any proc failure it unwinds through remove_stats_procs and returns
 * -ENOENT (0x347c sets w19 = -0xc only for the tracepoint path).
 */
int kern_lstat_init(void)
{
	static const struct {
		struct tracepoint *tp;
		void *probe;
	} hooks[] = {
		{ &__tracepoint_android_vh_futex_wait_start, (void *)android_vh_futex_wait_start_handler },
		{ &__tracepoint_android_vh_futex_wait_end,   (void *)android_vh_futex_wait_end_handler },
		{ &__tracepoint_android_vh_mutex_wait_start, (void *)android_vh_mutex_wait_start_handler },
		{ &__tracepoint_android_vh_mutex_wait_finish,(void *)android_vh_mutex_wait_finish_handler },
		{ &__tracepoint_android_vh_rwsem_read_wait_start,  (void *)android_vh_rwsem_read_wait_start_handler },
		{ &__tracepoint_android_vh_rwsem_read_wait_finish, (void *)android_vh_rwsem_read_wait_finish_handler },
		{ &__tracepoint_android_vh_rwsem_write_wait_start, (void *)android_vh_rwsem_write_wait_start_handler },
		{ &__tracepoint_android_vh_rwsem_write_wait_finish,(void *)android_vh_rwsem_write_wait_finish_handler },
	};
	static const char *const names[LOCK_TYPES] = {
		"mutex", "rwsem_read", "rwsem_write", "osq_mutex",
		"osq_rwsem_read", "osq_rwsem_write", "futex_art",
	};
	int i, ret, done = 0;
	char *pool;

	for (i = 0; i < ARRAY_SIZE(hooks); i++) {
		ret = tracepoint_probe_register(hooks[i].tp, hooks[i].probe,
						NULL);
		if (ret) {
			pr_err("mz_lock: [kern_lock_stat]:Failed to#func_name \n");
			for (done = i - 1; done >= 0; done--)
				tracepoint_probe_unregister(hooks[done].tp,
							    hooks[done].probe,
							    NULL);
			return ret;
		}
	}

	for (i = 0; i < LOCK_TYPES; i++) {
		INIT_LIST_HEAD(&fatal_record[i].fatal_head);
		fatal_record[i].fatal_min = NULL;
		fatal_record[i].list_cnt = 0;
		spin_lock_init(&fatal_record[i].fatal_lock);
	}

	if (!d_mz_locking)
		return -ENOENT;

	d_lock_monitor = proc_mkdir("lock_monitor", d_mz_locking);
	if (!d_lock_monitor)
		goto fail;

	d_lock_stats = proc_mkdir("lock_count_dir", d_lock_monitor);
	if (!d_lock_stats)
		goto fail;

	for (i = 0; i < LOCK_TYPES; i++) {
		proc_type[i] = i;
		if (!proc_create_data(names[i], 0666, d_lock_stats,
				      &per_lock_stat_fops, &proc_type[i]))
			goto fail;
	}

	if (!proc_create("lock_count_clear", 0666, d_lock_monitor,
			 &lock_stat_rclear_fops))
		goto fail;
	if (!proc_create("fatal_info", 0666, d_lock_monitor, &fatal_stat_fops))
		goto fail;
	if (!proc_create("thres_time_ctrl", 0666, d_lock_monitor,
			 &lock_thres_ctrl_fops))
		goto fail;
	if (!proc_create("top_info", 0666, d_lock_monitor, &top_stat_fops))
		goto fail;
	if (!proc_create("clear_all", 0666, d_lock_monitor, &clear_all_fops))
		goto fail;

	pool = kmalloc(0x800, GFP_KERNEL);
	tinfo.top_hash_pool = pool;
	if (!pool)
		goto fail;

	for (i = 0; i < 256; i++)
		tinfo.top_htlb[i] = (struct hlist_head *)(pool + i * 8);

	return 0;

fail:
	remove_stats_procs();
	return -ENOENT;
}

/*
 * kern_lstat_exit — .text:0x38c0
 * Unregister the 8 engine tracepoints (same order), remove_stats_procs(),
 * then free every fatal_info in each of the 7 lists without taking the
 * locks (the ROM does not lock here), then free every top node in all 256
 * buckets, then kfree(tinfo.top_hash_pool).
 */
void kern_lstat_exit(void)
{
	static const struct {
		struct tracepoint *tp;
		void *probe;
	} hooks[] = {
		{ &__tracepoint_android_vh_futex_wait_start, (void *)android_vh_futex_wait_start_handler },
		{ &__tracepoint_android_vh_futex_wait_end,   (void *)android_vh_futex_wait_end_handler },
		{ &__tracepoint_android_vh_mutex_wait_start, (void *)android_vh_mutex_wait_start_handler },
		{ &__tracepoint_android_vh_mutex_wait_finish,(void *)android_vh_mutex_wait_finish_handler },
		{ &__tracepoint_android_vh_rwsem_read_wait_start,  (void *)android_vh_rwsem_read_wait_start_handler },
		{ &__tracepoint_android_vh_rwsem_read_wait_finish, (void *)android_vh_rwsem_read_wait_finish_handler },
		{ &__tracepoint_android_vh_rwsem_write_wait_start, (void *)android_vh_rwsem_write_wait_start_handler },
		{ &__tracepoint_android_vh_rwsem_write_wait_finish,(void *)android_vh_rwsem_write_wait_finish_handler },
	};
	int i, b;

	for (i = 0; i < ARRAY_SIZE(hooks); i++)
		tracepoint_probe_unregister(hooks[i].tp, hooks[i].probe, NULL);

	remove_stats_procs();

	for (i = 0; i < LOCK_TYPES; i++) {
		struct list_head *head = &fatal_record[i].fatal_head;

		while (head->next != head) {
			struct list_head *n = head->next;
			struct fatal_info *fi =
				(struct fatal_info *)((char *)n - 0x68);

			head->next = n->next;
			n->next->prev = head;
			kfree(fi);
		}
	}

	for (b = 0; b < 256; b++) {
		struct hlist_node *hn, *next;

		if (!tinfo.top_htlb[b])
			continue;
		for (hn = tinfo.top_htlb[b]->first; hn; hn = next) {
			struct top_node *node =
				container_of(hn, struct top_node, node);

			next = hn->next;
			kfree(node);
		}
	}

	kfree(tinfo.top_hash_pool);
	tinfo.top_hash_pool = NULL;
}