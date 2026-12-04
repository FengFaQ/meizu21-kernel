// SPDX-License-Identifier: GPL-2.0
/*
 * mz_locking_opt_futex.c — TU-B of vendor_dlkm/mz_locking_opt.ko.
 *
 * Why this is a separate translation unit (hard evidence, not a guess):
 *   .rela.text holds a SECTION-RELATIVE (no symbol) ADR_PREL_PG_HI21 at
 *   offset 0x178c whose addend is 0x1ab4 — the address of the *static*
 *   function android_vh_futex_wait_start_handler. register_futex_vendor_hooks
 *   lives at 0x1760, so both are in one object file. The other copy of that
 *   same static name at 0x3628 is referenced section-relatively from
 *   kern_lstat_init (0x2f74), which is in TU-A. Two object files each define a
 *   static function with this name => this TU is distinct from TU-A.
 *
 * Everything here reaches the engine only through the GLOBAL symbols
 * lk_contended / lk_acquired / is_futex_feature_enabled / clear_all_info,
 * which is exactly what the ROM's relocations show (named CALL26 targets).
 *
 * Every offset below is the displacement actually used by the ROM; the
 * container layouts are from the module's own BTF plus the base vmlinux BTF.
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/sched.h>
#include <linux/sched/clock.h>
#include <linux/sched/task.h>
#include <linux/spinlock.h>
#include <linux/atomic.h>
#include <linux/ktime.h>
#include <linux/jiffies.h>
#include <linux/string.h>
#include <linux/tracepoint.h>
#include <linux/rcupdate.h>
#include <linux/uaccess.h>
#include <linux/thread_info.h>
#include <linux/pid.h>
#include <linux/plist.h>
#include <linux/futex.h>

#include <trace/hooks/dtask.h>
#include <trace/hooks/futex.h>

#include "mz_locking_opt.h"
#include "mz_locking_opt_vip.h"

extern unsigned long global_lock_opt_enabled;
extern unsigned int global_lock_opt_debug;

/*
 * The fourteen futex lifetime counters (.bss:0x18..0x88, 8 bytes each).
 * They are updated with LSE `stadd` / LL-SC pairs guarded by the
 * cpu_hwcaps ARM64_HAS_LSE_ATOMICS bit (0x1d) that the ROM tests at
 * 1bb0/1c80/1f40/1f60/1f80/26d4/274c, i.e. atomic_long_t, and read with a
 * plain ldr (atomic_long_read == READ_ONCE on arm64). Zeroed by
 * futex_stat_write with a plain `str xzr`.
 */
atomic_long_t futex_inherit_set_times;
atomic_long_t futex_inherit_unset_times;
atomic_long_t futex_inherit_useless_times;
atomic_long_t futex_low_count;
atomic_long_t futex_high_count;
atomic_long_t futex_all_wait_counts;
atomic_long_t futex_vip_wait_counts;
atomic_long_t futex_vip_insert_counts;
atomic_long_t futex_vip_wait_total_us;
atomic_long_t futex_vip_wait_max_us;
atomic_long_t futex_vip_wait_longer_than_100ms_counts;
atomic_long_t futex_vip_wait_longer_than_200ms_counts;
atomic_long_t futex_vip_insert_save_total_us;
atomic_long_t futex_vip_insert_save_max_us;

/*
 * .data:0x0..0x40, 9 pointers, GLOBAL, size 72 — the lock_type_str ladder.
 * Index 8 is the out-of-range bucket ("unknown"); the two systrace helpers
 * clamp with `cmp w2,#8 ; csel` exactly as an 8-limit array read does.
 */
const char *const lock_type_str[9] = {
	"other", "mutex", "rwsem", "cond", "sem", "barrier", "guard",
	"thread", "unknown",
};

/*
 * mz_mts — the ROM inlines this everywhere:
 *   if (!t) goto null; if (!t->pid) goto null;
 *   p = t->android_oem_data1;           (task_struct+0xdd8)
 *   if (IS_ERR_OR_NULL(p)) p = NULL;
 * The IS_ERR_OR_NULL test is the `cmn x8,#0x1000 ; ccmp x8,#0 ;
 * csel x,zr,x,eq` idiom at 1890/1b28/3650.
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

/*
 * struct futex_q is private to kernel/futex/futex.h and therefore invisible
 * to modules. The kernel links waiters into hb->chain through
 * &q->list.node_list, and the base BTF gives
 *   plist_node list @0x00 (prio 0, prio_list 8, node_list 0x18)
 *   task_struct *task @0x28
 *   spinlock_t  *lock_ptr @0x30
 *   union futex_key key @0x38
 * so from a node_list pointer the ROM's displacements are
 *   task      = node + 0x10   (q + 0x28)
 *   key       = node + 0x20   (q + 0x38)
 *   prio      = node - 0x18   (q + 0x00)
 * and from a plist_node pointer they are +0x28 / +0x38 / +0x00. Both forms
 * appear verbatim in the ROM (2050/2060/2070 and 14bc/14cc/14e0/14ec).
 */
#define MZ_FQ_TASK_FROM_NODE(n) (*(struct task_struct **)((char *)(n) + 0x10))
#define MZ_FQ_KEY_FROM_NODE(n)  ((union futex_key *)((char *)(n) + 0x20))
#define MZ_FQ_PRIO_FROM_NODE(n) (*(int *)((char *)(n) - 0x18))
#define MZ_FQ_KEY_FROM_Q(q)     ((union futex_key *)((char *)(q) + 0x38))

