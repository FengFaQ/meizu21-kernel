// SPDX-License-Identifier: GPL-2.0
/*
 * mz_locking_opt.c — TU-A of vendor_dlkm/mz_locking_opt.ko
 *
 * Module structure (evidence in RECOVERY-NOTES.md):
 *   TU-A  mz_locking_opt.c        : params, feature gates, mutex hook,
 *                                   sysfs/proc glue, and the whole
 *                                   kern_lock_stat engine (fatal_info,
 *                                   top-node hash, per-lock counters,
 *                                   thres control) — 51 of 77 functions.
 *   TU-B  mz_locking_opt_futex.c  : futex hooks + boost/set_holder + the
 *                                   lifetime counters — 26 of 77 functions.
 *
 * The two kernels of the split: the ROM's symtab contains TWO static
 * (LOCAL) functions called android_vh_futex_wait_start_handler (0x1ab4 and
 * 0x3628) and two called android_vh_futex_wait_end_handler (0x1ce8 and
 * 0x3684). C forbids that inside one TU, so at least two object files were
 * linked. Kern_lstat_init() registers the 0x3628/0x3684 pair and
 * register_futex_vendor_hooks() registers the 0x1ab4/0x1ce8 pair, and both
 * register functions are in TU-A here, hence the TU-A engine owns the
 * lk_contended/lk_acquired wrappers.
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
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
#include <linux/futex.h>
#include <linux/rwsem.h>

#include <trace/hooks/dtask.h>
#include <trace/hooks/futex.h>
#include <trace/hooks/rwsem.h>

#include "mz_locking_opt.h"
#include "mz_locking_opt_vip.h"

/* ================= module parameters ================= */

/*
 * __param relocs (.rela__param):
 *   +0x10 -> param_ops_long  for "locking_enable"
 *   +0x38 -> param_ops_uint  for "locking_debug"
 * The __param struct's `perm` field (offset +0x18) holds 0660 for both.
 * matching .bss:0x0 (8-byte ldr/str) for _enable and .bss:0x8 (4-byte
 * ldr/str) for _debug.
 */
static long locking_enable = -1;
static uint locking_debug;

module_param_named(locking_enable, locking_enable, long, 0660);
module_param_named(locking_debug, locking_debug, uint, 0660);

unsigned long global_lock_opt_enabled;
unsigned int global_lock_opt_debug;

/*
 * ROM symtab: GLOBAL (bind 1), .bss+0x10, size 8 — shared with the engine
 * TU through a named reloc, so it cannot be static.
 */
struct proc_dir_entry *d_mz_locking;

/* ================= feature gates ================= */

/*
 * .text:0x4 / 0x18 / 0x2c — all three are the same four instructions:
 *   adrp+ldrb global_lock_opt_enabled ; ubfx w0,w8,#BIT,#1 ; ret
 * so each returns one bit of the flags word.
 */
/*
 * The ROM keeps all three predicates as real out-of-line FUNCs in its symtab
 * (16 bytes each at 0x4/0x18/0x2c) and every caller uses a CALL26 reloc, so
 * clang did not inline them there. `noinline` restores that shape; the flag
 * tests themselves are unchanged.
 */
noinline bool is_mutex_feature_enabled(void)
{
	return (global_lock_opt_enabled >> LOCK_FEATURE_MUTEX) & 1;
}

noinline bool is_rwsem_feature_enabled(void)
{
	return (global_lock_opt_enabled >> LOCK_FEATURE_RWSEM) & 1;
}

noinline bool is_futex_feature_enabled(void)
{
	return (global_lock_opt_enabled >> LOCK_FEATURE_FUTEX) & 1;
}

/* ================= mutex vendor hook ================= */

static void __mutex_list_add_vip_task(struct list_head *entry,
				      struct list_head *head);

/*
 * mutex_list_add_vip_task — .text:0x9c
 * Args: (task, waiter_entry, ...) — see the register-order shuffling at
 * 0xb0..0xbc: x21=x3, x19=x2, x20=x1, x22=x0. The predicate is
 * test_task_static_vip(x0) AND x1 && x2 && x3. When it holds, optionally
 * trace + dump_stack, then __mutex_list_add_vip_task(x1, x2).
 */
