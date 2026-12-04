// SPDX-License-Identifier: GPL-2.0
/*
 * mz_task_overtime.c - reconstructed from vendor_dlkm/mz_task_overtime.ko
 *
 * Meizu "abnormal task detection" (ATD) helper.  A vendor hook on
 * android_vh_account_task_time records one sample per (CPU, tick) of the task
 * being accounted into a per-CPU ring buffer.  A delayed work item periodically
 * folds the samples into a per-PID accumulator, flags the PIDs whose average
 * frequency/load exceed the configured threshold, and publishes them through
 * /proc/atd/abnormal_task.
 *
 * Facts recovered from the ROM module (names taken verbatim from .symtab/.BTF):
 *
 *   struct task_time / kernel_task_overtime / acct_tasktime / abnormal_tsk_info
 *   static bool busying
 *   static int cputime_one_jiffy
 *   static struct kernel_task_overtime ktask_overtime[8]
 *   static struct acct_tasktime *tasktimes          (vzalloc, 0x8000 entries)
 *   static struct proc_dir_entry *atd
 *   static struct workqueue_struct *queue
 *   static unsigned long last
 *   static struct delayed_work work
 *   static raw_spinlock_t atd_lock
 *   static int atd_count
 *   static struct abnormal_tsk_info task_info[0x800]
 *   static int sysctl_atd_freq
 *   static int sysctl_atd_enable = 1                (.data)
 *
 * Evidence for every instruction below is in
 * 07-verify/REBUILD-mz_task_overtime.md.
 */

#include <linux/cred.h>
#include <linux/cpufreq.h>
#include <linux/highuid.h>
#include <linux/jiffies.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/proc_fs.h>
#include <linux/sched.h>
#include <linux/sched/cputime.h>
#include <linux/seq_file.h>
#include <linux/spinlock.h>
#include <linux/string.h>
#include <linux/timekeeping.h>
#include <linux/types.h>
#include <linux/uaccess.h>
#include <linux/vmalloc.h>
#include <linux/workqueue.h>

#include <trace/hooks/sched.h>

/* struct rq (rq->idle) is defined here; the ROM module is an in-tree build. */
#include <kernel/sched/sched.h>

#define OVERTIME_ENTRIES	45000	/* samples kept per CPU (180 s @ 250 Hz) */
#define TRACKED_PIDS		0x8000	/* tasktimes[] entries */
#define ABNORMAL_SLOTS		0x800	/* task_info[] entries */
#define OVERTIME_CPUS		8	/* ktask_overtime[] entries */
#define PERIOD_SECONDS		180	/* delayed work period */

struct task_time {
	pid_t pid;
	pid_t uid;
	u32 freq;
	u32 load;
	u64 exec_start;
	u64 end;
	u64 delta;
	char comm[TASK_COMM_LEN];
};

struct kernel_task_overtime {
	unsigned int idx;
	struct task_time task[OVERTIME_ENTRIES];
};

struct acct_tasktime {
	pid_t uid;
	u64 count;
	u64 sum_load;
	u64 sum_freq;
	char comm[TASK_COMM_LEN];
};

struct abnormal_tsk_info {
	int pid;
	int uid;
	char comm[TASK_COMM_LEN];
	u64 runtime;
	u32 avg_freq;
	u32 avg_load;
	long date;
};

static bool busying;
static int cputime_one_jiffy;
static struct kernel_task_overtime ktask_overtime[OVERTIME_CPUS];
static struct acct_tasktime *tasktimes;
static struct proc_dir_entry *atd;
static struct workqueue_struct *queue;
static unsigned long last;
static struct delayed_work work;
static DEFINE_RAW_SPINLOCK(atd_lock);
static int atd_count;
static struct abnormal_tsk_info task_info[ABNORMAL_SLOTS];
static int sysctl_atd_freq;
static int sysctl_atd_enable = 1;

static ssize_t data_to_user(char __user *buff, size_t count, loff_t *off,
			    char *format_str, int len);
static int tsk_show(struct seq_file *m, void *v);

/*
 * Vendor hook: account one tick of @task.  The sample is dropped for the idle
 * task, while a delayed work is folding the rings (busying), or when the
 * feature is off.  The per-CPU ring index is kept modulo OVERTIME_ENTRIES.
 */