/* include/linux/plist.h: futex_match(), but that header is kernel-private */
static inline int mz_futex_match(union futex_key *k1, union futex_key *k2)
{
	return (k1 && k2 &&
		(k1->both.word == k2->both.word) &&
		(k1->both.ptr == k2->both.ptr) &&
		(k1->both.offset == k2->both.offset));
}

/* ================= systrace ================= */

/*
 * tracing_mark_write — .text:0x1334
 * __trace_puts(ip = itself, s, strlen(s)). The `ip` argument is the
 * section-relative ADR at 0x1350 whose addend is 0x1334 — the compiler's
 * __builtin_return_address(0) for printk, i.e. _THIS_IP_.
 */
static void tracing_mark_write(const char *s)
{
	__trace_puts(_THIS_IP_, s, strlen(s));
}

/*
 * futex_current_systrace_start — .text:0x1280, GLOBAL, 180 bytes
 * snprintf(buf, 128, is_vip ? "B|%d|vip_futex_wait_%s %d\n"
 *                           : "B|%d|normal_futex_wait_%s %d\n",
 *          current->tgid, lock_type_str[min(lock_type, 8)], holder_pid),
 * then tracing_mark_write(buf). The clamp is
 *   cmp w2,#8 ; csel w10,w2,w10,lo   (0x129c/0x12a0)
 */
void futex_current_systrace_start(bool is_vip, unsigned int holder_pid,
				  unsigned int lock_type)
{
	char buf[128];
	unsigned int lt = lock_type < LOCK_MAX ? lock_type : LOCK_MAX;

	snprintf(buf, sizeof(buf),
		 is_vip ? "B|%d|vip_futex_wait_%s %d\n"
			: "B|%d|normal_futex_wait_%s %d\n",
		 current->tgid, lock_type_str[lt], holder_pid);
	tracing_mark_write(buf);
}

/*
 * futex_current_systrace_end — .text:0x1374, GLOBAL, 136 bytes
 * snprintf(buf, 128, "E|%d\n", current->tgid) then tracing_mark_write().
 * The BTF proto is (bool, unsigned int, unsigned int) but the body never
 * reads the three parameters, so they are unused.
 */
void futex_current_systrace_end(bool is_vip, unsigned int holder_pid,
				unsigned int lock_type)
{
	char buf[128];

	(void)is_vip;
	(void)holder_pid;
	(void)lock_type;

	snprintf(buf, sizeof(buf), "E|%d\n", current->tgid);
	tracing_mark_write(buf);
}

/* ================= refcount helpers ================= */

/*
 * set_holder — .text:0x2588, 252 bytes
 * BTF proto: bool (struct task_struct *waiter, struct task_struct *holder)
 *
 * x0 = waiter (gets the holder recorded), x1 = holder (the reference is
 * transferred). Debug line (slot __trace_printk_fmt+0xf0):
 *   "current(%-12s pid=%d tgid=%d) holder_pid=%lu holder->tgid=%d holder=%x\n"
 *   with current->comm/pid/tgid, then holder->pid, holder->tgid, holder.
 *
 * Accept path (0x25dc..0x2610): waiter && waiter->tgid == holder->tgid &&
 * holder->pid && holder->mts valid  ->  waiter->mts->lkinfo.holder = holder,
 * return true.  Otherwise drop the caller's reference (refcount_dec_and_test
 * at 0x2614/0x263c, __put_task_struct when it hit 1, refcount_warn_saturate
 * on <= 0) and return false.
 */
static bool set_holder(struct task_struct *waiter, struct task_struct *holder)
{
	struct mz_task_struct *mts;

	if (global_lock_opt_debug & 0x1)
		trace_printk("current(%-12s pid=%d tgid=%d) holder_pid=%lu holder->tgid=%d holder=%x\n",
			     current->comm, current->pid, current->tgid,
			     (unsigned long)holder->pid, holder->tgid,
			     (unsigned int)(unsigned long)holder);

	if (waiter && holder && waiter->tgid == holder->tgid &&
	    holder->pid && (mts = mz_mts(holder)) != NULL) {
		mts->lkinfo.holder = holder;
		return true;
	}

	if (refcount_dec_and_test(&holder->usage))
		__put_task_struct(holder);
	return false;
}

/* ================= boost / inherit refs ================= */

/*
 * futex_set_inherit_vip_refs — .text:0x23ac, 476 bytes
 * BTF proto: int (struct task_struct *holder, void *p)
 *
 * Order (0x23c0..0x23fc): if (!p) return 0; if (!test_set_inherit_vip(p))
 * return 0; state = get_vip_state_type(holder); if (!holder->pid) return 0;
 * mts = holder->mts; if (IS_ERR_OR_NULL(mts)) return 0.
 *
 * Then by state:
 *   VIP_STATE_INHERIT (3) -> 0x24b8: set_inherit_vip(holder,
 *        INHERIT_VIP_FUTEX, mts->vip_depth (mts+0x30),
 *        mts->vip_state (mts+0x40)); futex_inherit_set_times++;
 *        debug slot +0xc0 "INHERIT_INC-..."; return 2.
 *   VIP_STATE_NONE (1)    -> 0x2410: identical call and counter, debug
 *        slot +0xb0 "INHERIT_SET-..."; return 1.
 *   anything else         -> return 0.
 * Note the 4th argument is mts->vip_state (mts+0x40), not is_static_vip:
 * the ROM loads `ldr w3,[x9,#0x40]` at 0x2418 and 0x24c0.
 */