static bool mutex_list_add_vip_task(struct task_struct *task,
				    struct list_head *entry,
				    struct list_head *head,
				    void *unused)
{
	bool vip = test_task_static_vip(task);
	bool ok = vip && entry && head && unused;

	if (!ok)
		return false;

	if (global_lock_opt_debug) {
		/*
		 * 0x110..: trace_printk("...") with args from task+0x630 (pid),
		 * task+0x848 (comm) and task+0x28. task_struct+0x28 is inside
		 * thread_info and has no name in the vendor BTF, so the exact
		 * format string and 4th argument are NOT-RECOVERED (the four
		 * format-string slots at __trace_printk_fmt+0x0..0x18 are all
		 * bound to .rodata.str1.1+0xe0c, a 96-byte blob that no
		 * remaining reference identifies). Reproduced as a call with
		 * the two recovered arguments only.
		 */
		trace_printk("%s:%d\n", task->comm, task->pid);
		dump_stack();
	}
	__mutex_list_add_vip_task(entry, head);
	return true;
}

/*
 * __mutex_list_add_vip_task — .text:0x1a0
 * BTF proto: void (struct list_head *entry, struct list_head *head)
 * Walks head->next.. looking at each element's member at +0x10 (a
 * task_struct *) and calls test_task_static_vip on it; on the first task
 * that is NOT a static VIP it inserts `entry` immediately before that
 * element. If every element is a VIP (or the list is empty) it appends at
 * the tail. With debug on it first walks the list once to count it for the
 * 0x244 trace_printk.
 */
static void __mutex_list_add_vip_task(struct list_head *entry,
				      struct list_head *head)
{
	struct list_head *pos;

	if (global_lock_opt_debug) {
		int cnt = -1;
		struct list_head *p = head;

		do {
			p = p->next;
			cnt++;
		} while (p != head);
		trace_printk("%d\n", cnt);
	}

	for (pos = head->next; pos != head; pos = pos->next) {
		/* the waiter element's task pointer lives at +0x10 */
		struct task_struct *t = *(struct task_struct **)((char *)pos + 0x10);

		if (!test_task_static_vip(t)) {
			__list_add(entry, pos->prev, pos);
			return;
		}
	}
	__list_add(entry, head->prev, head);
}

/*
 * android_vh_alter_mutex_list_add_handler — .text:0x40
 * Hook proto (vendor_hooks.h/dtrace.h): (mutex *lock, mutex_waiter *waiter,
 * list_head *list, bool *already_on_list). The ROM forwards
 * (current, waiter-as-list, list, lock) into mutex_list_add_vip_task in the
 * order x1=waiter, x2=list, x3=lock (0x6c..0x74), then stores `ret & 1`
 * into *already_on_list (0x80/0x84).
 */
void android_vh_alter_mutex_list_add_handler(void *unused,
						    struct mutex *lock,
						    void *waiter,
						    struct list_head *list,
						    bool *already_on_list)
{
	if (!is_mutex_feature_enabled())
		return;

	*already_on_list = mutex_list_add_vip_task(current,
						   (struct list_head *)waiter,
						   list, lock);
}

/*
 * .text:0x13c / 0x170 — one register + one unregister, each a direct
 * tracepoint_probe_{,un}register(&__tracepoint_..., handler, NULL).
 * The ROM does NOT use register_trace_android_vh_*(), which is why the
 * tracepoint symbol itself is an import.
 */
int register_mutex_vendor_hooks(void)
{
	return tracepoint_probe_register(
		&__tracepoint_android_vh_alter_mutex_list_add,
		(void *)android_vh_alter_mutex_list_add_handler, NULL);
}

void unregister_mutex_vendor_hooks(void)
{
	tracepoint_probe_unregister(
		&__tracepoint_android_vh_alter_mutex_list_add,
		(void *)android_vh_alter_mutex_list_add_handler, NULL);
}

/* ================= rwsem vendor hook ================= */

