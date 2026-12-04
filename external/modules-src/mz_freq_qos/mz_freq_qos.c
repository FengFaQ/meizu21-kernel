// SPDX-License-Identifier: GPL-2.0
/*
 * mz_freq_qos.c - reconstructed from vendor_ramdisk/lib/modules/mz_freq_qos.ko
 *
 * Meizu freq-QoS tracer.  It hooks the three android vendor tracepoints of
 * kernel/power/qos.c (android_vh_freq_qos_add/update/remove_request) and keeps,
 * per freq_qos_request, a small ring of recent requests (pid/tgid/comm/freq/
 * time) plus the symbol of the caller that created it.  The data is exposed
 * through /proc/mz_freq_qos/{all,all_no_proc,valid,valid_no_proc,log,systrace_en}
 * and re-emitted as clock_set_rate trace events ("systrace").
 *
 * Names below are taken verbatim from the ROM .symtab / .BTF / strings:
 *
 *   _mz_pm_qos_lock, d_mz_freq_qos, qos_recrods_fifo, qos_fifo_lock (GLOBAL .bss)
 *   oem_list_lock, freq_qos_systrace_enabled, kallsyms_lookup_name_sym,
 *   qos_open_flag, freq_qos_idx, qos_add_request.cnt, qos_update_request.cnt
 *   struct freq_qos_record, struct request_oem_mz, enum proc_type
 *   convert_source1_module_name.mappings (10), convert_source2_module_name.mappings (13)
 *
 * kallsyms_lookup_name() is not exported, so its address is recovered with a
 * short-lived kprobe on the symbol name; pm_qos_lock (static in qos.c) is then
 * looked up by name and used to walk the pm_qos constraint lists.
 *
 * Evidence for every instruction is in 07-verify/REBUILD-mz_freq_qos.md.
 */

#include <linux/atomic.h>
#include <linux/cpufreq.h>
#include <linux/kernel.h>
#include <linux/kfifo.h>
#include <linux/kprobes.h>
#include <linux/ktime.h>
#include <linux/list.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/pm_qos.h>
#include <linux/proc_fs.h>
#include <linux/rwlock.h>
#include <linux/sched.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/timekeeping.h>
#include <linux/tracepoint.h>

#include <trace/events/power.h>
#include <linux/uaccess.h>
#include <linux/wait.h>

#include <trace/hooks/power.h>

#define QOS_NAME_LEN		666
#define QOS_LOG_FIFO_LEN	512
#define QOS_OEM_FIFO_LEN	4
#define QOS_MZ_MAGIC		0x20230905

enum proc_type {
	TYPE_ALL = 0,
	TYPE_ALL_NO_PROC,
	TYPE_VALID,
	TYPE_VALID_NO_PROC,
};

struct request_oem_mz;

struct freq_qos_record {
	pid_t pid;
	pid_t tgid;
	char comm[TASK_COMM_LEN + 1];
	int freq;
	ktime_t kt;
	struct request_oem_mz *oem;
};

struct request_oem_mz {
	int qos_source_idx;
	int magic;
	unsigned long qos_source_retip0;
	unsigned long qos_source_retip1;
	char qos_source0[QOS_NAME_LEN];
	char qos_source1[QOS_NAME_LEN];
	unsigned int cpu;
	struct cpufreq_cpuinfo *cpuinfo;
	struct freq_qos_request *req;
	rwlock_t rwlock;
	unsigned long record_total;
	STRUCT_KFIFO_PTR(struct freq_qos_record) records_fifo;
	struct list_head node;
};

struct source_mapping {
	const char *orig;
	const char *readable;
};

/* Filled from the running kernel: static spinlock in kernel/power/qos.c. */
spinlock_t *_mz_pm_qos_lock;

struct proc_dir_entry *d_mz_freq_qos;
STRUCT_KFIFO_PTR(struct freq_qos_record) qos_recrods_fifo;
spinlock_t qos_fifo_lock;

