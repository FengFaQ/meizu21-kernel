// SPDX-License-Identifier: GPL-2.0
/*
 * Meizu thermal boost driver (mz_thermal_boost)
 *
 * Reconstruction of the ROM vendor_ramdisk module mz_thermal_boost.ko
 * (Meizu 21 / M2461 / SM8650 / 6.1.25).  All identifiers below are taken
 * verbatim from the ROM .symtab / .BTF / .rodata.str1.1:
 *
 *   struct thermal_boost_cdev (80 B, flexible array of policy_boost_info)
 *   struct policy_boost_info  (40 B)
 *   outputs: mz_thermal_boost_request/restore/store and
 *            mz_thermal_sched_boost_request (plain __ksymtab, 4 CRCs)
 *   inputs : 34 (33 vmlinux + mzprobe_lookup_function from mzprobe.ko)
 *
 * Two sched helpers are private to the vendor kernel and are resolved by name
 * through mzprobe_lookup_function(); their kCFI type ids in the ROM body are
 * void(unsigned int *, unsigned int *) for the getter and
 * int(unsigned int, unsigned int) for the setter.
 *
 * Evidence for every instruction below is in
 * 07-verify/REBUILD-mz_thermal_boost.md.
 */

#include <linux/atomic.h>
#include <linux/cpufreq.h>
#include <linux/cpumask.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/pm_qos.h>
#include <linux/proc_fs.h>
#include <linux/slab.h>
#include <linux/thermal.h>
#include <linux/types.h>
#include <linux/uaccess.h>
#include <linux/workqueue.h>

/* Provided by mzprobe.ko: kallsyms lookup of any function by name. */
extern unsigned long mzprobe_lookup_function(const char *name);

/* boost_lvl is rejected above this value by every entry point. */
#define MZ_BOOST_LVL_MAX	15
#define MZ_UCLAMP_SCALE		1024
#define MZ_UCLAMP_STEP		128

struct policy_boost_info {
	unsigned int flag;
	atomic_t tm_occur;
	struct cpufreq_policy *policy;
	struct freq_qos_request *boost_req;
	unsigned int boost_freq;
	unsigned int boost_freq_last;
	unsigned int restore_freq;
};

struct thermal_boost_cdev {
	int policy_num;
	unsigned long boost_lvl;
	bool boost_enabled;
	bool sched_boost_enabled;
	struct thermal_cooling_device *cdev;
	struct work_struct qos_work;
	struct policy_boost_info info[];
};

static int output_en;
static struct thermal_boost_cdev *boost_cdev;
static struct workqueue_struct *cb_qos_wq;
static void (*g_sched_uclamp_get)(unsigned int *min, unsigned int *max);
static int (*g_sched_uclamp_set)(unsigned int min, unsigned int max);
static struct delayed_work init_work;
static struct proc_dir_entry *d_thermal_boost;
static struct proc_dir_entry *proc_boost_node;
static struct proc_dir_entry *proc_sched_boost_node;
static struct proc_dir_entry *proc_boost_dump_node;

static DEFINE_MUTEX(tb_mutex);
static unsigned int uclamp_min_restore = -1;
static unsigned int uclamp_max_restore = -1;

static void mz_thermal_uclamp_boost_request(void);
static void mz_thermal_uclamp_boost_restore(void);
static int mz_thermal_boost_check_tm_occur(void);
static int mz_thermal_boost_get_index(struct cpufreq_policy *policy);
static void cb_thermal_boost_init_work(struct work_struct *work);
static void cb_thermal_boost_work(struct work_struct *qos_work);
static int boost_cdev_get_max_state(struct thermal_cooling_device *cdev,
				    unsigned long *state);
static int boost_cdev_get_state(struct thermal_cooling_device *cdev,
				unsigned long *state);
static int boost_cdev_set_state(struct thermal_cooling_device *cdev,
				unsigned long state);
static ssize_t proc_thermal_boost_enabled_read(struct file *file,
					       char __user *user_buf,
					       size_t count, loff_t *ppos);