static int futex_set_inherit_vip_refs(struct task_struct *holder, void *p)
{
	struct mz_task_struct *mts;
	int state;

	if (!p)
		return 0;
	if (!test_set_inherit_vip(p))
		return 0;

	state = get_vip_state_type(holder);
	if (!holder->pid)
		return 0;
	mts = mz_mts(holder);
	if (!mts)
		return 0;

	if (state == VIP_STATE_INHERIT) {
		set_inherit_vip(holder, INHERIT_VIP_FUTEX, mts->vip_depth,
				mts->vip_state);
		atomic_long_inc(&futex_inherit_set_times);
		if (global_lock_opt_debug & 0x1)
			trace_printk("INHERIT_INC-holder(%-12s pid=%d tgid=%d inherit_vip=%llx) p=(%-12s pid=%d tgid=%d)\n",
				     holder->comm, holder->pid, holder->tgid,
				     (unsigned long long)atomic64_read(&mts->inherit_vip),
				     ((struct task_struct *)p)->comm,
				     ((struct task_struct *)p)->pid,
				     ((struct task_struct *)p)->tgid);
		return 2;
	}

	if (state == VIP_STATE_NONE) {
		set_inherit_vip(holder, INHERIT_VIP_FUTEX, mts->vip_depth,
				mts->vip_state);
		atomic_long_inc(&futex_inherit_set_times);
		if (global_lock_opt_debug & 0x1)
			trace_printk("INHERIT_SET-holder(%-12s pid=%d tgid=%d inherit_vip=%llx) p=(%-12s pid=%d tgid=%d)\n",
				     holder->comm, holder->pid, holder->tgid,
				     (unsigned long long)atomic64_read(&mts->inherit_vip),
				     ((struct task_struct *)p)->comm,
				     ((struct task_struct *)p)->pid,
				     ((struct task_struct *)p)->tgid);
		return 1;
	}

	return 0;
}

/*
 * futex_unset_inherit_vip_refs — .text:0x2684, 232 bytes
 * BTF proto: void (struct task_struct *p, int value, int path)
 *
 * did = test_inherit_vip(p, INHERIT_VIP_FUTEX); if (did)
 *      unset_inherit_vip_value(p, INHERIT_VIP_FUTEX, value);
 * futex_inherit_unset_times -= value;      (ldxr/stxr sub, 0x274c..0x2764)
 * debug slot +0x110 "INHERIT_CLEAR-holder(...inherit_vip=%llx) clear=%d
 * path=%d\n" with clear = did and path = the caller's path.
 */
static void futex_unset_inherit_vip_refs(struct task_struct *p, int value, int path)
{
	struct mz_task_struct *mts;
	bool did;

	if (test_inherit_vip(p, INHERIT_VIP_FUTEX)) {
		unset_inherit_vip_value(p, INHERIT_VIP_FUTEX, value);
		did = true;
	} else {
		did = false;
	}

	atomic_long_sub(value, &futex_inherit_unset_times);

	if (global_lock_opt_debug & 0x1) {
		mts = mz_mts(p);
		trace_printk("INHERIT_CLEAR-holder(%-12s pid=%d tgid=%d inherit_vip=%llx) clear=%d path=%d\n",
			     p->comm, p->pid, p->tgid,
			     mts ? (unsigned long long)atomic64_read(&mts->inherit_vip) : 0ULL,
			     did, path);
	}
}

/*
 * boost_holder — .text:0x1644, 280 bytes
 * BTF proto: int (struct task_struct *holder, struct task_struct *waiter)
 *
 * x0 = holder, x1 = waiter. Guards (0x1658..0x1684): waiter && waiter->pid
 * && waiter->mts valid && is_futex_feature_enabled().
 * Debug slot +0x90 "futex holder comm=%-12s pid=%d tgid=%d vip_state=%d\n"
 * printed with the HOLDER's comm/pid/tgid and holder->mts->vip_state
 * (mts+0x40, 0x16c8) — before the inherit attempt. Then
 * futex_set_inherit_vip_refs(holder, waiter); if that returns 0 -> return 0,
 * else waiter->mts->lkinfo.vip_contrib = true (0x16f0 strb into +0x7c) and
 * the very same format string is printed again (slots +0xa0/+0xa8 are both
 * bound to .rodata.str1.1+0x43e, so the ROM has the identical trace_printk
 * twice); return 1.
 */
static int boost_holder(struct task_struct *holder, struct task_struct *waiter)
{
	struct mz_task_struct *wmts, *hmts;
	int ret;

	if (!waiter || !waiter->pid)
		return 0;
	wmts = mz_mts(waiter);
	if (!wmts)
		return 0;
	if (!is_futex_feature_enabled())
		return 0;

	hmts = mz_mts(holder);
	if (global_lock_opt_debug & 0x1)
		trace_printk("futex holder comm=%-12s pid=%d tgid=%d vip_state=%d\n",
			     holder->comm, holder->pid, holder->tgid,
			     hmts ? hmts->vip_state : 0);

	ret = futex_set_inherit_vip_refs(holder, waiter);
	if (!ret)
		return 0;

	wmts->lkinfo.vip_contrib = true;

	if (global_lock_opt_debug & 0x1)
		trace_printk("futex holder comm=%-12s pid=%d tgid=%d vip_state=%d\n",
			     holder->comm, holder->pid, holder->tgid,
			     hmts ? hmts->vip_state : 0);
	return 1;
}