static DECLARE_WAIT_QUEUE_HEAD(qos_wait);
static LIST_HEAD(oem_list);

static int freq_qos_systrace_enabled;
static spinlock_t oem_list_lock;
static unsigned long (*kallsyms_lookup_name_sym)(const char *name);
static bool qos_open_flag;
static atomic_t freq_qos_idx;

static int freq_qos_show(struct seq_file *m, void *v);

/*
 * LEGIT-STUB: the ROM body is exactly 8 B (`mov w0, #0; ret` at .text+0x46c,
 * byte-identical here).  A kprobe pre_handler that returns 0 is the intended
 * whole implementation: register_kprobe() has already resolved kp.addr, and
 * the handler only has to let the probe fire.
 */
static int _kallsyms_lookup_kprobe(struct kprobe *p, struct pt_regs *regs)
{
	return 0;
}

/*
 * "orig" is the symbol text produced by %pS/sprint_symbol() for the caller of
 * freq_qos_add_request(); map it to the module that owns the request.
 */
static __always_inline void convert_source1_module_name(char *orig,
					    char *readable)
{
	static const struct source_mapping mappings[] = {
		{ "input_boost_init [sched_walt]",		"walt_input_boost" },
		{ "init_freq_qos_request [sched_walt]",		"walt_qos" },
		{ "ufs_qcom_qos_init [ufs_qcom]",		"ufs_qcom" },
		{ "freq_qos_request_init [msm_performance]",	"perf-lock" },
		{ "cpufreq_cdev_register [qti_cpufreq_cdev]",	"thermal" },
		{ "cpufreq_online",				"policy_qos" },
		{ "__cpufreq_cooling_register",			"cooling" },
		{ "cc_cooling_probe [cpu_voltage_cooling]",	"cooling_qcom" },
		{ "[rmnet_shs]",				"rmnet_shs" },
		{ "wcn_freq_pm_qos_init",			"wcn_pm_qos" },
	};
	int i;

	if (!orig || !readable)
		return;

	for (i = 0; i < ARRAY_SIZE(mappings); i++) {
		if (strstr(orig, mappings[i].orig)) {
			strcpy(readable, mappings[i].readable);
			return;
		}
	}
	sprintf(readable, "raw- %s", orig);
}

static void convert_source2_module_name(char *orig, char *readable)
{
	static const struct source_mapping mappings[] = {
		{ "set_cpu_min_freq [msm_performance]",		"perf-lock" },
		{ "set_cpu_max_freq [msm_performance]",		"perf-lock" },
		{ "cb_thermal_boost_work [mz_thermal_boost]",	"mz_thermal" },
		{ "cpufreq_cdev_set_state [qti_cpufreq_cdev]",	"thermal" },
		{ "cd_reset_qos [mz_cpu_dancing]",		"cpu_dancing" },
		{ "cd_do_boundary_change_work [mz_cpu_dancing]", "cpu_dancing" },
		{ "ufs_qcom_cpufreq_dwork [ufs_qcom]",		"ufs_qcom" },
		{ "cpufreq_set_cur_state",			"cooling" },
		{ "store_scaling_min_freq",			"policy_qos" },
		{ "store_scaling_max_freq",			"policy_qos" },
		{ "update_policy_online [sched_walt]",		"walt_input_boost" },
		{ "__add_freq_qos_request [sched_walt]",	"walt_qos" },
		{ "[rmnet_shs]",				"rmnet_shs" },
	};
	int i;

	if (!orig || !readable)
		return;

	for (i = 0; i < ARRAY_SIZE(mappings); i++) {
		if (strstr(orig, mappings[i].orig)) {
			strcpy(readable, mappings[i].readable);
			return;
		}
	}
	sprintf(readable, "raw- %s", orig);
}