static ssize_t proc_thermal_boost_enabled_write(struct file *file,
						const char __user *user_buf,
						size_t count, loff_t *ppos);
static ssize_t proc_thermal_sched_boost_enabled_read(struct file *file,
						     char __user *user_buf,
						     size_t count, loff_t *ppos);
static ssize_t proc_thermal_sched_boost_enabled_write(struct file *file,
						      const char __user *user_buf,
						      size_t count, loff_t *ppos);
static ssize_t proc_thermal_boost_dump_read(struct file *file,
					    char __user *user_buf,
					    size_t count, loff_t *ppos);
static ssize_t proc_thermal_boost_dump_write(struct file *file,
					     const char __user *user_buf,
					     size_t count, loff_t *ppos);

static const struct proc_ops thermal_boost_enabled_fops = {
	.proc_read = proc_thermal_boost_enabled_read,
	.proc_write = proc_thermal_boost_enabled_write,
};

static const struct proc_ops thermal_sched_boost_enabled_fops = {
	.proc_read = proc_thermal_sched_boost_enabled_read,
	.proc_write = proc_thermal_sched_boost_enabled_write,
};

static const struct proc_ops thermal_boost_dump_fops = {
	.proc_read = proc_thermal_boost_dump_read,
	.proc_write = proc_thermal_boost_dump_write,
};

static const struct thermal_cooling_device_ops boost_cdev_ops = {
	.get_max_state = boost_cdev_get_max_state,
	.get_cur_state = boost_cdev_get_state,
	.set_cur_state = boost_cdev_set_state,
};

/*
 * Request a sched boost (type > 0), restore it (type == 0) and then walk the
 * per-policy table to (re)program the freq_qos requests.
 */
void mz_thermal_sched_boost_request(int type)
{
	struct cpufreq_policy *policy = NULL;
	int i;

	if (output_en)
		pr_info("mz_thermal_boost: [s-boost] type: %d\n", type);

	if (!boost_cdev || !boost_cdev->policy_num)
		return;

	if (!boost_cdev->boost_enabled && !boost_cdev->sched_boost_enabled)
		return;

	if (boost_cdev->boost_lvl > MZ_BOOST_LVL_MAX)
		return;

	if (!boost_cdev->sched_boost_enabled)
		return;

	mutex_lock(&tb_mutex);
	if (type > 0)
		mz_thermal_uclamp_boost_request();
	else if (type == 0)
		mz_thermal_uclamp_boost_restore();
	mutex_unlock(&tb_mutex);

	if (boost_cdev->policy_num < 1)
		return;

	i = mz_thermal_boost_check_tm_occur();
	if (type < 0 || i >= boost_cdev->policy_num)
		return;

	mutex_lock(&tb_mutex);
	for (i = 0; i < boost_cdev->policy_num; i++) {
		int index;

		if (!boost_cdev->info[i].boost_req)
			continue;

		if (!boost_cdev->boost_enabled && !boost_cdev->sched_boost_enabled)
			continue;

		if (policy &&
		    cpufreq_frequency_table_get_index(policy, policy->cpuinfo.max_freq) <=
		    boost_cdev->boost_lvl)
			continue;

		if (type > 0) {
			policy = boost_cdev->info[i].policy;
			index = cpufreq_frequency_table_get_index(policy,
								  policy->cpuinfo.max_freq);
			boost_cdev->info[i].boost_freq =
				policy->freq_table[index - (int)boost_cdev->boost_lvl].frequency;
			if (boost_cdev->info[i].boost_freq ==
			    boost_cdev->info[i].boost_freq_last)
				continue;
			boost_cdev->info[i].flag |= 1;
			if (output_en)
				pr_info("mz_thermal_boost: [s-boost request] policy:%d, type:%d, request freq:%d\n",
					i, type, boost_cdev->info[i].boost_freq);
		} else if (type == 0) {
			if (boost_cdev->info[i].restore_freq ==
			    boost_cdev->info[i].boost_freq_last)
				continue;
			if (output_en)
				pr_info("mz_thermal_boost: [s-boost restore] policy:%d, type:%d, restore freq:%d\n",
					i, 0, boost_cdev->info[i].restore_freq);
			boost_cdev->info[i].flag |= 4;
		}
	}
	mutex_unlock(&tb_mutex);

	queue_work_on(WORK_CPU_UNBOUND, cb_qos_wq, &boost_cdev->qos_work);
}
EXPORT_SYMBOL(mz_thermal_sched_boost_request);