/* ================= the eight futex hooks ================= */

/*
 * android_vh_do_futex_handler — .text:0x183c, 628 bytes
 * Hook proto: void (void *unused, int cmd, unsigned int *flags, u32 __user *uaddr2)
 *
 * Order:
 *  1. return unless test_task_vip(current) || test_inherit_vip(current,
 *     INHERIT_VIP_FUTEX)                              (0x18a0..0x18b8)
 *  2. return unless cmd == 0 (FUTEX_WAIT) or cmd == 9 (FUTEX_WAIT_BITSET)
 *     (0x18bc/0x18c4)
 *  3. return if uaddr2 == NULL                        (0x18c8)
 *  4. copy 12 bytes from uaddr2; on fault zero the 12-byte buffer and, with
 *     debug&1, print slot +0xd0 "copy from user failed, uaddr2 = 0x%lx \n"
 *     then return                                     (0x193c..0x1a78)
 *  5. return unless (ui.cmd >> 16) == 0xdead          (0x1994..0x19a0)
 *  6. mts->lkinfo.waittype = ui.lock_type             (0x19a8, +0x78)
 *  7. return unless ui.cmd & 1                        (0x19ac)
 *  8. owner_tid = ui.owner_tid; if ((owner_tid - 1) >> 22) != 0 ->
 *     pr_err("mz_lock: Set owner failed, invailid tid %d.\n") and return,
 *     else *flags += owner_tid << 8                  (0x19b0..0x19c8)
 *  9. debug&1 -> slot +0xe0
 *     "[Thread info:]current(%-12s pid=%d tgid=%d) holder_pid=%lu
 *      lock_type=%lu flag=%u \n" with the W5/W6/W7 leftovers that the ROM
 *     leaves in place: owner_tid, ui.lock_type and the NEW *flags.
 */
static void android_vh_do_futex_handler(void *unused, int cmd, unsigned int *flags,
				 u32 __user *uaddr2)
{
	struct task_struct *t = current;
	struct mz_task_struct *mts;
	struct futex_uinfo ui;
	unsigned int owner_tid;
	unsigned int newflags;

	(void)unused;

	mts = mz_mts(t);

	if (!test_task_vip(t) && !test_inherit_vip(t, INHERIT_VIP_FUTEX))
		return;
	if (cmd != 0 && cmd != 9)
		return;
	if (!uaddr2)
		return;

	memset(&ui, 0, sizeof(ui));
	if (copy_from_user(&ui, uaddr2, sizeof(ui))) {
		memset(&ui, 0, sizeof(ui));
		if (global_lock_opt_debug & 0x1)
			trace_printk("copy from user failed, uaddr2 = 0x%lx \n",
				     (unsigned long)uaddr2);
		return;
	}
	if ((ui.cmd >> 16) != 0xdead)
		return;

	mts->lkinfo.waittype = ui.lock_type;
	if (!(ui.cmd & 0x1))
		return;

	owner_tid = ui.owner_tid;
	if (((owner_tid - 1) >> 22) == 0) {
		newflags = *flags + (owner_tid << 8);
		*flags = newflags;
	} else {
		pr_err("mz_lock: Set owner failed, invaild tid %d.\n", owner_tid);
		return;
	}

	if (global_lock_opt_debug & 0x1)
		trace_printk("[Thread info:]current(%-12s pid=%d tgid=%d) holder_pid=%lu lock_type=%lu flag=%u \n",
			     t->comm, t->pid, t->tgid,
			     (unsigned long)owner_tid,
			     (unsigned long)ui.lock_type, newflags);
}

/*
 * android_vh_futex_wait_start_handler — .text:0x1ab4, 560 bytes, static
 * Hook proto: void (void *unused, unsigned int flags, u32 bitset)
 *
 *  owner_tid = flags >> 8                              (0x1b08)
 *  is_vip = test_task_vip(current) ?: test_inherit_vip(current, FUTEX)
 *  if (debug & 0x2) -> the futex_current_systrace_start body, INLINED:
 *      snprintf(128, is_vip ? "B|%d|vip_futex_wait_%s %d\n"
 *                           : "B|%d|normal_futex_wait_%s %d\n",
 *               current->tgid, lock_type_str[min(mts->waittype, 8)],
 *               owner_tid); tracing_mark_write(buf);
 *  futex_all_wait_counts++                             (0x1c80 LL/SC)
 *  if (test_task_vip(current)) {
 *      futex_vip_wait_counts++;                        (0x1ca0)
 *      mts->lkinfo.waittime_stamp = ktime_get();       (0x1bdc/0x1be0)
 *  }
 *  if (is_futex_feature_enabled() && is_vip &&
 *      ((owner_tid - 1) >> 15) == 0) {                 (0x1be8..0x1bf8)
 *      rcu_read_lock();
 *      owner = find_task_by_vpid(owner_tid);
 *      if (owner) { refcount_inc(&owner->usage); rcu_read_unlock();
 *                   set_holder(current, owner); }
 *      else rcu_read_unlock();
 *  }
 * NB the ROM has NO null test on mts before the waittime_stamp store
 * (0x1be0 is an unconditional `str x0,[x22,#0x68]`); it is safe in practice
 * because test_task_vip() has already dereferenced mts. Reproduced as-is.
 */