/*
 * android_vh_alter_rwsem_list_add_handler — .text:0x1094
 * Hook proto: (rwsem_waiter *waiter, rw_semaphore *sem, bool *already_on_list).
 *
 * Guards (0x10bc..0x10e0): is_rwsem_feature_enabled(); waiter && sem;
 * test_task_static_vip(waiter->task); !test_wait_timeout(waiter).
 *
 * "all_vip" decision (0x10f0..0x1138):
 *   - if sem->android_vendor_data1 (rw_semaphore +0x28) has bit 2 -> 1
 *   - else if wait_list empty -> 0
 *   - else if wait_list has exactly one element -> (element->type != 0)
 *   - else -> 0
 * The element's `type` is rwsem_waiter+0x28, an 8-bit field per BTF
 * (rwsem_waiter: list 0x0, task 0x10, type 0x18 u32, timeout 0x20,
 * handoff_set 0x28 bool). The ROM loads a BYTE at +0x28, so this build's
 * rwsem_waiter has the boolean there; both are decoded from the base BTF of
 * the very same kernel, so the byte access is `handoff_set`.
 *
 * Search (0x1140..0x11d8): walk sem->wait_list (rw_semaphore+0x18) for the
 * first element whose task (element+0x10) has prio (task+0x84) >= 0x65 (101)
 * and is not a static VIP; insert `waiter` before it and copy the found
 * element's +0x20 (timeout) into waiter+0x20.
 * Tail (0x11e0..0x1200): append via sem->wait_list.prev and copy
 * [sem+0x20] (i.e. the list head's prev slot) into waiter+0x20.
 * Finally *already_on_list = 1 when the insert position is non-NULL.
 */
static void android_vh_alter_rwsem_list_add_handler(void *unused,
						    struct rwsem_waiter *waiter,
						    struct rw_semaphore *sem,
						    bool *already_on_list)
{
	struct list_head *head;
	struct list_head *pos;
	bool all_vip = false;
	struct list_head *insert_at = NULL;

	if (!is_rwsem_feature_enabled())
		return;
	if (!waiter || !sem)
		return;
	if (!test_task_static_vip(waiter->task))
		return;
	if (test_wait_timeout(sem))
		return;

	if (global_lock_opt_debug)
		pre_dump_waitlist(waiter, sem);

	if (*(unsigned long *)&sem->android_vendor_data1 & 0x4) {
		all_vip = true;
	} else if (list_empty(&sem->wait_list)) {
		all_vip = false;
	} else if (sem->wait_list.next->next == &sem->wait_list) {
		struct rwsem_waiter *only = (void *)sem->wait_list.next;

		all_vip = (only->handoff_set != 0);
	}

	head = &sem->wait_list;
	for (pos = head->next; pos != head; pos = pos->next) {
		struct rwsem_waiter *w = (void *)pos;

		if (!all_vip && w->task && w->task->prio >= 101 &&
		    !test_task_static_vip(w->task)) {
			insert_at = pos;
			break;
		}
	}

	if (insert_at) {
		__list_add(&waiter->list, insert_at->prev, insert_at);
		waiter->timeout =
			((struct rwsem_waiter *)((char *)insert_at - 0x0))->timeout;
		/* the ROM copies [x26+0x20] where x26 is the found element */
	} else {
		__list_add(&waiter->list, head->prev, head);
		/* 0x11e0..0x1200 copies [sem+0x20] i.e. head->prev */
		waiter->timeout = (unsigned long)head->prev;
	}

	if (global_lock_opt_debug)
		post_dump_waitlist(waiter, sem);

	if (insert_at)
		*already_on_list = true;
}

int register_rwsem_vendor_hooks(void)
{
	return tracepoint_probe_register(
		&__tracepoint_android_vh_alter_rwsem_list_add,
		(void *)android_vh_alter_rwsem_list_add_handler, NULL);
}

void unregister_rwsem_vendor_hooks(void)
{
	tracepoint_probe_unregister(
		&__tracepoint_android_vh_alter_rwsem_list_add,
		(void *)android_vh_alter_rwsem_list_add_handler, NULL);
}

/* ================= wait-list dumping ================= */

/*
 * The ROM's trace lines for these two functions are these exact strings
 * (.rodata.str1.1+0x693 and +0xf7e are what the pre/post format slots point
 * at):
 *   pre  header : "[mz rwsem] [%s$%d]: [X] [%s] [%s]: task=%s, pid=%d,
 *                 tgid=%d, prio=%d, timeout=%lu, handoff=%d, empty=%d,
 *                 count=%lu\n"
 *   pre  row    : "[mz rwsem] [%s$%d]: [%d] [%s] [%s]: task=%s, pid=%d,
 *                 tgid=%d, prio=%d, timeout=%lu\n"
 *   post row    : "[mz rwsem] [%s$%d]: task=%s, pid=%d, tgid=%d, prio=%d,
 *                 ux=%d, timeout=%lu(0x%x), t_m=%lu(0x%x), jiffies=%lu(0x%x)\n"
 * The 1st %s is the tool tag, the line numbers are the ROM's own __LINE__
 * values (0x89==137, 0x94==148 for pre; 0xad==173 for post).
 */

