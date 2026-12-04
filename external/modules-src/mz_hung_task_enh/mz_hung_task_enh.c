// SPDX-License-Identifier: GPL-2.0
/*
 * mz_hung_task_enh - Meizu "hung task enhancement" vendor hook module.
 *
 * Reconstructed from the vendor mz_hung_task_enh.ko (ROM image; BTF + objdump
 * + strings).  The Meizu module is a fork of the in-tree QCOM driver
 * drivers/soc/qcom/hung_task_enh.c (still present in this kernel tree): the
 * two hooks and the ctl_table plumbing are the same, the per-task
 * walt_task_struct::hung_detect_status whitelist/blacklist switch was replaced
 * by a global monitor list of 16 byte task names plus two sysctls.
 *
 * The module registers two probes on the Android vendor hooks that
 * kernel/hung_task.c calls from check_hung_uninterruptible_tasks():
 *
 *   android_vh_check_uninterrupt_tasks(t, timeout, &need_check)
 *     Called for every task of the system.  It can veto the hung task check
 *     for that task by clearing *need_check (monitor list), and it counts the
 *     tasks that are in iowait and have not been switched in for longer than
 *     timeout * HZ.
 *
 *   android_vh_check_uninterrupt_tasks_done(NULL)
 *     Called once after the task walk.  If too many tasks were counted in too
 *     many consecutive rounds it panics the device.
 *
 * A sysctl directory "mz_hung_task_enh" is created with three files:
 *   max_iowait_timeout_cnt, max_iowait_task_cnt  (int, 0644)
 *   monitorlist                                  (string, 0644)
 * The monitorlist is a comma separated task-name list that is expanded into
 * 16 byte fixed slots (whitetmplist) on every write.
 */

#include <linux/init.h>
#include <linux/jiffies.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/sched.h>
#include <linux/string.h>
#include <linux/sysctl.h>
#include <linux/tracepoint.h>
#include <linux/types.h>

#include <trace/hooks/hung_task.h>

#define MZ_IOWAIT_TASK_MAX	20
#define MZ_TASK_NAME_LEN	16
#define MZ_MONITORLIST_LEN	400
#define MZ_IOWAIT_TASK_DEFAULT	5
#define MZ_IOWAIT_PRIO		9

struct hung_task_enh_data {
	int curr_iowait_task_cnt;
	int max_iowait_task_cnt;
	int curr_iowait_timeout_cnt;
	int max_iowait_timeout_cnt;
	struct ctl_table_header *ctl_table_hdr;
};

/*
 * All three objects are static (LOCAL in the vendor symtab), which is why
 * every reference to them is a section+addend relocation instead of a named
 * symbol reference.
 */
static struct hung_task_enh_data hung_task_enh;
static char whitelist[MZ_MONITORLIST_LEN];
static char whitetmplist[MZ_IOWAIT_TASK_MAX][MZ_TASK_NAME_LEN];

void mz_before_check_tasks(void *ignore, struct task_struct *t,
			   unsigned long timeout, bool *need_check)
{
	int i;

	for (i = 0; i < MZ_IOWAIT_TASK_MAX; i++)
		if (!strncmp(t->comm, whitetmplist[i], MZ_TASK_NAME_LEN)) {
			printk("3%s in blacklist. ignore\n", whitetmplist[i]);
			break;
		}

	if (i < MZ_IOWAIT_TASK_MAX) {
		*need_check = false;
		printk("6:hung_task_en ignore %s:%d.\n", t->comm, t->pid);
		return;
	}

	*need_check = true;

	if (unlikely(t->in_iowait) &&
	    (t->__state == TASK_UNINTERRUPTIBLE ||
	     t->__state == TASK_STOPPED ||
	     t->__state == __TASK_TRACED) &&
	    t->last_switch_time != 0 &&
	    time_is_before_jiffies(t->last_switch_time + timeout * HZ) &&
	    (t->mm != NULL && t == t->group_leader))
		hung_task_enh.curr_iowait_task_cnt++;
}

void mz_check_tasks_done(void *ignore, void *extra)
{
	hung_task_enh.curr_iowait_timeout_cnt =
		hung_task_enh.curr_iowait_task_cnt < hung_task_enh.max_iowait_task_cnt ?
		0 : hung_task_enh.curr_iowait_timeout_cnt + 1;

	if (hung_task_enh.max_iowait_timeout_cnt &&
	    hung_task_enh.curr_iowait_timeout_cnt >=
			hung_task_enh.max_iowait_timeout_cnt)
		panic("Detect IO wait too long time for multiple tasks!\n");

	hung_task_enh.curr_iowait_task_cnt = 0;
}