/* Ring helpers over the embedded struct __kfifo (records are 48 B). */
static __always_inline void qos_fifo_put(struct __kfifo *fifo,
				const struct freq_qos_record *rec)
{
	if (fifo->in - fifo->out > fifo->mask)
		fifo->out++;
	if (fifo->in - fifo->out > fifo->mask)
		return;
	memmove(fifo->data + (fifo->in & fifo->mask) * sizeof(*rec), rec,
		sizeof(*rec));
	smp_wmb();
	fifo->in++;
}

static __always_inline void qos_fifo_get(struct __kfifo *fifo,
				struct freq_qos_record *rec)
{
	*rec = *(struct freq_qos_record *)(fifo->data +
					   (fifo->out & fifo->mask) * sizeof(*rec));
	smp_wmb();
	fifo->out++;
}

static inline bool qos_fifo_empty(struct __kfifo *fifo)
{
	return fifo->in == fifo->out;
}

static struct request_oem_mz *qos_alloc_mz_oem(struct freq_qos_request *req)
{
	struct cpufreq_policy *policy;
	struct request_oem_mz *oem;
	int ret;

	policy = container_of(req->qos, struct cpufreq_policy, constraints);
	if (!freq_qos_systrace_enabled | !req->qos | !policy)
		return NULL;

	if (cpumask_first(policy->cpus) == nr_cpu_ids)
		return NULL;

	oem = kmalloc(sizeof(*oem), GFP_ATOMIC | __GFP_ZERO);
	if (!oem)
		return NULL;

	ret = kfifo_alloc(&oem->records_fifo, QOS_OEM_FIFO_LEN, GFP_ATOMIC);
	if (ret) {
		printk(KERN_ERR "mz_freq_qos: %s kfifo_alloc fail\n", __func__);
		kfree(oem);
		return NULL;
	}

	oem->cpu = policy->cpu;
	oem->cpuinfo = &policy->cpuinfo;
	rwlock_init(&oem->rwlock);

	return oem;
}

static void qos_systrace_print_req(struct request_oem_mz *oem, int value,
				   const char *qos_type)
{
	char buf[256];
	unsigned int freq;

	if (value < 0)
		freq = 0;
	else if (value < oem->cpuinfo->min_freq)
		freq = oem->cpuinfo->min_freq;
	else
		freq = min_t(unsigned int, value, oem->cpuinfo->max_freq);

	memset(buf, 0, sizeof(buf));
	if (trace_clock_set_rate_enabled()) {
		snprintf(buf, sizeof(buf), "policy-%u,%s-%s-%s\n", oem->cpu,
			 qos_type,
			 oem->req->type == FREQ_QOS_MIN ? "min" : "max",
			 oem->qos_source_retip0 ? oem->qos_source0 :
						  oem->qos_source1);
		trace_clock_set_rate(buf, freq, oem->cpu);
	}
}

static void qos_add_request(void *data, struct freq_constraints *qos,
			    struct freq_qos_request *req,
			    enum freq_qos_req_type type, int value, int ret)
{
	static int cnt;
	struct request_oem_mz *oem;
	char tmp[QOS_NAME_LEN];
	struct freq_qos_record rec = {0};
	char name[QOS_NAME_LEN] = {0};
	unsigned long flags;

	if (!req->qos)
		return;

	memset(tmp, 0, sizeof(tmp));
	snprintf(tmp, sizeof(tmp), "%pS", __builtin_return_address(1));
	if (strstr(tmp, "dev_pm_qos"))
		return;
	if (strstr(tmp, "_devfreq_"))
		return;
	if (strstr(tmp, "_test_"))
		return;

	memset(tmp, 0, sizeof(tmp));
	snprintf(tmp, sizeof(tmp), "%pS", __builtin_return_address(2));
	if (strstr(tmp, "dev_pm_qos"))
		return;
	if (strstr(tmp, "_devfreq_"))
		return;
	if (strstr(tmp, "_test_"))
		return;

	if (req->android_oem_data1) {
		printk(KERN_INFO "mz_freq_qos: %s not NULL, BUG\n", __func__);
		return;
	}

	oem = qos_alloc_mz_oem(req);
	if (!oem)
		return;

