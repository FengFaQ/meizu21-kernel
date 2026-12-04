// SPDX-License-Identifier: GPL-2.0
/*
 * procs_load - process CPU usage statistics for power.
 *
 * Reconstructed from the vendor procs_load.ko (ROM only; no source
 * released).  Layout, string literals, printk levels and the exported
 * ABI follow the ROM byte for byte where the compiler allows.
 */
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/sched.h>
#include <linux/sched/signal.h>
#include <linux/kernel_stat.h>
#include <linux/sort.h>
#include <linux/vmalloc.h>
#include <linux/ktime.h>
#include <linux/cpumask.h>
#include <linux/tick.h>
#include <linux/spinlock.h>
#include <linux/string.h>

/* 128 KiB per task buffer, 32 bytes per entry => 4096 tasks */
#define PCU_BUF_SIZE		(128 * 1024)
#define PCU_MAX_TASKS		(PCU_BUF_SIZE / sizeof(struct task_info))
#define PCU_TOP_N		5
#define PCU_MIN_WINDOW_NS	1000000000ULL
#define PCU_MAX_TASK_NS		(600ULL * NSEC_PER_SEC)

struct task_info {
	u64 sum_exec;
	pid_t pid;
	char comm[TASK_COMM_LEN];
};

struct procs_cpu_usage {
	struct task_info *curr_tasks;
	int curr_num;
	struct task_info *last_tasks;
	int last_num;
	struct task_info *rank_tasks;
	int rank_num;
	ktime_t last_win_start;
	struct kernel_cpustat last_cpustat;
	spinlock_t lock;
};

static int n_rank;
struct task_info *temp_tasks;
struct procs_cpu_usage g_pcu;

static int top_process_show(void);
static int cmp_tasks(const void *a, const void *b);
static int procs_cpu_usage_show(struct seq_file *m, void *v);

int print_cpu_usage(void)
{
	struct task_info *info;
	int i;

	if (top_process_show()) {
		printk(KERN_ERR "[top5_usage] top_process_show get fail!\n");
		return -EAGAIN;
	}

	for (i = 0; i < n_rank; i++) {
		info = &temp_tasks[i];
		printk(KERN_INFO "[top5_usage] %d,%s,%d\n",
		       info->pid, info->comm, info->sum_exec);
	}

	return 0;
}
EXPORT_SYMBOL(print_cpu_usage);

static int top_process_show(void)
{
	struct task_info *info, *tmp;
	struct task_struct *p, *t;
	u64 cpustat[NR_STATS];
	u64 window, total, diff;
	ktime_t now, spent;
	int cpu, idx, i, j, n = 0, rank = 0, curr_num;

	spin_lock(&g_pcu.lock);

	now = ktime_get();
	window = now - g_pcu.last_win_start;
	if (window < PCU_MIN_WINDOW_NS) {
		printk(KERN_WARNING "window time too short: %lld ms.",
		       (u32)window / NSEC_PER_MSEC);
		spin_unlock(&g_pcu.lock);
		return -EAGAIN;
	}
	g_pcu.last_win_start = now;

	memset(cpustat, 0, sizeof(cpustat));
	for_each_possible_cpu(cpu) {
		for (idx = 0; idx < NR_STATS; idx++) {
			u64 val;

			if (idx == CPUTIME_IDLE) {
				if (cpu_online(cpu)) {
					val = get_cpu_idle_time_us(cpu, NULL);
					if (val != (u64)-1) {
						cpustat[idx] += val * NSEC_PER_USEC;
						continue;
					}
				}
				val = kcpustat_cpu(cpu).cpustat[idx];
			} else if (idx == CPUTIME_IOWAIT) {
				if (cpu_online(cpu)) {
					val = get_cpu_iowait_time_us(cpu, NULL);
					if (val != (u64)-1) {
						cpustat[idx] += val * NSEC_PER_USEC;
						continue;
					}
				}
				val = kcpustat_cpu(cpu).cpustat[idx];
			} else {
				val = kcpustat_cpu(cpu).cpustat[idx];
			}
			cpustat[idx] += val;
		}
	}

	for_each_process(p) {
		u64 sum = 0;

		for_each_thread(p, t)
			sum += t->se.sum_exec_runtime;
		info = &g_pcu.curr_tasks[n];
		info->sum_exec = sum;
		info->pid = p->pid;
		strcpy(info->comm, p->comm);
		n++;
		if (n >= PCU_MAX_TASKS)
			break;
	}
	g_pcu.curr_num = n;
	curr_num = g_pcu.curr_num;

	if (g_pcu.last_num >= 1) {
		for (i = 0; i < g_pcu.last_num; i++) {
			for (j = 0; j < curr_num; j++)
				if (g_pcu.curr_tasks[j].pid ==
				    g_pcu.last_tasks[i].pid)
					break;
			if (j == curr_num)
				continue;
			diff = g_pcu.curr_tasks[j].sum_exec -
				g_pcu.last_tasks[i].sum_exec;
			if (!diff || diff >= PCU_MAX_TASK_NS)
				continue;
			g_pcu.rank_tasks[rank] = g_pcu.last_tasks[i];
			g_pcu.rank_tasks[rank].sum_exec = diff;
			rank++;
		}
	}
	g_pcu.rank_num = rank;

	sort(g_pcu.rank_tasks, g_pcu.rank_num, sizeof(struct task_info),
	     cmp_tasks, NULL);

	n_rank = min(g_pcu.rank_num, PCU_TOP_N);
	if (n_rank >= 1) {
		total = 0;
		for (i = 0; i < NR_STATS; i++)
			total += cpustat[i] - g_pcu.last_cpustat.cpustat[i];
		total /= num_possible_cpus();

		for (i = 0; i < n_rank; i++) {
			temp_tasks[i].pid = g_pcu.rank_tasks[i].pid;
			temp_tasks[i].sum_exec =
				g_pcu.rank_tasks[i].sum_exec * 100 / total;
			strncpy(temp_tasks[i].comm, g_pcu.rank_tasks[i].comm,
				TASK_COMM_LEN);
		}
	}

	g_pcu.last_num = g_pcu.curr_num;
	g_pcu.curr_num = 0;
	g_pcu.rank_num = 0;
	tmp = g_pcu.curr_tasks;
	g_pcu.curr_tasks = g_pcu.last_tasks;
	g_pcu.last_tasks = tmp;
	memcpy(&g_pcu.last_cpustat, cpustat, sizeof(cpustat));

	spent = ktime_get() - now;
	spin_unlock(&g_pcu.lock);

	printk(KERN_INFO "spent time: %lld us, window time: %lld ms\n",
	       spent / NSEC_PER_USEC, window / NSEC_PER_MSEC);

	return 0;
}