static void mz_thermal_uclamp_boost_request(void)
{
	unsigned int min = 0;
	unsigned int max = 0;

	if (!g_sched_uclamp_get || !g_sched_uclamp_set) {
		if (output_en)
			pr_info("mz_thermal_boost: [ uclamp request] uclamp get/set is NULL!\n");
		return;
	}

	g_sched_uclamp_get(&min, &max);
	if (min != MZ_UCLAMP_SCALE && max != MZ_UCLAMP_SCALE) {
		uclamp_min_restore = min;
		uclamp_max_restore = max;
	}

	min = max = MZ_UCLAMP_SCALE - boost_cdev->boost_lvl * MZ_UCLAMP_STEP;
	if (g_sched_uclamp_set(min, max) < 0) {
		pr_err("mz_thermal_boost: [ uclamp request] uclamp request fail!\n");
		return;
	}

	g_sched_uclamp_get(&min, &max);
	if (output_en)
		pr_info("mz_thermal_boost: [ clamp request] uclamp request(%d,%d)\n",
			min, max);
}

static void mz_thermal_uclamp_boost_restore(void)
{
	unsigned int min = 0;
	unsigned int max = 0;

	if (!g_sched_uclamp_get || !g_sched_uclamp_set) {
		if (output_en)
			pr_info("mz_thermal_boost: [ uclamp restore] uclamp get/set is NULL!\n");
		return;
	}

	g_sched_uclamp_get(&min, &max);
	if (min == uclamp_min_restore && max == uclamp_max_restore) {
		if (output_en)
			pr_info("mz_thermal_boost: [ uclamp restore] already at restore status, uclamp(%d,%d)!\n",
				min, max);
		return;
	}

	if (g_sched_uclamp_set(uclamp_min_restore, uclamp_max_restore) < 0) {
		pr_err("mz_thermal_boost: [ uclamp restore] uclamp restore fail(%d,%d)!\n",
		       uclamp_min_restore, uclamp_max_restore);
		return;
	}

	g_sched_uclamp_get(&min, &max);
	if (output_en)
		pr_info("mz_thermal_boost: [ uclamp restore] uclamp restore (%d,%d)\n",
			min, max);
}

/* Index of the first info[] entry that is currently throttled, or policy_num. */
static int mz_thermal_boost_check_tm_occur(void)
{
	int i;

	for (i = 0; i < boost_cdev->policy_num; i++) {
		if (atomic_read(&boost_cdev->info[i].tm_occur) == 1)
			break;
	}

	return i;
}

/* Index of @policy in boost_cdev->info[], or -EINVAL (and a log) if absent. */
static int mz_thermal_boost_get_index(struct cpufreq_policy *policy)
{
	int i;

	for (i = 0; i < boost_cdev->policy_num; i++) {
		if (boost_cdev->info[i].policy->cpu == policy->cpu)
			return i;
	}

	pr_err("mz_thermal_boost: %s no matched policy!\n", __func__);

	return -EINVAL;
}