static int proc_dostring_whitelist(struct ctl_table *table, int write,
				   void *buffer, size_t *lenp, loff_t *ppos)
{
	char buf[MZ_MONITORLIST_LEN];
	char *p;
	char *token;
	int ret;
	int i;

	memset(buf, 0, sizeof(buf));
	p = buf;

	ret = proc_dostring(table, write, buffer, lenp, ppos);
	if (ret) {
		printk("3hung_taskset whitelist failed %d\n", ret);
		return ret;
	}

	if (!write)
		goto out;

	strncpy(buf, whitelist, sizeof(buf));
	memset(whitetmplist, 0, sizeof(whitetmplist));

	i = 0;
	while (p) {
		token = strsep(&p, ",");
		if (!token || !*token)
			continue;

		strncpy(whitetmplist[i], token, MZ_TASK_NAME_LEN);
		printk(KERN_ERR "whitelist %s\n", whitetmplist[i]);

		if (i < MZ_IOWAIT_TASK_MAX - 1) {
			i++;
			continue;
		}

		printk(KERN_INFO "The process list cannot exceed %d\n",
		       MZ_IOWAIT_TASK_MAX);
		break;
	}

out:
	printk("3set whitelist %s\n", whitelist);
	return ret;
}

/*
 * The two ctl tables are defined *after* the functions on purpose.  clang
 * emits functions into .text in order of first reference, and hung_task_table
 * takes the address of proc_dostring_whitelist(); defining the tables first
 * would place proc_dostring_whitelist at .text+0x4 instead of behind the two
 * hooks, which is not the ROM layout (ROM: mz_before_check_tasks,
 * mz_check_tasks_done, proc_dostring_whitelist).
 */
extern struct ctl_table hung_task_base_table[];

int __init init_module(void)
{
	int ret;

	hung_task_enh.max_iowait_task_cnt = MZ_IOWAIT_TASK_DEFAULT;

	ret = register_trace_prio_android_vh_check_uninterrupt_tasks(
		mz_before_check_tasks, NULL, MZ_IOWAIT_PRIO);
	if (ret)
		return ret;

	ret = register_trace_android_vh_check_uninterrupt_tasks_done(
		mz_check_tasks_done, NULL);
	if (ret) {
		unregister_trace_android_vh_check_uninterrupt_tasks(
			mz_before_check_tasks, NULL);
		return ret;
	}

	hung_task_enh.ctl_table_hdr = register_sysctl_table(hung_task_base_table);
	if (!hung_task_enh.ctl_table_hdr) {
		unregister_trace_android_vh_check_uninterrupt_tasks(
			mz_before_check_tasks, NULL);
		unregister_trace_android_vh_check_uninterrupt_tasks_done(
			mz_check_tasks_done, NULL);
		return -ENOMEM;
	}

	return 0;
}

void __exit cleanup_module(void)
{
	unregister_sysctl_table(hung_task_enh.ctl_table_hdr);

	unregister_trace_android_vh_check_uninterrupt_tasks(
		mz_before_check_tasks, NULL);
	unregister_trace_android_vh_check_uninterrupt_tasks_done(
		mz_check_tasks_done, NULL);
}

/*
 * Both tables are non-static in the vendor symtab (GLOBAL OBJECT), so their
 * addresses appear as named-symbol relocations.
 */
struct ctl_table hung_task_table[] = {
	{
		.procname	= "max_iowait_timeout_cnt",
		.data		= &hung_task_enh.max_iowait_timeout_cnt,
		.maxlen		= sizeof(int),
		.mode		= 0644,
		.proc_handler	= proc_dointvec_minmax,
		.extra1		= (void *)&sysctl_vals[0],
		.extra2		= (void *)&sysctl_vals[6],
	},
	{
		.procname	= "max_iowait_task_cnt",
		.data		= &hung_task_enh.max_iowait_task_cnt,
		.maxlen		= sizeof(int),
		.mode		= 0644,
		.proc_handler	= proc_dointvec_minmax,
		.extra1		= (void *)&sysctl_vals[1],
		.extra2		= (void *)&sysctl_vals[6],
	},
	{
		.procname	= "monitorlist",
		.data		= whitelist,
		.maxlen		= MZ_MONITORLIST_LEN,
		.mode		= 0644,
		.proc_handler	= proc_dostring_whitelist,
	},
	{ }
};

struct ctl_table hung_task_base_table[] = {
	{
		.procname	= "mz_hung_task_enh",
		.mode		= 0555,
		.child		= hung_task_table,
	},
	{ }
};

/*
 * The ROM was built with LTO, which folds the alias created by
 * module_init()/module_exit() into the aliasee; this tree is not.  Open-code
 * the two non-alias parts of the macros so the symtab stays identical.
 */
static inline initcall_t __maybe_unused __inittest(void)
{
	return init_module;
}

static inline exitcall_t __maybe_unused __exittest(void)
{
	return cleanup_module;
}

___ADDRESSABLE(init_module, __initdata);
___ADDRESSABLE(cleanup_module, __exitdata);

MODULE_DESCRIPTION("mz Hung Task Enhancement");
MODULE_LICENSE("GPL v2");