static int cmp_tasks(const void *a, const void *b)
{
	const struct task_info *ta = a;
	const struct task_info *tb = b;

	return ta->sum_exec > tb->sum_exec ? -1 : ta->sum_exec < tb->sum_exec;
}

static int procs_cpu_usage_open(struct inode *inode, struct file *filp)
{
	return single_open(filp, procs_cpu_usage_show, inode->i_private);
}

static int procs_cpu_usage_show(struct seq_file *m, void *v)
{
	struct task_info *info;
	int i;

	if (top_process_show()) {
		printk(KERN_ERR "[top5_usage] top_process_show get fail!\n");
		return -EAGAIN;
	}

	seq_printf(m, "%s\t\t%s\t\t%s\n", "PID", "[CPU%]", "COMM");
	for (i = 0; i < n_rank; i++) {
		info = &temp_tasks[i];
		seq_printf(m, "%d\t\t%d\t\t%s\n",
			   info->pid, info->sum_exec, info->comm);
	}

	return 0;
}

static struct proc_ops procs_cpu_usage_fops = {
	.proc_open	= procs_cpu_usage_open,
	.proc_read	= seq_read,
	.proc_lseek	= seq_lseek,
	.proc_release	= single_release,
};

static int __init procs_cpu_usage_init(void)
{
	struct proc_dir_entry *dir;

	g_pcu.curr_tasks = vmalloc(PCU_BUF_SIZE);
	if (!g_pcu.curr_tasks) {
		printk(KERN_ERR "%s: failed to malloc curr_tasks buffer.\n",
		       __func__);
		return -ENOMEM;
	}
	g_pcu.last_tasks = vmalloc(PCU_BUF_SIZE);
	if (!g_pcu.last_tasks) {
		printk(KERN_ERR "%s: failed to malloc last_tasks buffer.\n",
		       __func__);
		goto free_curr;
	}
	g_pcu.rank_tasks = vmalloc(PCU_BUF_SIZE);
	if (!g_pcu.rank_tasks) {
		printk(KERN_ERR "%s: failed to malloc rank_tasks buffer.\n",
		       __func__);
		goto free_last;
	}
	spin_lock_init(&g_pcu.lock);
	g_pcu.curr_num = 0;
	g_pcu.last_num = 0;
	g_pcu.rank_num = 0;

	temp_tasks = vmalloc(PCU_BUF_SIZE);
	if (!temp_tasks) {
		printk(KERN_ERR "%s: failed to malloc temp_tasks buffer.\n",
		       __func__);
		goto free_temp;
	}

	dir = proc_mkdir("meizu_power", NULL);
	if (!dir) {
		printk(KERN_ERR "%s: failed to create meizu_power directory.\n",
		       __func__);
		goto free_all;
	}

	proc_create("top_process", 0444, dir, &procs_cpu_usage_fops);

	return 0;

free_all:
	vfree(g_pcu.rank_tasks);
free_temp:
	vfree(temp_tasks);
free_last:
	vfree(g_pcu.last_tasks);
free_curr:
	vfree(g_pcu.curr_tasks);
	return -ENOMEM;
}
module_init(procs_cpu_usage_init);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("process cpu usage stats for power");