void mz_thermal_boost_request(struct cpufreq_policy *policy,
			      unsigned int frequency)
{
	int index;
	int i;

	if (output_en)
		pr_info("mz_thermal_boost: [  boost request] \n");

	if (!boost_cdev || !boost_cdev->policy_num)
		return;

	if (!boost_cdev->boost_enabled && !boost_cdev->sched_boost_enabled)
		return;

	if (policy) {
		if (cpufreq_frequency_table_get_index(policy, policy->cpuinfo.max_freq) <=
		    boost_cdev->boost_lvl ||
		    boost_cdev->boost_lvl > MZ_BOOST_LVL_MAX)
			return;
	} else if (boost_cdev->boost_lvl > MZ_BOOST_LVL_MAX) {
		return;
	}

	if (!boost_cdev->boost_enabled)
		return;

	mutex_lock(&tb_mutex);
	mz_thermal_uclamp_boost_request();
	mutex_unlock(&tb_mutex);

	if (boost_cdev->policy_num < 1)
		return;

	i = mz_thermal_boost_check_tm_occur();
	if (i >= boost_cdev->policy_num)
		return;

	i = mz_thermal_boost_get_index(policy);
	if (i < 0)
		return;

	mutex_lock(&tb_mutex);
	index = cpufreq_frequency_table_get_index(policy, policy->cpuinfo.max_freq);
	if (!boost_cdev->info[i].boost_req)
		goto out;

	if (policy->freq_table[index - 1].frequency > frequency)
		goto out;

	boost_cdev->info[i].boost_freq =
		policy->freq_table[index - (int)boost_cdev->boost_lvl].frequency;
	if (boost_cdev->info[i].boost_freq == boost_cdev->info[i].boost_freq_last)
		goto out;

	if (output_en)
		pr_info("mz_thermal_boost: [  boost request] policy:%d, request freq:%d, max_freq:%d\n",
			i, frequency, policy->cpuinfo.max_freq);

	boost_cdev->info[i].flag |= 2;
	queue_work_on(WORK_CPU_UNBOUND, cb_qos_wq, &boost_cdev->qos_work);
out:
	mutex_unlock(&tb_mutex);
}
EXPORT_SYMBOL(mz_thermal_boost_request);

void mz_thermal_boost_restore(struct cpufreq_policy *policy,
			      unsigned int frequency)
{
	int index;
	int i;

	if (output_en)
		pr_info("mz_thermal_boost: [  boost restore] \n");

	if (!boost_cdev || !boost_cdev->policy_num)
		return;

	if (!boost_cdev->boost_enabled && !boost_cdev->sched_boost_enabled)
		return;

	if (policy) {
		if (cpufreq_frequency_table_get_index(policy, policy->cpuinfo.max_freq) <=
		    boost_cdev->boost_lvl ||
		    boost_cdev->boost_lvl > MZ_BOOST_LVL_MAX)
			return;
	} else if (boost_cdev->boost_lvl > MZ_BOOST_LVL_MAX) {
		return;
	}

	if (!boost_cdev->boost_enabled)
		return;

	mutex_lock(&tb_mutex);
	mz_thermal_uclamp_boost_restore();
	mutex_unlock(&tb_mutex);

	i = mz_thermal_boost_get_index(policy);
	if (i < 0)
		return;

	mutex_lock(&tb_mutex);
	index = cpufreq_frequency_table_get_index(policy, policy->cpuinfo.max_freq);
	if (!boost_cdev->info[i].boost_req)
		goto out;

	if (policy->freq_table[index - 1].frequency <= frequency)
		goto out;

	if (boost_cdev->info[i].restore_freq == boost_cdev->info[i].boost_freq_last)
		goto out;

	if (output_en)
		pr_info("mz_thermal_boost: [  boost restore] policy:%d, restore freq:%d\n",
			i, boost_cdev->info[i].restore_freq);

	boost_cdev->info[i].flag |= 4;
	queue_work_on(WORK_CPU_UNBOUND, cb_qos_wq, &boost_cdev->qos_work);
out:
	mutex_unlock(&tb_mutex);
}
EXPORT_SYMBOL(mz_thermal_boost_restore);