/*
 * pre_dump_waitlist — .text:0xc3c
 * Header line then one row per element that has a task.
 */
void pre_dump_waitlist(struct rwsem_waiter *waiter, struct rw_semaphore *sem)
{
	struct list_head *p;
	int idx;

	if (!waiter || !sem)
		return;
	if (!test_task_static_vip(waiter->task))
		return;

	trace_printk("[mz rwsem] [%s$%d]: [X] [%s] [%s]: task=%s, pid=%d, tgid=%d, prio=%d, timeout=%lu, handoff=%d, empty=%d, count=%lu\n",
		     "pre_dump_waitlist", 0x89,
		     waiter->type == 1 ? "R" : "W",
		     test_task_static_vip(waiter->task) ? "Y" : "N",
		     waiter->task->comm, waiter->task->pid, waiter->task->tgid,
		     waiter->task->prio, waiter->timeout,
		     (int)waiter->handoff_set, list_empty(&sem->wait_list),
		     (unsigned long)atomic_long_read(&sem->count));

	idx = 0;
	for (p = sem->wait_list.next; p != &sem->wait_list; p = p->next) {
		struct rwsem_waiter *w = (void *)p;

		if (!w->task)
			continue;
		trace_printk("[mz rwsem] [%s$%d]: [%d] [%s] [%s]: task=%s, pid=%d, tgid=%d, prio=%d, timeout=%lu\n",
			     "pre_dump_waitlist", 0x94, idx,
			     w->type == 1 ? "R" : "W",
			     test_task_static_vip(w->task) ? "Y" : "N",
			     w->task->comm, w->task->pid, w->task->tgid,
			     w->task->prio, w->timeout);
		idx++;
	}
}

/*
 * post_dump_waitlist — .text:0xe28
 * Only rows (no header), same tag/line 173.
 */
void post_dump_waitlist(struct rwsem_waiter *waiter, struct rw_semaphore *sem)
{
	struct list_head *p;
	int idx = 0;

	if (!waiter || !sem)
		return;
	if (!test_task_static_vip(waiter->task))
		return;

	for (p = sem->wait_list.next; p != &sem->wait_list; p = p->next) {
		struct rwsem_waiter *w = (void *)p;

		if (!w->task)
			continue;
		trace_printk("[mz rwsem] [%s$%d]: task=%s, pid=%d, tgid=%d, prio=%d, ux=%d, timeout=%lu(0x%x), t_m=%lu(0x%x), jiffies=%lu(0x%x)\n",
			     "post_dump_waitlist", 0xad,
			     w->task->comm, w->task->pid, w->task->tgid,
			     w->task->prio, 0, w->timeout,
			     (unsigned int)w->timeout, (unsigned long)jiffies,
			     (unsigned int)jiffies, (unsigned long)jiffies,
			     (unsigned int)jiffies);
		idx++;
	}
}

/*
 * test_wait_timeout — .text:0xf58, 260 bytes, GLOBAL, BTF proto
 *   bool (struct rw_semaphore *sem)   <-- the parameter is the SEMAPHORE,
 *   not the waiter: the only caller is android_vh_alter_rwsem_list_add_handler,
 *   which does `mov x0,x20` at 0x10d8 where x20 holds arg2 == sem.
 *
 * Decoded sequence (0xf78..0x1058):
 *   if (!sem) return false;                       (0xf78)
 *   if (!(*(u64 *)sem & 0x2)) return false;        (0xf7c/0xf80, bit 1 of
 *                                                  sem's first qword)
 *   if (!sem->wait_list.next) return false;       (0xfac/0xfb0)
 *   waiter = (struct rwsem_waiter *)sem->wait_list.next;
 *   if (!waiter->task) return false;              (0xfb4/0xfb8)
 *   deadline = waiter->timeout + 0x4e2;           (0xfc0/0xfcc, 1250 = 5*HZ
 *                                                  with HZ=250)
 *   now      = jiffies;
 *   if ((s64)(deadline - now) >= 0) -> return false, unless
 *       global_lock_opt_debug != 0 AND (deadline - now) has bit 63 set
 *       (0xfcc..0xfe0: `ldr w13,[debug] ; cbz -> false` then
 *        `tbz x12,#0x3f -> false`), then the trace and return TRUE.
 *   So: timeout is only reported (and thus the early-return in the rwsem hook
 *   only fires) when the debug mask is non-zero. Reproduced exactly.
 * Format slot __trace_printk_fmt+0x50 == .rodata.str1.1+0x9a6.
 */
