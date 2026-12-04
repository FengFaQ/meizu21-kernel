// SPDX-License-Identifier: GPL-2.0
/*
 * mz_locking_opt_vip.h — interfaces shared by the two translation units of
 * mz_locking_opt.ko, plus the mz_vip_task API the ROM imports.
 */
#ifndef _MZ_LOCKING_OPT_VIP_H
#define _MZ_LOCKING_OPT_VIP_H

#include <linux/types.h>
#include <linux/sched.h>
#include <linux/plist.h>
struct plist_node;
#include <linux/futex.h>
#include <linux/rwsem.h>
struct proc_dir_entry;

/*
 * task_struct carries ANDROID_OEM_DATA_ARRAY(1, 6) at +0xdd8, i.e. a
 * six-element u64 array whose FIRST element is the mz_task_struct pointer.
 * The ROM loads the 8-byte CONTENTS at [task+0xdd8] (ldr x8,[x8,#0xdd8]),
 * so the accessor must read element 0, never the array's address.
 */
#define MZ_TASK_OEM_DATA(t) \
	((struct mz_task_struct *)((t)->android_oem_data1[0]))

struct rw_semaphore;
struct mutex;
struct task_struct;
struct top_node;

/*
 * The ROM is compiled with the kernel's own rwsem.c, where this struct is
 * file-private; its layout is fixed by the base BTF
 * (list 0x0, task 0x10, type 0x18, timeout 0x20, handoff_set 0x28) and every
 * displacement the reconstructed code uses matches it.
 */
enum rwsem_waiter_type_recovered {
	MZ_RWSEM_WRITER = 0,
	MZ_RWSEM_READER = 1,
	MZ_RWSEM_READER_OWNED = 2,
};

struct rwsem_waiter {
	struct list_head list;
	struct task_struct *task;
	enum rwsem_waiter_type_recovered type;
	unsigned long timeout;
	bool handoff_set;
};

/* --- mz_vip_task.ko exports (all 7 appear in the ROM's UNDEF set) --- */
extern bool test_task_vip(struct task_struct *task);
extern bool test_task_static_vip(struct task_struct *task);
extern bool test_inherit_vip(struct task_struct *task, int type);
extern bool test_set_inherit_vip(struct task_struct *task);
extern int get_vip_state_type(struct task_struct *task);
extern void set_inherit_vip(struct task_struct *task, int type, int depth,
			    int inherit_val);
extern void unset_inherit_vip_value(struct task_struct *task, int type,
				    int value);

/* --- TU-A: mz_locking_opt.c --- */
extern struct proc_dir_entry *d_mz_locking;
extern struct proc_dir_entry *d_lock_monitor;
extern struct proc_dir_entry *d_lock_stats;

extern unsigned long global_lock_opt_enabled;
extern unsigned int global_lock_opt_debug;

bool is_mutex_feature_enabled(void);
bool is_rwsem_feature_enabled(void);
bool is_futex_feature_enabled(void);

int lk_sysfs_init(void);
void lk_sysfs_exit(void);
int kern_lstat_init(void);
void kern_lstat_exit(void);

void pre_dump_waitlist(struct rwsem_waiter *waiter, struct rw_semaphore *sem);
void post_dump_waitlist(struct rwsem_waiter *waiter, struct rw_semaphore *sem);
bool test_wait_timeout(struct rw_semaphore *sem);

void handle_wait_stats(int type, u64 time);
void clear_fatal_info(void);
void clear_all_info(void);

/* --- TU-B: mz_locking_opt_futex.c ---
 *
 * Only the cross-TU entry points are declared here. All eight vendor-hook
 * handlers AND boost_holder / set_holder / futex_set_inherit_vip_refs /
 * futex_unset_inherit_vip_refs are LOCAL (static) in the ROM symtab and are
 * defined inside mz_locking_opt_futex.c; declaring them here would either
 * collide with TU-A's identically-spelled statics or needlessly promote them
 * to GLOBAL, so they are deliberately absent.
 */
void futex_current_systrace_start(bool is_vip, unsigned int holder_pid,
				  unsigned int lock_type);
void futex_current_systrace_end(bool is_vip, unsigned int holder_pid,
				unsigned int lock_type);

/* GLOBAL in the ROM symtab (its address is taken section-relatively by
 * register_futex_vendor_hooks, so it cannot be file-local). */
void android_vh_alter_futex_plist_add_handler(void *unused,
					      struct plist_node *node,
					      struct plist_head *head,
					      bool *already_on_hb);

int register_futex_vendor_hooks(void);
void unregister_futex_vendor_hooks(void);

#endif /* _MZ_LOCKING_OPT_VIP_H */