void mz_thermal_boost_store(struct freq_qos_request *qos_req,
			    struct cpufreq_policy *policy,
			    unsigned int *frequency)
{
	int i;

	if (!boost_cdev || !boost_cdev->policy_num)
		return;

	if (!boost_cdev->boost_enabled && !boost_cdev->sched_boost_enabled)
		return;

	if (policy &&
	    cpufreq_frequency_table_get_index(policy, policy->cpuinfo.max_freq) <=
	    boost_cdev->boost_lvl)
		return;

	i = mz_thermal_boost_get_index(policy);
	if (i < 0)
		return;

	if (output_en)
		pr_info("mz_thermal_boost: [  boost   store] policy:%d, freq:%d\n",
			i, *frequency);

	mutex_lock(&tb_mutex);
	if (!boost_cdev->info[i].boost_req)
		boost_cdev->info[i].boost_req = qos_req;
	boost_cdev->info[i].restore_freq = *frequency;
	atomic_set(&boost_cdev->info[i].tm_occur,
		   *frequency != policy->cpuinfo.max_freq);
	mutex_unlock(&tb_mutex);
}
EXPORT_SYMBOL(mz_thermal_boost_store);

static void cb_thermal_boost_init_work(struct work_struct *work)
{
	struct thermal_cooling_device *cdev;
	struct cpufreq_policy *policy;
	struct cpufreq_policy *last = NULL;
	int policy_num = 0;
	int i = 0;
	unsigned int cpu;

	for_each_present_cpu(cpu) {
		policy = cpufreq_cpu_get(cpu);
		if (!policy) {
			policy_num = -EINVAL;
			goto no_policy;
		}
		if (policy != last)
			policy_num++;
		cpufreq_cpu_put(policy);
		last = policy;
	}

	pr_info("mz_thermal_boost: %s , %d\n", "cpufreq_policy_num", policy_num);

	if (policy_num <= 0) {
no_policy:
		pr_err("mz_thermal_boost: %s ,policy_num: %d\n", __func__,
		       policy_num);
		queue_delayed_work(system_wq, &init_work, 125);
		return;
	}

	boost_cdev = kzalloc(struct_size(boost_cdev, info, policy_num),
			     GFP_KERNEL);
	if (!boost_cdev) {
		pr_err("mz_thermal_boost: %s kzalloc faile!\n", __func__);
		return;
	}
	boost_cdev->policy_num = policy_num;

	last = NULL;
	for_each_present_cpu(cpu) {
		policy = cpufreq_cpu_get(cpu);
		if (!policy)
			continue;
		if (policy != last) {
			boost_cdev->info[i].policy = policy;
			i++;
		}
		cpufreq_cpu_put(policy);
		last = policy;
	}

	boost_cdev->boost_enabled = true;
	boost_cdev->sched_boost_enabled = true;

	cb_qos_wq = alloc_workqueue("cb_qos_wq", WQ_HIGHPRI, 0);
	if (!cb_qos_wq) {
		kfree(boost_cdev);
		return;
	}

	boost_cdev->boost_lvl = 1;
	INIT_WORK(&boost_cdev->qos_work, cb_thermal_boost_work);

	boost_cdev->cdev = thermal_of_cooling_device_register(NULL, "thermal-boost",
							     boost_cdev,
							     &boost_cdev_ops);
	cdev = boost_cdev->cdev;
	if (IS_ERR(cdev)) {
		long ret = PTR_ERR(cdev);

		pr_err("mz_thermal_boost: Boost Cooling register failed for %s, ret:%d\n",
		       "thermal-boost", (int)ret);
		boost_cdev->cdev = NULL;
		if (ret) {
			kfree(boost_cdev);
			return;
		}
	}

	d_thermal_boost = proc_mkdir("mz_thermal_boost", NULL);
	if (!d_thermal_boost) {
		pr_err("mz_thermal_boost: failed to create proc dir d_thermal_boost\n");
		kfree(boost_cdev);
		return;
	}

	proc_boost_node = proc_create("boost_enabled", 0666, d_thermal_boost,
				      &thermal_boost_enabled_fops);
	if (!proc_boost_node) {
		pr_err("mz_thermal_boost: failed to create proc node thermal_boost_enabled\n");
		remove_proc_entry("mz_thermal_boost", NULL);
		kfree(boost_cdev);
		return;
	}

	proc_sched_boost_node = proc_create("sched_boost_enabled", 0666,
					    d_thermal_boost,
					    &thermal_sched_boost_enabled_fops);
	if (!proc_sched_boost_node) {
		pr_err("mz_thermal_boost: failed to create proc node thermal_sched_boost_enabled\n");
		remove_proc_entry("mz_thermal_boost", NULL);
		kfree(boost_cdev);
		return;
	}

	proc_boost_dump_node = proc_create("dump", 0666, d_thermal_boost,
					   &thermal_boost_dump_fops);
	if (!proc_boost_dump_node) {
		pr_err("mz_thermal_boost: failed to create proc node boost_dump\n");
		remove_proc_entry("mz_thermal_boost", NULL);
		kfree(boost_cdev);
		return;
	}

	g_sched_uclamp_get = (void *)mzprobe_lookup_function("sysctl_sched_uclamp_get");
	if (!g_sched_uclamp_get)
		pr_err("mz_thermal_boost: %s g_sched_uclamp_get is NULL!",
		       __func__);

	g_sched_uclamp_set = (void *)mzprobe_lookup_function("sysctl_sched_uclamp_set");
	if (!g_sched_uclamp_set)
		pr_err("mz_thermal_boost: %s g_sched_uclamp_set is NULL!",
		       __func__);
}