	oem->qos_source_retip0 = (unsigned long)__builtin_return_address(2);
	cnt++;
	memset(name, 0, sizeof(name));
	sprint_symbol_no_offset(name, oem->qos_source_retip0);
	convert_source1_module_name(name, oem->qos_source0);

	oem->qos_source_idx = atomic_inc_return(&freq_qos_idx);
	oem->magic = QOS_MZ_MAGIC;
	oem->req = req;
	req->android_oem_data1 = (u64)(unsigned long)oem;

	spin_lock_irqsave(&oem_list_lock, flags);
	list_add(&oem->node, &oem_list);
	spin_unlock_irqrestore(&oem_list_lock, flags);

	if (freq_qos_systrace_enabled)
		qos_systrace_print_req(oem, value, "A");

	write_lock(&oem->rwlock);
	oem->record_total++;
	rec.pid = current->pid;
	rec.tgid = current->tgid;
	strncpy(rec.comm, current->comm, TASK_COMM_LEN);
	rec.kt = ktime_get();
	rec.freq = value;
	rec.oem = oem;
	qos_fifo_put(&oem->records_fifo.kfifo, &rec);

	spin_lock(&qos_fifo_lock);
	qos_fifo_put(&qos_recrods_fifo.kfifo, &rec);
	spin_unlock(&qos_fifo_lock);

	if (qos_open_flag == true)
		wake_up_interruptible(&qos_wait);

	write_unlock(&oem->rwlock);
}

static void qos_update_request(void *data, struct freq_qos_request *req,
			       int value)
{
	static int cnt;
	struct request_oem_mz *oem;
	char name[QOS_NAME_LEN] = {0};
	struct freq_qos_record rec = {0};
	char tmp[QOS_NAME_LEN];
	unsigned long flags;

	oem = (void *)(unsigned long)req->android_oem_data1;
	if (!req->qos)
		return;

	memset(tmp, 0, sizeof(tmp));
	snprintf(tmp, sizeof(tmp), "%pS", __builtin_return_address(1));
	if (strstr(tmp, "dev_pm_qos"))
		return;
	if (strstr(tmp, "_devfreq_"))
		return;
	if (strstr(tmp, "_test_"))
		return;

	memset(tmp, 0, sizeof(tmp));
	snprintf(tmp, sizeof(tmp), "%pS", __builtin_return_address(2));
	if (strstr(tmp, "dev_pm_qos"))
		return;
	if (strstr(tmp, "_devfreq_"))
		return;
	if (strstr(tmp, "_test_"))
		return;

	if (!oem) {
		cnt++;
		oem = qos_alloc_mz_oem(req);
		if (!oem)
			return;

		oem->qos_source_retip1 =
			(unsigned long)__builtin_return_address(2);
		memset(name, 0, sizeof(name));
		sprint_symbol_no_offset(name, oem->qos_source_retip1);
		convert_source2_module_name(name, oem->qos_source1);

		oem->magic = QOS_MZ_MAGIC;
		oem->req = req;
		req->android_oem_data1 = (u64)(unsigned long)oem;

		spin_lock_irqsave(&oem_list_lock, flags);
		list_add(&oem->node, &oem_list);
		spin_unlock_irqrestore(&oem_list_lock, flags);
	}

	if (freq_qos_systrace_enabled)
		qos_systrace_print_req(oem, value, "U");

	write_lock(&oem->rwlock);
	oem->record_total++;
	rec.pid = current->pid;
	rec.tgid = current->tgid;
	strncpy(rec.comm, current->comm, TASK_COMM_LEN);
	rec.kt = ktime_get();
	rec.freq = value;
	rec.oem = oem;
	qos_fifo_put(&oem->records_fifo.kfifo, &rec);

	spin_lock(&qos_fifo_lock);
	qos_fifo_put(&qos_recrods_fifo.kfifo, &rec);
	spin_unlock(&qos_fifo_lock);

	if (qos_open_flag == true)
		wake_up_interruptible(&qos_wait);

	write_unlock(&oem->rwlock);
}