bool test_wait_timeout(struct rw_semaphore *sem)
{
	struct rwsem_waiter *waiter;
	unsigned long deadline, now;
	s64 delta;

	if (!sem)
		return false;
	if (!(*(unsigned long *)sem & 0x2))
		return false;
	if (!sem->wait_list.next)
		return false;

	waiter = (struct rwsem_waiter *)sem->wait_list.next;
	if (!waiter->task)
		return false;

	deadline = waiter->timeout + 1250;
	now = jiffies;
	delta = (s64)(deadline - now);

	if (delta >= 0)
		return false;
	if (!global_lock_opt_debug)
		return false;

	/*
	 * Format slot __trace_printk_fmt+0x50 -> .rodata.str1.1+0x1109:
	 *   "[mz rwsem] [%s$%d]: task=%s, pid=%d, tgid=%d, prio=%d, ux=%d,
	 *    timeout=%lu(0x%x), t_m=%lu(0x%x), jiffies=%lu(0x%x)\n"
	 * Argument registers per 0xfec..0x1050: x2 = "test_wait_timeout"
	 * (.rodata.str1.1+0x837), w3 = 0xd5 (line 213), x4 = task->comm,
	 * w5 = task->pid, w6 = task->tgid, w7 = task->prio, then on the stack
	 * [0x00]=ux (test_task_static_vip & 1, from the call at 0x1008),
	 * [0x08]/[0x10] = timeout (x24) value+hex, [0x18]/[0x20] = t_m (x25 =
	 * timeout+0x4e2) value+hex, [0x28]/[0x30] = jiffies value+hex.
	 */
	trace_printk("[mz rwsem] [%s$%d]: task=%s, pid=%d, tgid=%d, prio=%d, ux=%d, timeout=%lu(0x%x), t_m=%lu(0x%x), jiffies=%lu(0x%x)\n",
		     "test_wait_timeout", 0xd5,
		     waiter->task->comm, waiter->task->pid, waiter->task->tgid,
		     waiter->task->prio,
		     test_task_static_vip(waiter->task) & 1,
		     waiter->timeout, (unsigned int)waiter->timeout,
		     deadline, (unsigned int)deadline,
		     (unsigned long)jiffies, (unsigned int)jiffies);
	return true;
}

/* ================= futex_stat procfs ================= */

/*
 * futex_stat_show — .text:0x570
 * One seq_printf with all fourteen counters. The four *_us -> *_ms
 * conversions use the 0x20c49ba5e353f7cf reciprocal (>>7), which is
 * exactly `/1000` for signed 64-bit.
 */
static int futex_stat_show(struct seq_file *m, void *v)
{
	extern atomic_long_t futex_inherit_set_times;
	extern atomic_long_t futex_inherit_unset_times;
	extern atomic_long_t futex_inherit_useless_times;
	extern atomic_long_t futex_low_count;
	extern atomic_long_t futex_high_count;
	extern atomic_long_t futex_all_wait_counts;
	extern atomic_long_t futex_vip_wait_counts;
	extern atomic_long_t futex_vip_insert_counts;
	extern atomic_long_t futex_vip_wait_total_us;
	extern atomic_long_t futex_vip_wait_max_us;
	extern atomic_long_t futex_vip_wait_longer_than_100ms_counts;
	extern atomic_long_t futex_vip_wait_longer_than_200ms_counts;
	extern atomic_long_t futex_vip_insert_save_total_us;
	extern atomic_long_t futex_vip_insert_save_max_us;

	seq_printf(m,
		   "set_times:\t%lld\n"
		   "unset_times:\t%lld\n"
		   "useless_times:\t%lld\n"
		   "low_count:\t%lld\n"
		   "high_count:\t%lld\n"
		   "futex_all_wait_counts:\t%lld\n"
		   "futex_vip_wait_counts:\t%lld\n"
		   "futex_vip_insert_counts:\t%lld\n"
		   "futex_vip_wait_total_ms:\t%lld\n"
		   "futex_vip_wait_max_ms:\t%lld\n"
		   "futex_vip_wait_longer_than_100ms_counts:\t%lld\n"
		   "futex_vip_wait_longer_than_200ms_counts:\t%lld\n"
		   "futex_vip_insert_save_total_ms:\t%lld\n"
		   "futex_vip_insert_save_max_ms:\t%lld\n",
		   (long long)atomic_long_read(&futex_inherit_set_times),
		   (long long)atomic_long_read(&futex_inherit_unset_times),
		   (long long)atomic_long_read(&futex_inherit_useless_times),
		   (long long)atomic_long_read(&futex_low_count),
		   (long long)atomic_long_read(&futex_high_count),
		   (long long)atomic_long_read(&futex_all_wait_counts),
		   (long long)atomic_long_read(&futex_vip_wait_counts),
		   (long long)atomic_long_read(&futex_vip_insert_counts),
		   (long long)(atomic_long_read(&futex_vip_wait_total_us) / 1000),
		   (long long)(atomic_long_read(&futex_vip_wait_max_us) / 1000),
		   (long long)atomic_long_read(&futex_vip_wait_longer_than_100ms_counts),
		   (long long)atomic_long_read(&futex_vip_wait_longer_than_200ms_counts),
		   (long long)(atomic_long_read(&futex_vip_insert_save_total_us) / 1000),
		   (long long)(atomic_long_read(&futex_vip_insert_save_max_us) / 1000));
	return 0;
}