void get_task_time_handler(void *data, struct task_struct *task, struct rq *rq,
			   int tick, int num)
{
	int cpu = task_cpu(task);
	unsigned int idx;
	uid_t uid;

	if (!task || !rq)
		return;
	if (!sysctl_atd_enable)
		return;
	if (rq->idle == task)
		return;
	if (busying)
		return;

	if (!cputime_one_jiffy)
		cputime_one_jiffy = nsecs_to_jiffies(NSEC_PER_SEC / HZ);

	idx = ktask_overtime[cpu].idx % OVERTIME_ENTRIES;
	ktask_overtime[cpu].task[idx].pid = task->pid;

	uid = task_uid(task).val;
	if (uid == (uid_t)-1)
		uid = overflowuid;

	ktask_overtime[cpu].task[idx].uid = uid;
	ktask_overtime[cpu].task[idx].freq = cpufreq_quick_get(cpu);
	ktask_overtime[cpu].task[idx].load = READ_ONCE(task->se.avg.util_avg);
	ktask_overtime[cpu].task[idx].exec_start =
		jiffies - (long)cputime_one_jiffy;
	ktask_overtime[cpu].task[idx].end = jiffies;
	memcpy(ktask_overtime[cpu].task[idx].comm, task->comm, TASK_COMM_LEN);
	ktask_overtime[cpu].idx = idx + 1;
}

/*
 * Fold every sample whose [exec_start, end] window lies inside [start, end]
 * into the per-PID accumulator.
 */
void handle_func(u64 start, u64 end)
{
	struct acct_tasktime *acct;
	pid_t pid;
	int cpu;
	int i;

	busying = true;
	for (cpu = 0; cpu < OVERTIME_CPUS; cpu++) {
		for (i = 0; i < OVERTIME_ENTRIES; i++) {
			pid = ktask_overtime[cpu].task[i].pid;
			if (pid <= 0 || pid >= TRACKED_PIDS)
				continue;
			if (ktask_overtime[cpu].task[i].exec_start < start)
				continue;
			if (ktask_overtime[cpu].task[i].end > end)
				continue;

			acct = &tasktimes[pid];
			acct->uid = ktask_overtime[cpu].task[i].uid;
			acct->sum_freq += ktask_overtime[cpu].task[i].freq;
			acct->sum_load += ktask_overtime[cpu].task[i].load;
			acct->count++;
			memcpy(acct->comm, ktask_overtime[cpu].task[i].comm,
			       TASK_COMM_LEN);
		}
	}
	busying = false;
}

static void delayed_work_func(struct work_struct *work)
{
	struct abnormal_tsk_info *info;
	struct acct_tasktime *acct;
	struct timespec64 ts;
	unsigned long now = jiffies;
	unsigned long flags;
	int count;
	int i;

	if (tasktimes) {
		memset(tasktimes, 0, sizeof(*tasktimes) * TRACKED_PIDS);
	} else {
		tasktimes = vzalloc(sizeof(*tasktimes) * TRACKED_PIDS);
		if (!tasktimes) {
			pr_err("vmalloc failed\n");
			goto out;
		}
	}

	handle_func(last, now);

	for (i = 0; i < TRACKED_PIDS; i++) {
		acct = &tasktimes[i];
		if (acct->count / 8 < 1125)
			continue;
		if (acct->sum_freq / acct->count < sysctl_atd_freq ||
		    !sysctl_atd_enable)
			continue;

		raw_spin_lock_irqsave(&atd_lock, flags);
		count = atd_count;
		info = &task_info[count];
		ktime_get_boottime_ts64(&ts);
		info->pid = i;
		info->uid = acct->uid;
		info->runtime = jiffies_to_msecs(acct->count);
		info->avg_freq = acct->sum_freq / acct->count;
		info->avg_load = acct->sum_load / acct->count;
		memcpy(info->comm, acct->comm, TASK_COMM_LEN);
		info->date = ts.tv_sec * MSEC_PER_SEC + ts.tv_nsec / NSEC_PER_MSEC;
		atd_count = (atd_count + 1) % ABNORMAL_SLOTS;
		raw_spin_unlock_irqrestore(&atd_lock, flags);

		pr_info("[task_overtime] comm %s, pid %d, runtime %llums, avg_freq %lu, avg_load %lu, date %llu, period %ds\n",
			info->comm, info->pid, info->runtime, info->avg_freq,
			info->avg_load, info->date, PERIOD_SECONDS);
	}

out:
	queue_delayed_work(queue, to_delayed_work(work), PERIOD_SECONDS * HZ);
	last = jiffies;
}

static int tsk_open(struct inode *inode, struct file *file)
{
	return single_open(file, tsk_show, NULL);
}