static void qos_remove_request(void *data, struct freq_qos_request *req)
{
	struct request_oem_mz *oem;
	unsigned long flags;

	oem = (void *)(unsigned long)req->android_oem_data1;
	if (!oem)
		return;

	if (freq_qos_systrace_enabled)
		qos_systrace_print_req(oem, -1, "R");

	if (oem->magic != QOS_MZ_MAGIC) {
		printk(KERN_ERR "mz_freq_qos: %s bad magic %#x req %pS\n",
		       __func__, oem->magic, req);
		return;
	}

	spin_lock_irqsave(&oem_list_lock, flags);
	list_del(&oem->node);
	spin_unlock_irqrestore(&oem_list_lock, flags);

	kfifo_free(&oem->records_fifo);
	kfree(oem);
	req->android_oem_data1 = 0;
}

void show_policy_pm_qos(struct cpufreq_policy *policy,
			struct pm_qos_constraints *qos,
			struct seq_file *m)
{
	struct freq_qos_request *req;
	struct freq_qos_record rec = {0};
	struct request_oem_mz *oem;
	struct timespec64 ts;
	unsigned long flags;
	int type = (int)(unsigned long)m->private;
	unsigned int end;
	unsigned int count;

	if (_mz_pm_qos_lock)
		spin_lock_irqsave(_mz_pm_qos_lock, flags);
	else
		printk(KERN_ERR "mz_freq_qos: MZL call %s is not available in this kernel\n",
		       "pm_qos_lock");

	plist_for_each_entry(req, &qos->list, pnode) {
		if ((type & ~1) == TYPE_VALID) {
			if (req->pnode.prio <= policy->cpuinfo.min_freq)
				continue;
			if (req->pnode.prio >= policy->cpuinfo.max_freq)
				continue;
		}

		oem = (void *)(unsigned long)req->android_oem_data1;
		if (!oem) {
			seq_printf(m, "\tmodules=[not-hooked] freq=%d\n",
				   req->pnode.prio);
			continue;
		}

		if (policy->cpu != oem->cpu)
			seq_printf(m,
				   "\t[Warning] policy cpu:%d != req cpu:%d\n",
				   policy->cpu, oem->cpu);

		seq_printf(m, "\tmodules=%s freq=%d\n",
			   oem->qos_source_retip0 ? oem->qos_source0 :
						    oem->qos_source1,
			   req->pnode.prio);

		if ((type & ~2) == TYPE_ALL_NO_PROC)
			continue;

		read_lock(&oem->rwlock);
		count = oem->records_fifo.kfifo.in -
			oem->records_fifo.kfifo.out;
		if (!count)
			goto unlock;

		seq_printf(m, "\t  process_info: last %d / %lu\n", count,
			   oem->record_total);

		end = oem->records_fifo.kfifo.out;
		while (!qos_fifo_empty(&oem->records_fifo.kfifo)) {
			qos_fifo_get(&oem->records_fifo.kfifo, &rec);
			ts = ns_to_timespec64(rec.kt);
			seq_printf(m,
				   "\t\t[%6lld.%06ld] %d/%s tgid:%d freq:%d\n",
				   ts.tv_sec, ts.tv_nsec / 1000, rec.pid,
				   rec.comm, rec.tgid, rec.freq);
		}
		oem->records_fifo.kfifo.out = end;

unlock:
		read_unlock(&oem->rwlock);
	}

	if (_mz_pm_qos_lock)
		spin_unlock_irqrestore(_mz_pm_qos_lock, flags);
	else
		printk(KERN_ERR "mz_freq_qos: MZL call %s is not available in this kernel\n",
		       "pm_qos_lock");
}