static void cb_thermal_boost_work(struct work_struct *qos_work)
{
	struct policy_boost_info *info;
	struct thermal_boost_cdev *b;
	int i;

	b = container_of(qos_work, struct thermal_boost_cdev, qos_work);

	if (b->policy_num < 1)
		return;

	for (i = 0; i < b->policy_num; i++) {
		info = &b->info[i];

		if (!info->boost_req)
			continue;

		if (info->flag & 1) {
			info->flag &= ~1;
			if (freq_qos_update_request(info->boost_req,
						    info->boost_freq) < 0)
				pr_err("mz_thermal_boost: [boost work] failed to request s-boost");
			else
				info->boost_freq_last = info->boost_freq;
		}

		if (info->flag & 2) {
			info->flag &= ~2;
			if (freq_qos_update_request(info->boost_req,
						    info->boost_freq) < 0)
				pr_err("mz_thermal_boost: [boost work] failed to request boost");
			else
				info->boost_freq_last = info->boost_freq;
		}

		if (info->flag & 4) {
			info->flag &= ~4;
			if (freq_qos_update_request(info->boost_req,
						    info->restore_freq) < 0)
				pr_err("mz_thermal_boost: [boost work] failed to restore thermal");
			else
				info->boost_freq_last = info->restore_freq;
		}
	}
}

static int boost_cdev_get_max_state(struct thermal_cooling_device *cdev,
				    unsigned long *state)
{
	*state = 16;

	return 0;
}

static int boost_cdev_get_state(struct thermal_cooling_device *cdev,
				unsigned long *state)
{
	struct thermal_boost_cdev *b = cdev->devdata;

	*state = b->boost_lvl;

	return 0;
}

static int boost_cdev_set_state(struct thermal_cooling_device *cdev,
				unsigned long state)
{
	struct thermal_boost_cdev *b = cdev->devdata;

	b->boost_lvl = state;

	return 0;
}

static ssize_t proc_thermal_boost_enabled_read(struct file *file,
					       char __user *user_buf,
					       size_t count, loff_t *ppos)
{
	char buf[30] = {0};
	int len;

	pr_info("mz_thermal_boost: %s boost_enabled:%d\n", __func__,
		boost_cdev->boost_enabled);

	len = snprintf(buf, sizeof(buf), "%s\n",
		       boost_cdev->boost_enabled ? "enabled" : "disabed");

	return simple_read_from_buffer(user_buf, count, ppos, buf, len);
}

static ssize_t proc_thermal_boost_enabled_write(struct file *file,
						const char __user *user_buf,
						size_t count, loff_t *ppos)
{
	char buf[20] = {0};
	size_t len = min(count, sizeof(buf) - 1);

	if (copy_from_user(buf, user_buf, len))
		return -EFAULT;

	buf[len] = '\0';
	boost_cdev->boost_enabled = buf[0] != '0';

	pr_info("mz_thermal_boost: %s boost_enabled %d\n", __func__,
		boost_cdev->boost_enabled);

	return len;
}