static int tsk_show(struct seq_file *m, void *v)
{
	struct abnormal_tsk_info *info;
	unsigned long flags;
	int i;

	seq_printf(m, "%s\t%-16s\t%-10s\t%-10s\t%-10s\t%-10s\n",
		   "pid", "comm", "exec_time", "avg_freq", "avg_load", "ts");
	raw_spin_lock_irqsave(&atd_lock, flags);
	for (i = 0; i < atd_count; i++) {
		info = &task_info[i];
		seq_printf(m, "%-5d\t%-16s\t%-10d\t%-10d\t%-10d\t%-10d\n",
			   info->pid, info->comm, info->runtime, info->avg_freq,
			   info->avg_load, info->date);
	}
	raw_spin_unlock_irqrestore(&atd_lock, flags);

	return 0;
}

static ssize_t proc_enable_read(struct file *filp, char __user *buff,
				size_t count, loff_t *off)
{
	char buf[16];
	int len;

	len = sprintf(buf, "%d\n", sysctl_atd_enable);
	return data_to_user(buff, count, off, buf, len);
}

static ssize_t proc_enable_write(struct file *file, const char __user *buf,
				 size_t count, loff_t *ppos)
{
	char tmp[13];
	size_t len = count < sizeof(tmp) - 1 ? count : sizeof(tmp) - 1;
	int ret;

	if (copy_from_user(tmp, buf, len))
		return -EFAULT;

	ret = kstrtouint(strim(tmp), 0, &sysctl_atd_enable);

	return ret ? ret : len;
}

static ssize_t data_to_user(char __user *buff, size_t count, loff_t *off,
			    char *format_str, int len)
{
	ssize_t ret;
	ssize_t length;

	length = (len > *off) ? (int)(len - *off) : 0;
	if (length > count)
		length = count;

	ret = copy_to_user(buff, format_str, length);
	if (ret)
		return -EFAULT;

	*off += length;
	return length;
}

static ssize_t proc_freq_read(struct file *flip, char __user *buff,
			      size_t count, loff_t *off)
{
	char buf[16];
	int len;

	len = sprintf(buf, "%d\n", sysctl_atd_freq);
	return data_to_user(buff, count, off, buf, len);
}

static ssize_t proc_freq_write(struct file *file, const char __user *buf,
			       size_t count, loff_t *ppos)
{
	char tmp[13];
	size_t len = count < sizeof(tmp) - 1 ? count : sizeof(tmp) - 1;
	int ret;

	if (copy_from_user(tmp, buf, len))
		return -EFAULT;

	ret = kstrtouint(strim(tmp), 0, &sysctl_atd_freq);

	return ret ? ret : len;
}

static const struct proc_ops tsk_proc_fops = {
	.proc_open = tsk_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static const struct proc_ops atd_enable_proc_fops = {
	.proc_read = proc_enable_read,
	.proc_write = proc_enable_write,
	.proc_lseek = default_llseek,
};

static const struct proc_ops atd_freq_proc_fops = {
	.proc_read = proc_freq_read,
	.proc_write = proc_freq_write,
	.proc_lseek = default_llseek,
};

static int __init mz_task_overtime_init(void)
{
	int ret;

	ret = register_trace_android_vh_account_task_time(
		get_task_time_handler, NULL);
	if (ret) {
		pr_err(" ATD: register vendor hook failed!\n");
		return ret;
	}

	atd = proc_mkdir("atd", NULL);
	if (!atd) {
		pr_err("can't create atd dir\n");
		goto out_dir;
	}

	if (!proc_create("abnormal_task", 0, atd, &tsk_proc_fops)) {
		pr_err("create abnormal_task proc failed\n");
		goto out_abnormal;
	}
	if (!proc_create("atd_enable", 0, atd, &atd_enable_proc_fops)) {
		pr_err("create atd_enable proc failed\n");
		goto out_abnormal;
	}
	if (!proc_create("atd_freq", 0, atd, &atd_freq_proc_fops)) {
		pr_err("create atd_freq proc failed\n");
		goto out_abnormal;
	}

	queue = create_workqueue("detect_abnormal_task");
	if (!queue) {
		pr_err("create workqueue failed!\n");
		goto out_abnormal;
	}

	last = ktime_get();
	INIT_DELAYED_WORK(&work, delayed_work_func);
	queue_delayed_work(queue, &work, PERIOD_SECONDS * HZ);

	return 0;

out_abnormal:
	remove_proc_entry("abnormal_task", NULL);
out_dir:
	remove_proc_entry("atd", NULL);

	return -ENOENT;
}

static void __exit mz_task_overtime_exit(void)
{
	unregister_trace_android_vh_account_task_time(get_task_time_handler,
						      NULL);
	vfree(tasktimes);
	if (atd) {
		remove_proc_entry("atd", NULL);
		atd = NULL;
	}
}

module_init(mz_task_overtime_init);
module_exit(mz_task_overtime_exit);

MODULE_LICENSE("GPL v2");