void show_policy_freq_qos(struct cpufreq_policy *policy, struct seq_file *m)
{
	int cpu;

	seq_printf(m, "============= policy-%d==================\n",
		   policy->cpu);
	seq_puts(m, "cpu:");
	for_each_cpu(cpu, policy->cpus)
		seq_printf(m, " %d", cpu);
	seq_puts(m, "\n");

	seq_printf(m, "policy-%d min:(%d)\n", policy->cpu,
		   policy->cpuinfo.min_freq);
	show_policy_pm_qos(policy, &policy->constraints.min_freq, m);

	seq_printf(m, "policy-%d max:(%d)\n", policy->cpu,
		   policy->cpuinfo.max_freq);
	show_policy_pm_qos(policy, &policy->constraints.max_freq, m);
}

void show_all_freq_qos(struct seq_file *m)
{
	struct cpufreq_policy *policy;
	int cpu;

	for_each_possible_cpu(cpu) {
		policy = cpufreq_cpu_get(cpu);
		if (!policy)
			continue;
		if (policy->cpu != cpu) {
			cpufreq_cpu_put(policy);
			continue;
		}
		show_policy_freq_qos(policy, m);
		cpufreq_cpu_put(policy);
	}
}

static int freq_qos_open(struct inode *inode, struct file *file)
{
	const char *name = file->f_path.dentry->d_iname;
	unsigned long type;

	if (!strncmp(name, "all_no_proc", 11))
		type = TYPE_ALL_NO_PROC;
	else if (!strncmp(name, "all", 3))
		type = TYPE_ALL;
	else if (!strncmp(name, "valid_no_proc", 13))
		type = TYPE_VALID_NO_PROC;
	else if (!strncmp(name, "valid", 5))
		type = TYPE_VALID;
	else
		return single_open(file, freq_qos_show, inode->i_private);

	inode->i_private = (void *)type;

	return single_open(file, freq_qos_show, (void *)type);
}

static const char *const type_desc[] = {
	"type: all, all the system cpufreq qos\n",
	"type: all_no_proc, all the system cpufreq qos without process info\n",
	"type: valid, skip the cpuinfo_max_freq/cpuinfo_min_freq\n",
	"type: valid, skip the cpuinfo_max_freq/cpuinfo_min_freq without process info\n",
};

static int freq_qos_show(struct seq_file *m, void *v)
{
	unsigned long type = (unsigned long)m->private;

	seq_puts(m, "mz freq qos-------------------------------------------------------------\n");
	if (!(type & 0xfffffffcUL))
		seq_puts(m, type_desc[(int)type]);

	show_all_freq_qos(m);
	return 0;
}

static int qos_log_open(struct inode *inode, struct file *file)
{
	if (qos_open_flag)
		return -EBUSY;

	qos_open_flag = true;
	spin_lock(&qos_fifo_lock);
	qos_recrods_fifo.kfifo.out = qos_recrods_fifo.kfifo.in -
		min_t(unsigned int, qos_recrods_fifo.kfifo.in, QOS_LOG_FIFO_LEN);
	spin_unlock(&qos_fifo_lock);
	return 0;
}

static ssize_t qos_log_read(struct file *file, char __user *buf, size_t count,
			    loff_t *ppos)
{
	char tmp[128] = {0};
	struct freq_qos_record rec = {0};
	struct request_oem_mz *oem = NULL;
	struct timespec64 ts;
	const char *valid;
	int len, ret;

	if (qos_fifo_empty(&qos_recrods_fifo.kfifo)) {
		if (file->f_flags & O_NONBLOCK)
			return -EAGAIN;
		ret = wait_event_interruptible(qos_wait,
					       !qos_fifo_empty(&qos_recrods_fifo.kfifo));
		if (ret)
			return ret;
	}

	spin_lock(&qos_fifo_lock);
	while (!oem) {
		if (!qos_fifo_empty(&qos_recrods_fifo.kfifo)) {
			qos_fifo_get(&qos_recrods_fifo.kfifo, &rec);
			oem = rec.oem;
		}
	}
	spin_unlock(&qos_fifo_lock);

	ts = ns_to_timespec64(rec.kt);
	valid = rec.freq > oem->cpuinfo->min_freq ?
		(oem->cpuinfo->max_freq > rec.freq ? "valid" : "inv") :
		"inv";

	len = snprintf(tmp, sizeof(tmp),
		       "[%6lld.%06ld] policy-%u (%s) %d/%s tgid:%d freq:%d [%s]\n",
		       ts.tv_sec, ts.tv_nsec / 1000, oem->cpu,
		       oem->qos_source_retip0 ? oem->qos_source0 :
						oem->qos_source1,
		       rec.pid, rec.comm, rec.tgid, rec.freq, valid);
	if (copy_to_user(buf, tmp, len))
		return -EFAULT;

	return len;
}