static void android_vh_futex_wait_start_handler(void *unused, unsigned int flags,
					 u32 bitset)
{
	struct task_struct *t = current;
	struct mz_task_struct *mts;
	unsigned int owner_tid = flags >> 8;
	bool is_vip;
	struct task_struct *owner;

	(void)unused;
	(void)bitset;

	mts = mz_mts(t);

	is_vip = test_task_vip(t);
	if (!is_vip)
		is_vip = test_inherit_vip(t, INHERIT_VIP_FUTEX);

	if (global_lock_opt_debug & 0x2) {
		char buf[128];
		unsigned int lt = mts->lkinfo.waittype < LOCK_MAX ?
				  mts->lkinfo.waittype : LOCK_MAX;

		snprintf(buf, sizeof(buf),
			 is_vip ? "B|%d|vip_futex_wait_%s %d\n"
				: "B|%d|normal_futex_wait_%s %d\n",
			 t->tgid, lock_type_str[lt], owner_tid);
		tracing_mark_write(buf);
	}

	atomic_long_inc(&futex_all_wait_counts);

	if (test_task_vip(t)) {
		atomic_long_inc(&futex_vip_wait_counts);
		mts->lkinfo.waittime_stamp = ktime_get();
	}

	if (!is_futex_feature_enabled() || !is_vip)
		return;
	if (((owner_tid - 1) >> 15) != 0)
		return;

	rcu_read_lock();
	owner = find_task_by_vpid(owner_tid);
	if (owner) {
		refcount_inc(&owner->usage);
		rcu_read_unlock();
		set_holder(t, owner);
	} else {
		rcu_read_unlock();
	}
}

/*
 * android_vh_futex_wait_end_handler — .text:0x1ce8, 696 bytes, static
 * Hook proto: void (void *unused, unsigned int flags, u32 bitset)
 *
 *  mts = current->mts; return if current / pid / mts invalid (0x1d10..0x1d28)
 *  if (is_futex_feature_enabled() && mts->lkinfo.holder) {
 *      if (mts->lkinfo.vip_contrib) {
 *          if (debug & 0x1) trace slot +0x100
 *              "curr(%-12s pid=%d tgid=%d) has woken, but vip_contrib is
 *               true! holder(%-12s pid=%d tgid=%d inherit_vip=%llx)\n";
 *          futex_unset_inherit_vip_refs(holder, 1, INHERIT_VIP_FUTEX);
 *      }                                    <-- 0x1dcc: w1=1, w2=3
 *      refcount_dec_and_test(&holder->usage) -> __put_task_struct;
 *      mts->lkinfo.holder = NULL;
 *  }
 *  if (!(debug & 0x2)) return;                       (0x1e0c..0x1e10)
 *  if (test_task_vip(current) && mts->lkinfo.waittime_stamp) {
 *      now  = ktime_get();                          (0x1e28)
 *      raw  = now - stamp;  stamp = 0;              (0x1e3c/0x1e40)
 *      us   = raw / 1000;                           (magic 0x20c49ba5e353f7cf,
 *                                                    raw>>3 then umulh>>4)
 *      futex_vip_wait_total_us += us;               (0x1f40 LL/SC)
 *      if (raw >= 101000000) 100ms_count++;         (0x1e64, 0x06052340)
 *      if (raw >= 201000000) 200ms_count++;         (0x1e88, 0x0bfb0440)
 *      if (us > futex_vip_wait_max_us)
 *              futex_vip_wait_max_us = us;          (0x1eac..0x1ebc)
 *  }
 *  snprintf(128, "E|%d\n", current->tgid); tracing_mark_write(buf);
 *  (0x1ec0..0x1efc — the futex_current_systrace_end body, inlined; it runs
 *   also for the non-VIP and no-stamp cases)
 */
static void android_vh_futex_wait_end_handler(void *unused, unsigned int flags,
				       u32 bitset)
{
	struct task_struct *t = current;
	struct mz_task_struct *mts;

	(void)unused;
	(void)flags;
	(void)bitset;

	mts = mz_mts(t);
	if (!mts)
		return;

	if (is_futex_feature_enabled() && mts->lkinfo.holder) {
		if (mts->lkinfo.vip_contrib) {
			if (global_lock_opt_debug & 0x1)
				trace_printk("curr(%-12s pid=%d tgid=%d) has woken, but vip_contrib is true! holder(%-12s pid=%d tgid=%d inherit_vip=%llx)\n",
					     t->comm, t->pid, t->tgid,
					     mts->lkinfo.holder->comm,
					     mts->lkinfo.holder->pid,
					     mts->lkinfo.holder->tgid,
					     (unsigned long long)atomic64_read(
						&mz_mts(mts->lkinfo.holder)->inherit_vip));
			futex_unset_inherit_vip_refs(mts->lkinfo.holder, 1,
						     INHERIT_VIP_FUTEX);
		}
		if (refcount_dec_and_test(&mts->lkinfo.holder->usage))
			__put_task_struct(mts->lkinfo.holder);
		mts->lkinfo.holder = NULL;
	}

	if (!(global_lock_opt_debug & 0x2))
		return;

	if (test_task_vip(t) && mts->lkinfo.waittime_stamp) {
		u64 now = ktime_get();
		u64 raw = now - mts->lkinfo.waittime_stamp;
		u64 us = raw / 1000;

		mts->lkinfo.waittime_stamp = 0;
		atomic_long_add(us, &futex_vip_wait_total_us);
		if (raw >= 101000000ULL)
			atomic_long_inc(&futex_vip_wait_longer_than_100ms_counts);
		if (raw >= 201000000ULL)
			atomic_long_inc(&futex_vip_wait_longer_than_200ms_counts);
		if (us > (u64)atomic_long_read(&futex_vip_wait_max_us))
			atomic_long_set(&futex_vip_wait_max_us, us);
	}

	{
		char buf[128];

		snprintf(buf, sizeof(buf), "E|%d\n", t->tgid);
		tracing_mark_write(buf);
	}
}

