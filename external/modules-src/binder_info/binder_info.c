// SPDX-License-Identifier: GPL-2.0
/*
 * Meizu binder oneway-spam information collector.
 *
 * Reconstructed from the stock M2461 vendor_ramdisk module:
 *  - BTF: struct oneway_spam_info / struct oneway_spam_info_entry and the
 *    three function prototypes.
 *  - .text / .init.text: full disassembly with relocations.
 *  - .rodata.str1.1: the four pr_err() format strings and the two __func__
 *    literals.
 *
 * The module installs itself into the binder core through the exported
 * function pointer `wait_spam_info` and through two Android vendor-hook
 * tracepoints.  It has no exit path (the stock module has no cleanup_module
 * symbol), so it cannot be unloaded.
 */

#include <linux/ioctl.h>
#include <linux/kernel.h>
#include <linux/list.h>
#include <linux/module.h>
#include <linux/sched/signal.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/tracepoint.h>
#include <linux/uaccess.h>
#include <linux/wait.h>

#include <trace/hooks/binder.h>

#include "binder_internal.h"

/* Stock module rejects the 130th entry (cmp #0x81 in wake_up_spam_info). */
#define SPAM_INFO_LIST_MAX	129

/*
 * Vendor binder ioctl used by user space to read one recorded entry.
 * Encoded value (proven from android_vh_binder_ioctl_handler): 0x40086263
 * == _IOW('b', 99, struct oneway_spam_info) (8-byte payload).
 */
#define BINDER_GET_ONEWAY_SPAM_INFO	_IOW('b', 99, struct oneway_spam_info)

struct oneway_spam_info {
	pid_t alloc_pid;
	pid_t pid;
};

struct oneway_spam_info_entry {
	struct oneway_spam_info info;
	struct list_head list;
};

/*
 * Defined and exported by drivers/android/binder.c (EXPORT_SYMBOL_GPL).  The
 * stock binder core calls it from binder_ioctl() when the vendor hook flagged
 * its command with the value 1.
 */
extern int (*wait_spam_info)(void __user *ubuf);

static LIST_HEAD(spam_info_list);
static DECLARE_WAIT_QUEUE_HEAD(spam_wait_head);
static DEFINE_SPINLOCK(spam_info_lock);
static int spam_info_list_cnt;

static int binder_ioctl_wait_for_spam_info(void __user *ubuf)
{
	struct oneway_spam_info_entry *entry;
	struct oneway_spam_info info = { 0 };

	wait_event_interruptible(spam_wait_head,
				 !list_empty(&spam_info_list));

	spin_lock(&spam_info_lock);
	if (!list_empty(&spam_info_list)) {
		entry = list_first_entry(&spam_info_list,
					 struct oneway_spam_info_entry, list);
		list_del(&entry->list);
		spam_info_list_cnt--;
		spin_unlock(&spam_info_lock);
		info.alloc_pid = entry->info.alloc_pid;
		info.pid = entry->info.pid;
		kfree(entry);
	} else {
		spin_unlock(&spam_info_lock);
		info.alloc_pid = 0;
		info.pid = 0;
	}

	pr_err("%s: info alloc_pid:%d, pid: %d\n", __func__,
	       info.alloc_pid, info.pid);

	if (copy_to_user(ubuf, &info, sizeof(info)))
		return -EFAULT;

	return 0;
}

static void wake_up_spam_info(void *unused, struct binder_alloc *alloc, pid_t pid)
{
	struct binder_proc *proc = container_of(alloc, struct binder_proc, alloc);
	struct oneway_spam_info_entry *entry;

	pr_err("%s: is_frozen:%d, alloc_pid:%d, pid:%d\n", __func__,
	       proc->is_frozen, alloc->pid, pid);

	entry = kmalloc(sizeof(*entry), GFP_ATOMIC);
	if (!entry) {
		pr_err("%s: alloc memory failed.\n", __func__);
		return;
	}

	entry->info.alloc_pid = alloc->pid;
	entry->info.pid = pid;

	spin_lock(&spam_info_lock);
	if (spam_info_list_cnt >= SPAM_INFO_LIST_MAX) {
		spin_unlock(&spam_info_lock);
		kfree(entry);
		wake_up_interruptible(&spam_wait_head);
		pr_err("%s: The list was full.\n", __func__);
	} else {
		spam_info_list_cnt++;
		list_add(&entry->list, &spam_info_list);
		spin_unlock(&spam_info_lock);
		wake_up_interruptible(&spam_wait_head);
	}
}

static void android_vh_binder_ioctl_handler(void *unused, unsigned int cmd,
					    int *ret)
{
	if (cmd == BINDER_GET_ONEWAY_SPAM_INFO)
		*ret = 1;
}

static int __init binder_info_init(void)
{
	wait_spam_info = binder_ioctl_wait_for_spam_info;

	register_trace_android_vh_binder_alloc(wake_up_spam_info, NULL);
	register_trace_android_vh_binder_ioctl(android_vh_binder_ioctl_handler, NULL);

	return 0;
}

module_init(binder_info_init);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Meizu Binder Info Driver");