static int qos_log_release(struct inode *inode, struct file *file)
{
	qos_open_flag = false;
	return 0;
}

static ssize_t proc_freq_qos_systrace_en_read(struct file *file,
					      char __user *buf, size_t count,
					      loff_t *ppos)
{
	char tmp[30] = {0};
	int len;

	len = snprintf(tmp, sizeof(tmp), "%s\n",
		       freq_qos_systrace_enabled > 0 ? "enabled" : "disabed");
	return simple_read_from_buffer(buf, count, ppos, tmp, len);
}

static ssize_t proc_freq_qos_systrace_en_write(struct file *file,
					       const char __user *buf,
					       size_t count, loff_t *ppos)
{
	char tmp[20] = {0};
	size_t len = min(count, sizeof(tmp) - 1);

	if (copy_from_user(tmp, buf, len))
		return -EFAULT;

	tmp[len] = '\0';
	freq_qos_systrace_enabled = tmp[0] != '0';
	return len;
}

static const struct proc_ops freq_qos_fops = {
	.proc_open	= freq_qos_open,
	.proc_read	= seq_read,
	.proc_lseek	= seq_lseek,
	.proc_release	= single_release,
};

static const struct proc_ops qos_log_fops = {
	.proc_open	= qos_log_open,
	.proc_read	= qos_log_read,
	.proc_lseek	= noop_llseek,
	.proc_release	= qos_log_release,
};

static const struct proc_ops freq_qos_systrace_en_fops = {
	.proc_read	= proc_freq_qos_systrace_en_read,
	.proc_write	= proc_freq_qos_systrace_en_write,
};