/*
 * android_vh_futex_sleep_start_handler — .text:0x1fa4, 5 instructions
 *   cbz x1 ; ldr w8,[x1,#0x630] ; cbz w8 ; ldr xzr,[x1,#0xdd8] ; ret
 * The final load's destination is the zero register, so the observable
 * effect is nil; the guarded load is reproduced with READ_ONCE.
 */
static void android_vh_futex_sleep_start_handler(void *unused, struct task_struct *p)
{
	(void)unused;

	if (p && p->pid)
		(void)READ_ONCE(((unsigned long *)p->android_oem_data1)[0]);
}

/*
 * android_vh_futex_wake_traverse_plist_handler — .text:0x1fbc, 340 bytes
 * Hook proto: void (void *unused, struct plist_head *chain, int *target_nr,
 *                union futex_key key, u32 bitset)
 *
 *  if (!is_futex_feature_enabled()) return;      <-- target_nr untouched
 *  *target_nr = 0;                                (0x1ff4)
 *  if (!test_inherit_vip(current, INHERIT_VIP_FUTEX)) return;
 *  if (chain->node_list is empty) return;
 *  for each node in chain->node_list:
 *      if (mz_futex_match(node's key, &key) && node's task != NULL &&
 *          task->pid != 0 && task->mts != NULL) {
 *          if (mts->lkinfo.holder == current && mts->lkinfo.vip_contrib) {
 *              (*target_nr)++;  mts->lkinfo.vip_contrib = false;
 *          }
 *      }
 *      if (debug & 0x1) trace slot +0x120
 *          "idx=%d this=%-12s pid=%d tgid=%d nr=%d\n"
 *          with idx = the ROM's running index (w9, incremented just before
 *          the print at 0x20cc, so it is 1-based), the element's
 *          comm/pid/tgid and the current *target_nr.
 * The idx counter lives in a callee-saved slot (stur w9,[x29,#-4]) because
 * __trace_bprintk may reuse w9.
 */
static void android_vh_futex_wake_traverse_plist_handler(void *unused,
						  struct plist_head *chain,
						  int *target_nr,
						  union futex_key key,
						  u32 bitset)
{
	struct task_struct *cur = current;
	struct list_head *pos;
	int idx = 0;

	(void)unused;
	(void)bitset;

	if (!is_futex_feature_enabled())
		return;

	*target_nr = 0;

	if (!test_inherit_vip(cur, INHERIT_VIP_FUTEX))
		return;

	if (chain->node_list.next == &chain->node_list)
		return;

	for (pos = chain->node_list.next; pos != &chain->node_list;
	     pos = pos->next) {
		struct task_struct *t = MZ_FQ_TASK_FROM_NODE(pos);
		if (!mz_futex_match(MZ_FQ_KEY_FROM_NODE(pos), &key))
			continue;
		if (!t || !t->pid)
			continue;
		{
			struct mz_task_struct *mts = mz_mts(t);

			if (!mts)
				continue;
			if (mts->lkinfo.holder == cur && mts->lkinfo.vip_contrib) {
				(*target_nr)++;
				mts->lkinfo.vip_contrib = false;
			}
		}
		if (global_lock_opt_debug & 0x1) {
			idx++;
			trace_printk("idx=%d this=%-12s pid=%d tgid=%d nr=%d\n",
				     idx, t->comm, t->pid, t->tgid, *target_nr);
		}
	}
}

/*
 * android_vh_futex_wake_this_handler — .text:0x2114, 268 bytes
 * Hook proto: void (void *unused, int ret, int nr_wake, int target_nr,
 *                struct task_struct *p)
 *
 *  if (!p || !is_futex_feature_enabled()) return;        (0x2144/0x2148)
 *  if (!p->pid) return;
 *  pmts = p->mts; if (!pmts) return;
 *  if (pmts->lkinfo.vip_contrib && pmts->lkinfo.holder) {
 *      futex_unset_inherit_vip_refs(holder, 1, INHERIT_VIP_MUTEX);
 *      pmts->lkinfo.vip_contrib = false;
 *  }                                        <-- 0x2178: w1=1, w2=2 = MUTEX
 *  if (!test_inherit_vip(current, INHERIT_VIP_FUTEX)) return;
 *  debug&1 -> slot +0x130 "this(%-12s pid=%d) ret=%d nr_wake=%d
 *      target_nr=%d curr(%-12s pid=%d inherit_vip=%llx)\n"
 */
static void android_vh_futex_wake_this_handler(void *unused, int ret, int nr_wake,
					int target_nr, struct task_struct *p)
{
	struct mz_task_struct *pmts;
	struct mz_task_struct *cmts;

	(void)unused;

	if (!p)
		return;
	if (!is_futex_feature_enabled())
		return;
	if (!p->pid)
		return;

	pmts = mz_mts(p);
	if (!pmts)
		return;

	if (pmts->lkinfo.vip_contrib && pmts->lkinfo.holder) {
		futex_unset_inherit_vip_refs(pmts->lkinfo.holder, 1,
					     INHERIT_VIP_MUTEX);
		pmts->lkinfo.vip_contrib = false;
	}

	if (!test_inherit_vip(current, INHERIT_VIP_FUTEX))
		return;

	cmts = mz_mts(current);
	if (global_lock_opt_debug & 0x1)
		trace_printk("this(%-12s pid=%d) ret=%d nr_wake=%d target_nr=%d curr(%-12s pid=%d inherit_vip=%llx)\n",
			     p->comm, p->pid, ret, nr_wake, target_nr,
			     current->comm, current->pid,
			     cmts ? (unsigned long long)atomic64_read(&cmts->inherit_vip) : 0ULL);
}