static ssize_t proc_thermal_sched_boost_enabled_read(struct file *file,
						     char __user *user_buf,
						     size_t count, loff_t *ppos)
{
	char buf[30] = {0};
	int len;

	pr_info("mz_thermal_boost: %s sched_boost_enabled:%d\n", __func__,
		boost_cdev->sched_boost_enabled);

	len = snprintf(buf, sizeof(buf), "%s\n",
		       boost_cdev->sched_boost_enabled ? "enabled" : "disabed");

	return simple_read_from_buffer(user_buf, count, ppos, buf, len);
}

static ssize_t proc_thermal_sched_boost_enabled_write(struct file *file,
						      const char __user *user_buf,
						      size_t count, loff_t *ppos)
{
	char buf[20] = {0};
	size_t len = min(count, sizeof(buf) - 1);

	if (copy_from_user(buf, user_buf, len))
		return -EFAULT;

	buf[len] = '\0';
	boost_cdev->sched_boost_enabled = buf[0] != '0';

	pr_info("mz_thermal_boost: %s sched_boost_enabled %d\n", __func__,
		boost_cdev->sched_boost_enabled);

	return len;
}

static ssize_t proc_thermal_boost_dump_read(struct file *file,
					    char __user *user_buf,
					    size_t count, loff_t *ppos)
{
	char buf[512];
	unsigned int min = 0;
	unsigned int max = 0;
	ssize_t len = 29;
	int i;

	memset(&buf[len + 1], 0, sizeof(buf) - len - 1);
	strcpy(buf, "=====thermal boost dump=====\n");

	len += sprintf(&buf[len], " boost_enabled:%d\n",
		       boost_cdev->boost_enabled);
	len += sprintf(&buf[len], " sched_boost_enabled:%d\n",
		       boost_cdev->sched_boost_enabled);
	len += sprintf(&buf[len], " output_en:%d\n", output_en);

	for (i = 0; i < boost_cdev->policy_num; i++)
		len += sprintf(&buf[len], " store freq(%d):%d\n", i,
			       boost_cdev->info[i].restore_freq);

	for (i = 0; i < boost_cdev->policy_num; i++)
		len += sprintf(&buf[len], " tm_occur(%d):%d\n", i,
			       atomic_read(&boost_cdev->info[i].tm_occur));

	len += sprintf(&buf[len], " boost_lvl(%d)\n", boost_cdev->boost_lvl);

	if (g_sched_uclamp_get) {
		g_sched_uclamp_get(&min, &max);
		len += sprintf(&buf[len], " uclamp curr(%d:%d)\n", min, max);
	}

	len += sprintf(&buf[len], " uclamp_restore(%d:%d)\n",
		       uclamp_min_restore, uclamp_max_restore);

	return simple_read_from_buffer(user_buf, count, ppos, buf, len);
}

static ssize_t proc_thermal_boost_dump_write(struct file *file,
					     const char __user *user_buf,
					     size_t count, loff_t *ppos)
{
	char buf[20] = {0};
	size_t len = min(count, sizeof(buf) - 1);

	if (copy_from_user(buf, user_buf, len))
		return -EFAULT;

	buf[len] = '\0';
	output_en = buf[0] != '0';

	return len;
}

static int __init mz_thermal_boost_init(void)
{
	INIT_DELAYED_WORK(&init_work, cb_thermal_boost_init_work);
	queue_delayed_work(system_wq, &init_work, 0);

	return 0;
}

static void __exit mz_thermal_boost_exit(void)
{
	kfree(boost_cdev);

	remove_proc_entry("enabled", d_thermal_boost);
	remove_proc_entry("sched_boost_enabled", d_thermal_boost);
	remove_proc_entry("dump", d_thermal_boost);
	remove_proc_entry("mz_thermal_boost", NULL);
}

module_init(mz_thermal_boost_init);
module_exit(mz_thermal_boost_exit);

MODULE_DESCRIPTION("Meizu Thermal Boost Driver");
MODULE_AUTHOR("<bo.chen@xjsd.com>");
MODULE_LICENSE("GPL");