static int __init mz_freq_qos_init(void)
{
	struct device_node *node;
	int sec, dp_exist;
	int ret;

	if (!kallsyms_lookup_name_sym) {
		struct kprobe kp;

		memset(&kp, 0, sizeof(kp));
		kp.symbol_name = "kallsyms_lookup_name";
		kp.pre_handler = _kallsyms_lookup_kprobe;
		ret = register_kprobe(&kp);
		if (ret < 0) {
			printk(KERN_INFO "mz_freq_qos: register kallsyms_lookup_name failed with %d\n",
			       ret);
			kallsyms_lookup_name_sym = NULL;
		} else {
			unregister_kprobe(&kp);
			kallsyms_lookup_name_sym = (void *)kp.addr;
		}
	}

	if (!kallsyms_lookup_name_sym) {
		printk(KERN_INFO "mz_freq_qos: kallsyms_lookup_name symbol get failed\n");
		_mz_pm_qos_lock = NULL;
	} else {
		_mz_pm_qos_lock = (spinlock_t *)(unsigned long)
			kallsyms_lookup_name_sym("pm_qos_lock");
	}

	if (!_mz_pm_qos_lock) {
		printk(KERN_ERR "mz_freq_qos: MZL symbol %s is not available in this kernel\n",
		       "pm_qos_lock");
		return -ENOSYS;
	}

	printk(KERN_INFO "mz_freq_qos: MZL symbol %s successfully get\n",
	       "pm_qos_lock");

	printk(KERN_INFO "mz_freq_qos: %s enter. log fifo len is %d\n",
	       "mz_freq_qos_init", QOS_LOG_FIFO_LEN);
	ret = kfifo_alloc(&qos_recrods_fifo, QOS_LOG_FIFO_LEN, GFP_KERNEL);
	if (ret) {
		printk(KERN_ERR "mz_freq_qos: %s kfifo_alloc fail\n", __func__);
		return -ENOMEM;
	}

	d_mz_freq_qos = proc_mkdir("mz_freq_qos", NULL);
	if (!d_mz_freq_qos) {
		printk(KERN_ERR "mz_freq_qos: failed to create proc dir mz_freq_qos\n");
		return -ENOENT;
	}

	spin_lock_init(&oem_list_lock);
	spin_lock_init(&qos_fifo_lock);

	proc_create("all", 0440, d_mz_freq_qos, &freq_qos_fops);
	proc_create("all_no_proc", 0440, d_mz_freq_qos, &freq_qos_fops);
	proc_create("valid", 0440, d_mz_freq_qos, &freq_qos_fops);
	proc_create("valid_no_proc", 0440, d_mz_freq_qos, &freq_qos_fops);
	proc_create("log", 0440, d_mz_freq_qos, &qos_log_fops);
	proc_create("systrace_en", 0660, d_mz_freq_qos,
		    &freq_qos_systrace_en_fops);

	sec = 0;
	dp_exist = 0;
	node = of_find_node_opts_by_path("/bootinfo", NULL);
	if (!node)
		printk(KERN_ERR "mz_freq_qos: %s: Can't find /bootinfo node from FDT.\n",
		       "freq_is_internal_device");
	else if (of_property_read_u32_array(node, "sec", &sec, 1) < 0)
		printk(KERN_ERR "mz_freq_qos: %s: Can't read sec.\n",
		       "freq_is_internal_device");
	else if (of_property_read_u32_array(node, "dp_exist", &dp_exist, 1) < 0)
		printk(KERN_ERR "mz_freq_qos: %s: Can't read dp_exist.\n",
		       "freq_is_internal_device");

	if (!sec || dp_exist)
		freq_qos_systrace_enabled = 1;

	tracepoint_probe_register(&__tracepoint_android_vh_freq_qos_add_request,
				  qos_add_request, NULL);
	tracepoint_probe_register(&__tracepoint_android_vh_freq_qos_update_request,
				  qos_update_request, NULL);
	tracepoint_probe_register(&__tracepoint_android_vh_freq_qos_remove_request,
				  qos_remove_request, NULL);

	return 0;
}

static void __exit mz_freq_qos_exit(void)
{
	struct request_oem_mz *oem, *tmp;
	unsigned long flags;

	tracepoint_probe_unregister(&__tracepoint_android_vh_freq_qos_add_request,
				    qos_add_request, NULL);
	tracepoint_probe_unregister(&__tracepoint_android_vh_freq_qos_update_request,
				    qos_update_request, NULL);
	tracepoint_probe_unregister(&__tracepoint_android_vh_freq_qos_remove_request,
				    qos_remove_request, NULL);
	proc_remove(d_mz_freq_qos);
	kfifo_free(&qos_recrods_fifo);

	spin_lock_irqsave(&oem_list_lock, flags);
	list_for_each_entry_safe(oem, tmp, &oem_list, node) {
		list_del(&oem->node);
		kfifo_free(&oem->records_fifo);
		kfree(oem);
		/*
		 * Faithfully reproduced ROM ordering: the object is freed before
		 * its ->req is dereferenced (use-after-free on module unload).
		 * Keep it byte-for-byte; do not "fix" it here.
		 */
		oem->req->android_oem_data1 = 0;
	}
	spin_unlock_irqrestore(&oem_list_lock, flags);

	printk(KERN_INFO "mz_freq_qos: %s succeed!\n", "mz_freq_qos_exit");
}

module_init(mz_freq_qos_init);
module_exit(mz_freq_qos_exit);

MODULE_DESCRIPTION("Meizu Freq QOS Driver");
MODULE_AUTHOR("<chengchao@meizu.com>");
MODULE_LICENSE("GPL v2");