/*
 * android_vh_futex_wake_up_q_finish_handler — .text:0x2224, 172 bytes
 * Hook proto: void (void *unused, int nr_wake, int target_nr)
 *
 *  if (!is_futex_feature_enabled()) return;
 *  if (!test_inherit_vip(current, INHERIT_VIP_FUTEX)) return;
 *  if (!target_nr) return;
 *  futex_unset_inherit_vip_refs(current, target_nr, INHERIT_VIP_RWSEM);
 *                                         <-- 0x2270: w2 = 1 = RWSEM
 *  debug&1 -> slot +0x140 "comm=%-12s pid=%d tgid=%d nr=%d
 *      inherit_vip=%llx\n" with the ROM's argument registers, which hold
 *      target_nr in w5 (nr_wake was clobbered by the call above) — i.e.
 *      "nr" prints target_nr, faithfully reproduced.
 */
static void android_vh_futex_wake_up_q_finish_handler(void *unused, int nr_wake,
					       int target_nr)
{
	struct mz_task_struct *mts;

	(void)unused;

	if (!is_futex_feature_enabled())
		return;
	if (!test_inherit_vip(current, INHERIT_VIP_FUTEX))
		return;
	if (!target_nr)
		return;

	futex_unset_inherit_vip_refs(current, target_nr, INHERIT_VIP_RWSEM);

	if (!(global_lock_opt_debug & 0x1))
		return;
	mts = mz_mts(current);
	trace_printk("comm=%-12s pid=%d tgid=%d nr=%d inherit_vip=%llx\n",
		     current->comm, current->pid, current->tgid,
		     target_nr,
		     mts ? (unsigned long long)atomic64_read(&mts->inherit_vip) : 0ULL);
}

/*
 * android_vh_alter_futex_plist_add_handler — .text:0x1400, 580 bytes
 * Hook proto: void (void *unused, struct plist_node *node,
 *                struct plist_head *head, bool *already_on_hb)
 *
 * 1. return if !is_futex_feature_enabled() or *already_on_hb
 *    (0x1428..0x1434)
 * 2. mts = current->mts; return if NULL              (0x1438..0x1454)
 * 3. mts->lkinfo.waittime_stamp = ktime_get()         (0x1458/0x145c)
 * 4. return unless test_task_vip(current) ||
 *    test_inherit_vip(current, INHERIT_VIP_FUTEX)      (0x1460..0x1478)
 * 5. if (mts->lkinfo.holder) boost_holder(holder, current)  (0x147c..0x1488)
 * 6. if head->node_list is not empty, scan it (0x148c..0x153c):
 *      for each node: if (futex_match(entity->key, &node->key) &&
 *                         entity->prio == MAX_RT_PRIO (0x64) &&
 *                         entity->task != NULL) {
 *          if (entity->task->pid) {
 *              emts = entity->task->mts;
 *              if (emts && emts->lkinfo.waittime_stamp) {
 *                  delta = ktime_get() - emts->lkinfo.waittime_stamp;
 *                  if (delta >= 200000001) {          (0x0bebc201)
 *                      debug&1 -> slot +0x60 "futex waiter(comm=%-12s
 *                        pid=%d tgid=%d sleep_start=%llu) has blocked too
 *                        long(%llu ns), do not rob it, please\n";
 *                      return;                        (0x1610..0x1640)
 *                  }
 *              }
 *          }
 *          found = true; break;
 *      }
 * 7. plist_node_init(node, min(current->normal_prio, 99)) — the ROM writes
 *    prio (+0), INIT_LIST_HEAD(prio_list) (+8/+0x10) and
 *    INIT_LIST_HEAD(node_list) (+0x18/+0x20) at 0x1540..0x156c and again at
 *    0x15c8..0x15f0; 99 (0x63) is one below MAX_RT_PRIO so that plist_add's
 *    ascending-prio insert puts this VIP ahead of ordinary waiters. That is
 *    the whole "insert before normal waiter" mechanism — *already_on_hb is
 *    never set.
 * 8. only on the FOUND path, debug&1 -> slot +0x70 "insert futex vip
 *    current(comm=%-12s pid=%d tgid=%d vip_state=%d) before normal
 *    waiter(comm=%-12s pid=%d tgid=%d)\n" where vip_state is
 *    test_task_vip(current) (0x1598 ands the return value with 1).
 */