/*
 * futex_stat_write — .text:0x3f0
 * get_user one byte; if it is not '0' return count unchanged; otherwise
 * zero all fourteen counters. NOTE: this function is NOT reachable from the
 * ROM's own ops table (see the futex_stat_ops comment below), so it is
 * emitted but unused, exactly as in the binary.
 */
static ssize_t futex_stat_write(struct file *file, const char __user *ubuf,
				size_t count, loff_t *ppos)
{
	extern atomic_long_t futex_inherit_set_times;
	extern atomic_long_t futex_inherit_unset_times;
	extern atomic_long_t futex_inherit_useless_times;
	extern atomic_long_t futex_low_count;
	extern atomic_long_t futex_high_count;
	extern atomic_long_t futex_all_wait_counts;
	extern atomic_long_t futex_vip_wait_counts;
	extern atomic_long_t futex_vip_insert_counts;
	extern atomic_long_t futex_vip_wait_total_us;
	extern atomic_long_t futex_vip_wait_max_us;
	extern atomic_long_t futex_vip_wait_longer_than_100ms_counts;
	extern atomic_long_t futex_vip_wait_longer_than_200ms_counts;
	extern atomic_long_t futex_vip_insert_save_total_us;
	extern atomic_long_t futex_vip_insert_save_max_us;
	char c;

	if (!count)
		return count;
	if (get_user(c, ubuf))
		return -EFAULT;
	if (c != '0')
		return count;

	atomic_long_set(&futex_inherit_set_times, 0);
	atomic_long_set(&futex_inherit_unset_times, 0);
	atomic_long_set(&futex_inherit_useless_times, 0);
	atomic_long_set(&futex_low_count, 0);
	atomic_long_set(&futex_high_count, 0);
	atomic_long_set(&futex_all_wait_counts, 0);
	atomic_long_set(&futex_vip_wait_counts, 0);
	atomic_long_set(&futex_vip_insert_counts, 0);
	atomic_long_set(&futex_vip_wait_total_us, 0);
	atomic_long_set(&futex_vip_wait_max_us, 0);
	atomic_long_set(&futex_vip_wait_longer_than_100ms_counts, 0);
	atomic_long_set(&futex_vip_wait_longer_than_200ms_counts, 0);
	atomic_long_set(&futex_vip_insert_save_total_us, 0);
	atomic_long_set(&futex_vip_insert_save_max_us, 0);
	return count;
}

static int futex_stat_open(struct inode *inode, struct file *file)
{
	return single_open(file, futex_stat_show, inode);
}

/*
 * .rodata:0x20, 96 bytes — futex_stat_ops. Relocations, relative to the
 * table base, land exactly on the BTF proc_ops slots:
 *   +0x08 -> .text+0x3bc  proc_open      = futex_stat_open
 *   +0x10 -> seq_read     proc_read
 *   +0x20 -> .text+0x3f0  proc_write     = futex_stat_write
 *   +0x28 -> seq_lseek    proc_lseek
 *   +0x30 -> single_release proc_release
 * (raw offsets 0x28/0x30/0x40/0x48/0x50 in the list above.)
 * futex_stat_write is therefore live, not dead code.
 */