void android_vh_alter_futex_plist_add_handler(void *unused, struct plist_node *node,
					      struct plist_head *head,
					      bool *already_on_hb)
{
	struct task_struct *cur = current;
	struct mz_task_struct *mts;
	struct list_head *pos;
	struct task_struct *waiter = NULL;
	bool found = false;

	(void)unused;

	if (!is_futex_feature_enabled())
		return;
	if (*already_on_hb)
		return;

	mts = mz_mts(cur);
	if (!mts)
		return;

	mts->lkinfo.waittime_stamp = ktime_get();

	if (!test_task_vip(cur) && !test_inherit_vip(cur, INHERIT_VIP_FUTEX))
		return;

	if (mts->lkinfo.holder)
		boost_holder(mts->lkinfo.holder, cur);

	if (head->node_list.next != &head->node_list) {
		for (pos = head->node_list.next; pos != &head->node_list;
		     pos = pos->next) {
			struct task_struct *t;

			if (!mz_futex_match(MZ_FQ_KEY_FROM_NODE(pos),
					    MZ_FQ_KEY_FROM_Q(node)))
				continue;
			if (MZ_FQ_PRIO_FROM_NODE(pos) != MAX_RT_PRIO)
				continue;

			t = MZ_FQ_TASK_FROM_NODE(pos);
			if (!t)
				break;

			if (t->pid) {
				struct mz_task_struct *emts = mz_mts(t);

				if (emts && emts->lkinfo.waittime_stamp) {
					u64 stamp = emts->lkinfo.waittime_stamp;
					u64 delta = ktime_get() - stamp;

					if (delta >= 200000001ULL) {
						if (global_lock_opt_debug & 0x1)
							trace_printk("futex waiter(comm=%-12s pid=%d tgid=%d sleep_start=%llu) has blocked too long(%llu ns), do not rob it, please\n",
								     t->comm, t->pid, t->tgid,
								     stamp, delta);
						return;
					}
				}
			}
			waiter = t;
			found = true;
			break;
		}
	}

	plist_node_init(node, min(cur->normal_prio, MAX_RT_PRIO - 1));

	if (found && (global_lock_opt_debug & 0x1))
		trace_printk("insert futex vip current(comm=%-12s pid=%d tgid=%d vip_state=%d) before normal waiter(comm=%-12s pid=%d tgid=%d)\n",
			     cur->comm, cur->pid, cur->tgid,
			     test_task_vip(cur) & 1,
			     waiter->comm, waiter->pid, waiter->tgid);
}

/* ================= registration ================= */

/*
 * register_futex_vendor_hooks — .text:0x1760, 216 bytes = 8 pairs.
 * Order proven by the section-relative ADR addends at 0x1774/0x178c/0x17a4/
 * 0x17bc/0x17d4/0x17ec/0x1804/0x181c:
 *   do_futex(0x183c), futex_wait_start(0x1ab4), futex_wait_end(0x1ce8),
 *   alter_futex_plist_add(0x1400), futex_sleep_start(0x1fa4),
 *   futex_wake_traverse_plist(0x1fbc), futex_wake_this(0x2114),
 *   futex_wake_up_q_finish(0x2224).
 * Return value is the LAST call's (w0 is not touched between the calls),
 * not an OR'd accumulator.
 */
int register_futex_vendor_hooks(void)
{
	tracepoint_probe_register(&__tracepoint_android_vh_do_futex,
				  (void *)android_vh_do_futex_handler, NULL);
	tracepoint_probe_register(&__tracepoint_android_vh_futex_wait_start,
				  (void *)android_vh_futex_wait_start_handler, NULL);
	tracepoint_probe_register(&__tracepoint_android_vh_futex_wait_end,
				  (void *)android_vh_futex_wait_end_handler, NULL);
	tracepoint_probe_register(&__tracepoint_android_vh_alter_futex_plist_add,
				  (void *)android_vh_alter_futex_plist_add_handler, NULL);
	tracepoint_probe_register(&__tracepoint_android_vh_futex_sleep_start,
				  (void *)android_vh_futex_sleep_start_handler, NULL);
	tracepoint_probe_register(&__tracepoint_android_vh_futex_wake_traverse_plist,
				  (void *)android_vh_futex_wake_traverse_plist_handler, NULL);
	tracepoint_probe_register(&__tracepoint_android_vh_futex_wake_this,
				  (void *)android_vh_futex_wake_this_handler, NULL);
	return tracepoint_probe_register(&__tracepoint_android_vh_futex_wake_up_q_finish,
					 (void *)android_vh_futex_wake_up_q_finish_handler, NULL);
}

/* unregister_futex_vendor_hooks — .text:0x22d4, same order, no return */
void unregister_futex_vendor_hooks(void)
{
	tracepoint_probe_unregister(&__tracepoint_android_vh_do_futex,
				    (void *)android_vh_do_futex_handler, NULL);
	tracepoint_probe_unregister(&__tracepoint_android_vh_futex_wait_start,
				    (void *)android_vh_futex_wait_start_handler, NULL);
	tracepoint_probe_unregister(&__tracepoint_android_vh_futex_wait_end,
				    (void *)android_vh_futex_wait_end_handler, NULL);
	tracepoint_probe_unregister(&__tracepoint_android_vh_alter_futex_plist_add,
				    (void *)android_vh_alter_futex_plist_add_handler, NULL);
	tracepoint_probe_unregister(&__tracepoint_android_vh_futex_sleep_start,
				    (void *)android_vh_futex_sleep_start_handler, NULL);
	tracepoint_probe_unregister(&__tracepoint_android_vh_futex_wake_traverse_plist,
				    (void *)android_vh_futex_wake_traverse_plist_handler, NULL);
	tracepoint_probe_unregister(&__tracepoint_android_vh_futex_wake_this,
				    (void *)android_vh_futex_wake_this_handler, NULL);
	tracepoint_probe_unregister(&__tracepoint_android_vh_futex_wake_up_q_finish,
				    (void *)android_vh_futex_wake_up_q_finish_handler, NULL);
}