static const struct proc_ops futex_stat_ops = {
	.proc_open = futex_stat_open,
	.proc_read = seq_read,
	.proc_write = futex_stat_write,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

/* ================= lock_opt enabled / debug_enabled ================= */

/*
 * proc_lock_opt_enabled_read — .text:0x664
 * 300-byte (0x12c) stack buffer, memset 0, snprintf the feature table with
 * bits 1/2/3/4 -> MUTEX/RWSEM/FUTEX/MONITOR, pr_info the raw value, then
 * simple_read_from_buffer.
 */
static ssize_t proc_lock_opt_enabled_read(struct file *file,
					  char __user *ubuf, size_t count,
					  loff_t *ppos)
{
	char buf[300];
	int len;

	memset(buf, 0, sizeof(buf));
	len = snprintf(buf, sizeof(buf),
		       "\n\nlock opt feature list:\n"
		       "FEATURE_MUTEX\t%s\n"
		       "FEATURE_RWSEM\t%s\n"
		       "FEATURE_FUTEX\t%s\n"
		       "FEATURE_MONITOR\t%s\n\n\n"
		       "enabled: 0x%x\n",
		       (global_lock_opt_enabled & 0x2) ? "TRUE" : "FALSE",
		       (global_lock_opt_enabled & 0x4) ? "TRUE" : "FALSE",
		       (global_lock_opt_enabled & 0x8) ? "TRUE" : "FALSE",
		       (global_lock_opt_enabled & 0x10) ? "TRUE" : "FALSE",
		       (unsigned int)global_lock_opt_enabled);
	pr_info("mz_lock: %s, global_lock_opt_enabled=0x%x\n",
		"proc_lock_opt_enabled_read",
		(unsigned int)global_lock_opt_enabled);
	return simple_read_from_buffer(ubuf, count, ppos, buf, len);
}

/*
 * proc_lock_opt_enabled_write — .text:0x770
 * Copies min(count,0x13) bytes, strim, kstrtoint base 16. Then if the
 * MONITOR bit (0x10) changed, calls kern_lstat_init() when it went 0->1 and
 * kern_lstat_exit() when it went 1->0; finally stores the parsed value.
 */
static ssize_t proc_lock_opt_enabled_write(struct file *file,
					   const char __user *ubuf,
					   size_t count, loff_t *ppos)
{
	char buf[19 + 1];
	int val = 0;
	size_t n = count < 19 ? count : 19;
	int ret;

	memset(buf, 0, sizeof(buf));
	if (copy_from_user(buf, ubuf, n))
		return -EFAULT;
	buf[n] = '\0';

	ret = kstrtoint(strim(buf), 16, &val);
	if (ret)
		return ret;

	if ((global_lock_opt_enabled & 0x10) != (val & 0x10)) {
		if (val & 0x10)
			kern_lstat_init();
		else
			kern_lstat_exit();
	}
	global_lock_opt_enabled = val;
	return n;
}

/*
 * proc_lock_opt_debug_enabled_read — .text:0x950
 * 30-byte (0x1e) buffer, "debug_enabled: %s\n".
 */
static ssize_t proc_lock_opt_debug_enabled_read(struct file *file,
						char __user *ubuf,
						size_t count, loff_t *ppos)
{
	char buf[30];
	int len;

	memset(buf, 0, sizeof(buf));
	len = snprintf(buf, sizeof(buf), "debug_enabled: %s\n",
		       global_lock_opt_debug ? "TRUE" : "FALSE");
	return simple_read_from_buffer(ubuf, count, ppos, buf, len);
}

/* proc_lock_opt_debug_enabled_write — .text:0xa0c, same shape, base 10 */
static ssize_t proc_lock_opt_debug_enabled_write(struct file *file,
						 const char __user *ubuf,
						 size_t count, loff_t *ppos)
{
	char buf[19 + 1];
	int val = 0;
	size_t n = count < 19 ? count : 19;
	int ret;

	memset(buf, 0, sizeof(buf));
	if (copy_from_user(buf, ubuf, n))
		return -EFAULT;
	buf[n] = '\0';
	ret = kstrtoint(strim(buf), 10, &val);
	if (ret)
		return ret;
	global_lock_opt_debug = val;
	return n;
}

/*
 * .rodata:0x80 and .rodata:0xe0, sizeof(struct proc_ops)==96 each
 * (BTF: proc_ops flags@0, open@8, read@0x10, read_iter@0x18, write@0x20,
 *  lseek@0x28, release@0x30, poll@0x38, ioctl@0x40, compat_ioctl@0x48,
 *  mmap@0x50, get_unmapped_area@0x58).
 * Relocations:
 *   base+0x10 -> .text+0x664  (proc_read)
 *   base+0x20 -> .text+0x770  (proc_write)
 *   base+0x10 -> .text+0x950  (proc_read, second table)
 *   base+0x20 -> .text+0xa0c  (proc_write, second table)
 * and nothing else. So these two tables have read+write only: no
 * proc_open, no lseek, no release. That is exactly what a plain
 * simple_read_from_buffer / copy_from_user handler needs.
 */
static const struct proc_ops proc_lock_opt_enabled_fops = {
	.proc_read = proc_lock_opt_enabled_read,
	.proc_write = proc_lock_opt_enabled_write,
};

static const struct proc_ops proc_lock_opt_debug_enabled_fops = {
	.proc_read = proc_lock_opt_debug_enabled_read,
	.proc_write = proc_lock_opt_debug_enabled_write,
};

/* ================= lk_sysfs_init / exit ================= */

/*
 * lk_sysfs_init — .text:0x260
 * proc_mkdir("mz_lock") then proc_create x3 with mode 0666 (0x1b6). Failure
 * paths unwind in the ROM's order and return -ENOENT (0x358: mov w0,#-0x2);
 * success prints the KERN_INFO banner and returns 0.
 */
int lk_sysfs_init(void)
{
	d_mz_locking = proc_mkdir("mz_lock", NULL);
	if (!d_mz_locking)
		return 0;

	if (!proc_create("futex_stat", 0666, d_mz_locking, &futex_stat_ops)) {
		pr_err("mz_lock: failed to create proc futex_stat\n");
		goto fail_futex;
	}
	if (!proc_create("enabled", 0666, d_mz_locking,
			 &proc_lock_opt_enabled_fops)) {
		pr_err("mz_lock: failed to create proc lock_opt enabled\n");
		goto fail_enabled;
	}
	if (!proc_create("debug_enabled", 0666, d_mz_locking,
			 &proc_lock_opt_debug_enabled_fops)) {
		pr_err("mz_lock: failed to create proc lock_opt debug enabled\n");
		goto fail_debug;
	}

	pr_info("mz_lock: sysfs init success!!\n");
	return 0;

fail_debug:
	remove_proc_entry("enabled", d_mz_locking);
fail_enabled:
	remove_proc_entry("futex_stat", d_mz_locking);
fail_futex:
	remove_proc_entry("mz_lock", NULL);
	return -ENOENT;
}

/*
 * lk_sysfs_exit — .text:0x378
 * Removes only "futex_stat" and "mz_lock"; "enabled"/"debug_enabled" are
 * never removed. Preserved as-is (vendor asymmetry).
 */
void lk_sysfs_exit(void)
{
	if (!d_mz_locking)
		return;
	remove_proc_entry("futex_stat", d_mz_locking);
	remove_proc_entry("mz_lock", NULL);
}

/* ================= module init / exit ================= */

/*
 * init_module — .init.text:0x4
 *   global_lock_opt_debug = 0;
 *   global_lock_opt_enabled |= 0xe;
 *   ret = lk_sysfs_init(); if (ret) { pr_err("mz_lock: lk_sysfs_init fail\n"); return ret; }
 *   register_rwsem_vendor_hooks(); register_mutex_vendor_hooks();
 *   register_futex_vendor_hooks();   return 0;
 * `locking_enable` is written into .bss by the param machinery before this
 * runs, so the |=0xe is on top of it.
 */
static int __init mz_locking_opt_init(void)
{
	int ret;

	global_lock_opt_debug = 0;
	global_lock_opt_enabled |= 0xe;

	ret = lk_sysfs_init();
	if (ret) {
		pr_err("mz_lock: lk_sysfs_init fail\n");
		return ret;
	}

	register_rwsem_vendor_hooks();
	register_mutex_vendor_hooks();
	register_futex_vendor_hooks();
	return 0;
}

/*
 * cleanup_module — .exit.text:0x4
 * clears both flags, unregisters the three hook groups, then lk_sysfs_exit().
 */
static void __exit mz_locking_opt_exit(void)
{
	global_lock_opt_enabled = 0;
	global_lock_opt_debug = 0;
	unregister_rwsem_vendor_hooks();
	unregister_mutex_vendor_hooks();
	unregister_futex_vendor_hooks();
	lk_sysfs_exit();
}

module_init(mz_locking_opt_init);
module_exit(mz_locking_opt_exit);

MODULE_LICENSE("GPL v2");
MODULE_DESCRIPTION("Meizu Locking Strategy Vender Hooks Driver");