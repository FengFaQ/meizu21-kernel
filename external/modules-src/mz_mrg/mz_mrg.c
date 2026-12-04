// SPDX-License-Identifier: GPL-2.0
/*
 * mz_mrg - Meizu Multiple Rail Governor Driver
 *
 * Reconstructed from the factory mz_mrg.ko (SM8650 / 6.1.25).
 *
 * The driver tracks the "state" (index into a per-rail divider table) of every
 * cpufreq/devfreq rail that belongs to a "rule" (a DT node describing a group
 * of master/slave rails) and clamps the frequency requests of the group.
 */

#define pr_fmt(fmt) fmt

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/list.h>
#include <linux/spinlock.h>
#include <linux/mutex.h>
#include <linux/rwlock.h>
#include <linux/kobject.h>
#include <linux/sysfs.h>
#include <linux/platform_device.h>
#include <linux/of.h>
#include <linux/of_device.h>
#include <linux/of_platform.h>
#include <linux/cpufreq.h>
#include <linux/cpumask.h>
#include <linux/cpu.h>
#include <linux/devfreq.h>
#include <linux/pm_qos.h>
#include <linux/kthread.h>
#include <linux/sched.h>
#include <linux/sched/types.h>
#include <uapi/linux/sched/types.h>
#include <linux/irq_work.h>
#include <linux/tracepoint.h>
#include <trace/hooks/cpufreq.h>

#define CREATE_TRACE_POINTS
#include "mz_mrg_trace.h"

#define MZ_MRG_AMP		1000UL
#define MZ_MRG_DIVIDER_MAX	64
#define MZ_MRG_MAX_POLICIES	32
#define MZ_MRG_THREAD_PRIO	50

struct mrg_rule;
struct mrg_device;
struct mrg_freq_device;

struct mrg_attr {
	struct attribute attr;
	ssize_t (*show)(const struct mrg_rule *ruler, char *buf);
	ssize_t (*store)(struct mrg_rule *ruler, const char *buf,
			 size_t count);
};

struct mrg_device {
	struct mrg_freq_device *freq_dev;
	struct device_node *np;
	struct mrg_rule *ruler;
	unsigned int *divider;
	struct list_head node;
	unsigned long min_freq;
	unsigned long max_freq;
	int state;
	bool idle;
};

struct mrg_freq_device {
	cpumask_t cpus;
	cpumask_t cpus_online;
	struct devfreq *df;
	struct device_node *np;
	struct kthread_work destroy_work;
	struct list_head master_list;
	struct list_head slave_list;
	struct list_head node;
	unsigned int amp;
	unsigned long cur_freq;
	unsigned long cpuinfo_min_freq;
	unsigned long cpuinfo_max_freq;
	unsigned long prev_max_freq;
	unsigned long prev_min_freq;
	struct freq_qos_request min_qos_req;
	struct freq_qos_request max_qos_req;
	struct notifier_block nb_max;
	struct cpufreq_policy *policy;
};

struct mrg_rule {
	struct kobject kobj;
	struct kthread_work exec_work;
	struct kthread_work *coop_work;
	bool work_in_progress;
	struct irq_work irq_work;
	spinlock_t wip_lock;
	struct list_head node;
	struct mrg_device *master_dev;
	struct mrg_device *slave_dev;
	char *name;
	int divider_num;
	int master_num;
	int slave_num;
	int state_idx;
	bool dn_limit;
	bool up_limit;
	bool thermal_enable;
	bool master_vote_max;
	bool user_mode_enable;
	bool enable;
	bool saved_enable;
	bool disable_rule;
};

typedef struct {
	cpumask_t cpuset;
	unsigned int freq;
	unsigned int unmask_freq;
	bool rule_auto_disabled;
	spinlock_t lock;
} policy_max_freq_info_t;

static u8 g_mrg_initialized;
static rwlock_t mrg_list_lock;
static struct kthread_worker g_mrg_worker;
static policy_max_freq_info_t g_policy_max;

static LIST_HEAD(g_mrg_cpufreq_list);
static LIST_HEAD(g_mrg_devfreq_list);
static LIST_HEAD(g_mrg_rule_list);

static struct task_struct *g_mrg_work_thread;

static ssize_t show(struct kobject *kobj, struct attribute *attr, char *buf);
static ssize_t store(struct kobject *kobj, struct attribute *attr,
		     const char *buf, size_t count);
static ssize_t show_ruler_enable(const struct mrg_rule *ruler, char *buf);
static ssize_t store_ruler_enable(struct mrg_rule *ruler, const char *buf,
				  size_t count);
static ssize_t show_ruler_freq_dev_list(const struct mrg_rule *ruler,
					char *buf);

static int mrg_device_init(struct device *dev, struct mrg_device **mrg_dev,
			   int *dev_num, struct mrg_rule *ruler,
			   struct device_node *np, char *prop);
static unsigned long mrg_freq_check_limit(struct mrg_freq_device *freq_dev,
					  unsigned long target_freq);
static void mrg_get_slave_freq_range(struct mrg_freq_device *freq_dev,
				     unsigned long *min_freq,
				     unsigned long *max_freq);
static void mrg_update_state(struct mrg_rule *ruler, bool force);
static void mrg_disable_rule(struct mrg_rule *ruler);
static void _of_match_mrg_rule(struct mrg_freq_device *freq_dev,
			       struct mrg_rule *ruler);
static int mrg_cpufreq_notifier_max(struct notifier_block *nb,
				    unsigned long freq, void *data);
static void mrg_cpufreq_freq_update(void *data, struct cpufreq_policy *policy,
				    unsigned int *target_freq,
				    unsigned int old_freq);
static void mrg_rule_update_work(struct kthread_work *work);
static void mrg_irq_work(struct irq_work *w);
static void mrg_freq_dev_release_work(struct kthread_work *work);
static int mrg_probe(struct platform_device *pdev);

static const struct sysfs_ops mrg_sysfs_ops;
static struct kobj_type ktype_mrg;
static const struct of_device_id mrg_of_match[];

/* Number of dividers that are <= freq, i.e. the rail "state". */
static int mrg_get_state(struct mrg_rule *ruler, struct mrg_device *dev,
			 unsigned long freq)
{
	int i, cnt = 0;

	for (i = 0; i < ruler->divider_num; i++)
		if (dev->divider[i] <= freq)
			cnt++;

	return cnt;
}

static struct mrg_freq_device *mrg_get_cpufreq_dev(unsigned int cpu)
{
	struct mrg_freq_device *freq_dev = NULL;
	struct mrg_freq_device *pos;

	read_lock(&mrg_list_lock);
	list_for_each_entry(pos, &g_mrg_cpufreq_list, node) {
		if (cpumask_test_cpu(cpu, &pos->cpus)) {
			freq_dev = pos;
			break;
		}
	}
	read_unlock(&mrg_list_lock);

	return freq_dev;
}

static struct mrg_freq_device *mrg_get_devfreq_dev(struct devfreq *df)
{
	struct mrg_freq_device *freq_dev = NULL;
	struct mrg_freq_device *pos;

	read_lock(&mrg_list_lock);
	list_for_each_entry(pos, &g_mrg_devfreq_list, node) {
		if (pos->df == df) {
			freq_dev = pos;
			break;
		}
	}
	read_unlock(&mrg_list_lock);

	return freq_dev;
}

unsigned int mrg_cpufreq_check_limit(struct cpufreq_policy *policy,
				     unsigned int target_freq)
{
	struct mrg_freq_device *freq_dev;
	unsigned int ret = target_freq;

	if (IS_ERR_OR_NULL(policy))
		return target_freq;

	freq_dev = mrg_get_cpufreq_dev(policy->cpu);
	if (IS_ERR_OR_NULL(freq_dev))
		return ret;

	if (!list_empty(&freq_dev->master_list) ||
	    !list_empty(&freq_dev->slave_list))
		ret = mrg_freq_check_limit(freq_dev, target_freq);

	return ret;
}
EXPORT_SYMBOL_GPL(mrg_cpufreq_check_limit);

static unsigned long mrg_freq_check_limit(struct mrg_freq_device *freq_dev,
					  unsigned long target_freq)
{
	struct mrg_device *dev;
	struct mrg_device *pos;
	unsigned long min_freq = 0, max_freq = ~0UL;
	unsigned long freq;
	int state, old;

	if (!g_mrg_initialized) {
		freq_dev->cur_freq = freq_dev->amp * target_freq / MZ_MRG_AMP;
		return target_freq;
	}

	mrg_get_slave_freq_range(freq_dev, &min_freq, &max_freq);

	freq = max(freq_dev->amp * target_freq, min_freq);
	freq = min(freq, max_freq);
	freq /= MZ_MRG_AMP;

	list_for_each_entry(dev, &freq_dev->master_list, node) {
		bool changed = false;

		if (dev->ruler->coop_work)
			continue;

		list_for_each_entry(pos, &freq_dev->master_list, node) {
			if (pos->ruler->coop_work != &dev->ruler->exec_work)
				continue;
			state = mrg_get_state(dev->ruler, pos, freq);
			if (pos->state != state)
				changed = true;
			pos->state = state;
		}

		state = mrg_get_state(dev->ruler, dev, freq);
		old = dev->state;
		dev->state = state;
		if (old != state || changed)
			mrg_update_state(dev->ruler, true);
	}

	freq_dev->cur_freq = freq;

	return freq * MZ_MRG_AMP / freq_dev->amp;
}

unsigned long mrg_devfreq_check_limit(struct devfreq *df,
				      unsigned long target_freq)
{
	struct mrg_freq_device *freq_dev;
	unsigned long ret = target_freq;

	if (IS_ERR_OR_NULL(df))
		return target_freq;

	freq_dev = mrg_get_devfreq_dev(df);
	if (IS_ERR_OR_NULL(freq_dev))
		return ret;

	return mrg_freq_check_limit(freq_dev, target_freq);
}

void mrg_cpufreq_cooling_update(unsigned int cpu, unsigned int clip_freq)
{
	struct mrg_freq_device *freq_dev;
	struct mrg_device *dev;

	cpus_read_lock();
	freq_dev = mrg_get_cpufreq_dev(cpu);
	if (IS_ERR_OR_NULL(freq_dev))
		goto out;
	if (g_mrg_initialized == 1) {
		list_for_each_entry(dev, &freq_dev->slave_list, node)
			dev->state = mrg_get_state(dev->ruler, dev, clip_freq);
	}
out:
	cpus_read_unlock();
}

void mrg_devfreq_cooling_update(struct devfreq *df, unsigned long clip_freq)
{
	struct mrg_freq_device *freq_dev;
	struct mrg_device *dev;

	freq_dev = mrg_get_devfreq_dev(df);
	if (IS_ERR_OR_NULL(freq_dev))
		return;
	if (g_mrg_initialized != 1)
		return;

	list_for_each_entry(dev, &freq_dev->slave_list, node)
		dev->state = mrg_get_state(dev->ruler, dev, clip_freq / MZ_MRG_AMP);
}

void mrg_cpufreq_register(struct cpufreq_policy *policy)
{
	struct mrg_freq_device *freq_dev;
	struct mrg_rule *ruler;
	struct device *dev;
	int ret, cpu;

	if (IS_ERR_OR_NULL(policy)) {
		pr_err("%s:null cpu policy\n", __func__);
		return;
	}

	cpu = cpumask_first(policy->related_cpus);
	dev = get_cpu_device(cpu);
	if (IS_ERR_OR_NULL(dev)) {
		pr_err("%s:null cpu device\n", __func__);
		return;
	}

	freq_dev = kzalloc(sizeof(*freq_dev), GFP_ATOMIC);
	if (IS_ERR_OR_NULL(freq_dev)) {
		pr_err("alloc cpu%d freq dev err\n", policy->cpu);
		return;
	}

	cpumask_copy(&freq_dev->cpus, policy->related_cpus);
	cpumask_copy(&freq_dev->cpus_online, policy->related_cpus);

	freq_dev->np = dev->of_node;
	freq_dev->amp = MZ_MRG_AMP;
	freq_dev->cur_freq = policy->cur;
	freq_dev->cpuinfo_min_freq = policy->cpuinfo.min_freq * MZ_MRG_AMP;
	freq_dev->cpuinfo_max_freq = policy->cpuinfo.max_freq * MZ_MRG_AMP;
	freq_dev->prev_max_freq = policy->max;
	freq_dev->prev_min_freq = policy->min;
	INIT_LIST_HEAD(&freq_dev->master_list);
	INIT_LIST_HEAD(&freq_dev->slave_list);

	ret = freq_qos_add_request(&policy->constraints,
				   &freq_dev->min_qos_req, FREQ_QOS_MIN,
				   policy->cpuinfo.min_freq);
	if (ret < 0) {
		pr_err("%s: Failed to add min freq constraint (%d)\n",
		       __func__, ret);
		goto err_free;
	}

	ret = freq_qos_add_request(&policy->constraints,
				   &freq_dev->max_qos_req, FREQ_QOS_MAX,
				   policy->cpuinfo.max_freq);
	if (ret < 0) {
		pr_err("%s: Failed to add max freq constraint (%d)\n",
		       __func__, ret);
		goto err_remove_min;
	}

	freq_dev->nb_max.notifier_call = mrg_cpufreq_notifier_max;
	ret = freq_qos_add_notifier(&policy->constraints, FREQ_QOS_MAX,
				    &freq_dev->nb_max);
	if (ret) {
		pr_err("%s Failed to register MAX QoS notifier (%d)\n",
		       __func__, ret);
		goto err_remove_min;
	}

	freq_dev->policy = policy;
	list_add_tail(&freq_dev->node, &g_mrg_cpufreq_list);

	if (g_mrg_initialized == 1) {
		list_for_each_entry(ruler, &g_mrg_rule_list, node)
			_of_match_mrg_rule(freq_dev, ruler);
		list_for_each_entry(ruler, &g_mrg_rule_list, node)
			mrg_update_state(ruler, false);
	}
	return;

err_remove_min:
	freq_qos_remove_request(&freq_dev->min_qos_req);
err_free:
	kfree(freq_dev);
	write_unlock(&mrg_list_lock);
	if (g_mrg_initialized == 1) {
		list_for_each_entry(ruler, &g_mrg_rule_list, node)
			mrg_update_state(ruler, false);
	}
}
EXPORT_SYMBOL_GPL(mrg_cpufreq_register);

static int mrg_cpufreq_notifier_max(struct notifier_block *nb,
				    unsigned long freq, void *data)
{
	struct mrg_freq_device *freq_dev =
		container_of(nb, struct mrg_freq_device, nb_max);
	struct mrg_device *dev;
	int state, old;

	trace_mrg_notify_nb(freq_dev->policy->cpu, freq);

	list_for_each_entry(dev, &freq_dev->master_list, node) {
		state = mrg_get_state(dev->ruler, dev, freq);
		old = dev->state;
		dev->state = state;
		if (state == old)
			continue;
		mrg_update_state(dev->ruler, true);
		trace_mrg_notify_state_change(freq_dev->policy->cpu,
					      dev->state, old);
	}

	return 0;
}

void mrg_cpufreq_unregister(struct cpufreq_policy *policy)
{
	struct mrg_freq_device *freq_dev;
	unsigned int cpu = raw_smp_processor_id();

	if (IS_ERR_OR_NULL(policy)) {
		pr_err("%s:null cpu policy\n", __func__);
		return;
	}

	write_lock(&mrg_list_lock);
	list_for_each_entry(freq_dev, &g_mrg_cpufreq_list, node) {
		if (!cpumask_test_cpu(cpu, &freq_dev->cpus))
			continue;
		cpumask_test_and_clear_cpu(cpu, &freq_dev->cpus_online);
		if (!cpumask_empty(&freq_dev->cpus_online))
			break;
		list_del(&freq_dev->node);
		write_unlock(&mrg_list_lock);
		mrg_freq_dev_release_work(&freq_dev->destroy_work);
		freq_qos_remove_request(&freq_dev->max_qos_req);
		freq_qos_remove_request(&freq_dev->min_qos_req);
		kfree(freq_dev);
		return;
	}
	write_unlock(&mrg_list_lock);
}
EXPORT_SYMBOL_GPL(mrg_cpufreq_unregister);

static void mrg_freq_dev_release_work(struct kthread_work *work)
{
	struct mrg_freq_device *freq_dev =
		container_of(work, struct mrg_freq_device, destroy_work);
	struct mrg_device *dev, *tmp;

	list_for_each_entry_safe(dev, tmp, &freq_dev->slave_list, node) {
		dev->freq_dev = NULL;
		dev->state = -1;
		list_del(&dev->node);
	}

	list_for_each_entry_safe(dev, tmp, &freq_dev->master_list, node) {
		dev->freq_dev = NULL;
		dev->state = -1;
		list_del(&dev->node);
		mrg_update_state(dev->ruler, false);
	}
}

void mrg_devfreq_register(struct devfreq *df)
{
	struct device *dev;
	struct mrg_freq_device *freq_dev;
	struct mrg_rule *ruler;

	if (IS_ERR_OR_NULL(df)) {
		pr_err("%s:null devfreq\n", __func__);
		return;
	}

	dev = df->dev.parent;
	if (IS_ERR_OR_NULL(dev)) {
		pr_err("%s:null devfreq parent dev\n", __func__);
		return;
	}

	write_lock(&mrg_list_lock);
	list_for_each_entry(freq_dev, &g_mrg_devfreq_list, node) {
		if (freq_dev->df == df || freq_dev->np == dev->of_node)
			goto out_unlock;
	}

	freq_dev = kzalloc(sizeof(*freq_dev), GFP_ATOMIC);
	if (IS_ERR_OR_NULL(freq_dev)) {
		pr_err("alloc freq dev err\n");
		goto out_unlock;
	}

	freq_dev->df = df;
	freq_dev->np = dev->of_node;
	freq_dev->amp = 1;
	freq_dev->cur_freq = df->previous_freq / MZ_MRG_AMP;
	INIT_LIST_HEAD(&freq_dev->master_list);
	INIT_LIST_HEAD(&freq_dev->slave_list);
	list_add_tail(&freq_dev->node, &g_mrg_devfreq_list);

out_unlock:
	write_unlock(&mrg_list_lock);

	if (g_mrg_initialized == 1) {
		list_for_each_entry(ruler, &g_mrg_rule_list, node)
			_of_match_mrg_rule(freq_dev, ruler);
		list_for_each_entry(ruler, &g_mrg_rule_list, node)
			mrg_update_state(ruler, false);
	}
}

void mrg_devfreq_unregister(struct devfreq *df)
{
	struct mrg_freq_device *freq_dev;

	if (IS_ERR_OR_NULL(df)) {
		pr_err("%s:null devfreq\n", __func__);
		return;
	}

	mutex_lock(&df->lock);
	write_lock(&mrg_list_lock);
	list_for_each_entry(freq_dev, &g_mrg_devfreq_list, node) {
		if (freq_dev->df != df)
			continue;
		list_del(&freq_dev->node);
		write_unlock(&mrg_list_lock);
		mutex_unlock(&df->lock);
		if (g_mrg_initialized == 1) {
			kthread_init_work(&freq_dev->destroy_work,
					  mrg_freq_dev_release_work);
			kthread_queue_work(&g_mrg_worker,
					   &freq_dev->destroy_work);
			kthread_flush_work(&freq_dev->destroy_work);
		}
		kfree(freq_dev);
		return;
	}
	write_unlock(&mrg_list_lock);
	mutex_unlock(&df->lock);
}

static void mrg_get_slave_freq_range(struct mrg_freq_device *freq_dev,
				     unsigned long *min_freq,
				     unsigned long *max_freq)
{
	struct mrg_device *dev;
	unsigned long dev_min, dev_max;
	unsigned int idx;
	int i, state;

	*min_freq = 0;
	*max_freq = ~0UL;

	list_for_each_entry(dev, &freq_dev->slave_list, node) {
		struct mrg_rule *ruler = dev->ruler;

		dev_min = 0;
		dev_max = ~0UL;
		idx = ~0U;

		if (ruler->enable && ruler->master_num >= 1) {
			for (i = 0; i < ruler->master_num; i++) {
				if (ruler->master_dev[i].idle)
					state = 0;
				else
					state = ruler->master_dev[i].state;
				if (state < 0)
					continue;
				if ((int)idx < 0) {
					idx = state;
					continue;
				}
				if (ruler->master_vote_max) {
					if (state > (int)idx)
						idx = state;
				} else {
					if (state < (int)idx)
						idx = state;
				}
			}
			if (ruler->dn_limit && (int)idx >= 1)
				dev_min = dev->divider[idx - 1] * MZ_MRG_AMP;
			if (ruler->up_limit && (int)idx >= 1)
				dev_max = dev->divider[idx - 1] * MZ_MRG_AMP;
		}

		dev->min_freq = max(dev_min, freq_dev->cpuinfo_min_freq);
		dev->max_freq = min(dev_max, freq_dev->cpuinfo_max_freq);
		*max_freq = clamp(dev->max_freq, *min_freq, *max_freq);
		*min_freq = clamp(dev->min_freq, *min_freq, *max_freq);
	}
}

static void mrg_update_state(struct mrg_rule *ruler, bool force)
{
	unsigned long flags;
	int i, idx = -1, state;

	if (!ruler->enable) {
		ruler->state_idx = -1;
		return;
	}

	for (i = 0; i < ruler->master_num; i++) {
		if (ruler->master_dev[i].idle)
			state = 0;
		else
			state = ruler->master_dev[i].state;
		if (state < 0)
			continue;
		if (idx < 0) {
			idx = state;
			continue;
		}
		if (ruler->master_vote_max) {
			if (state > idx)
				idx = state;
		} else {
			if (state < idx)
				idx = state;
		}
	}
	ruler->state_idx = idx;

	if (!force && ruler->coop_work)
		return;

	spin_lock_irqsave(&ruler->wip_lock, flags);
	ruler->disable_rule = false;
	if (!ruler->work_in_progress) {
		ruler->work_in_progress = true;
		if (cpu_online(raw_smp_processor_id()))
			irq_work_queue(&ruler->irq_work);
		else
			irq_work_queue_on(&ruler->irq_work,
					  cpumask_first(cpu_online_mask));
	}
	spin_unlock_irqrestore(&ruler->wip_lock, flags);
}

static void _of_match_mrg_rule(struct mrg_freq_device *freq_dev,
			       struct mrg_rule *ruler)
{
	struct mrg_device *dev;
	int i;

	for (i = 0; i < ruler->master_num; i++) {
		dev = &ruler->master_dev[i];
		if (dev->np != freq_dev->np)
			continue;
		list_add_tail(&dev->node, &freq_dev->master_list);
		dev->freq_dev = freq_dev;
		dev->state = mrg_get_state(ruler, dev, freq_dev->cur_freq);
		return;
	}

	for (i = 0; i < ruler->slave_num; i++) {
		if (ruler->slave_dev[i].np != freq_dev->np)
			continue;
		list_add_tail(&ruler->slave_dev[i].node,
			      &freq_dev->slave_list);
		ruler->slave_dev[i].freq_dev = freq_dev;
		return;
	}
}

static int mrg_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct device_node *np = dev->of_node, *child;
	struct cpufreq_policy *policy, *policies[MZ_MRG_MAX_POLICIES];
	struct cpufreq_frequency_table *ft, *prev;
	struct mrg_rule *ruler, *other;
	struct mrg_freq_device *freq_dev;
	struct sched_param param;
	int cpu, i, j, num = 0, ret = 0;

	param.sched_priority = MZ_MRG_THREAD_PRIO;

	memzero_explicit(policies,
			 min_t(unsigned int, nr_cpu_ids, MZ_MRG_MAX_POLICIES) *
				 sizeof(policies[0]));

	for (cpu = 0; cpu < nr_cpu_ids && cpu < MZ_MRG_MAX_POLICIES - 1; cpu++) {
		policy = cpufreq_cpu_get(cpu);
		if (!policy)
			continue;

		for (i = 0; i < num; i++)
			if (policies[i] == policy)
				break;
		if (i != num) {
			cpufreq_cpu_put(policy);
			continue;
		}

		policies[num] = policy;
		mrg_cpufreq_register(policy);

		ft = policy->freq_table;
		if (ft[0].frequency != CPUFREQ_ENTRY_INVALID) {
			prev = NULL;
			for (; ft->frequency != CPUFREQ_ENTRY_INVALID; ft++) {
				if (ft->frequency <= g_policy_max.freq)
					continue;
				g_policy_max.freq = ft->frequency;
				cpumask_copy(&g_policy_max.cpuset,
					     policy->related_cpus);
				prev = ft - 1;
			}
			if (prev)
				g_policy_max.unmask_freq = prev->frequency;
		}

		num++;
		cpufreq_cpu_put(policy);
	}

	pr_info("mrg policy query, count = %d max_freq = %u unmask_freq = %u\n",
		num, g_policy_max.freq, g_policy_max.unmask_freq);

	if (!num) {
		dev_err(dev, "empty cpufreq policy\n");
		return -ENODEV;
	}

	for_each_child_of_node(np, child) {
		ruler = devm_kzalloc(dev, sizeof(*ruler), GFP_KERNEL);
		if (IS_ERR_OR_NULL(ruler)) {
			dev_err(dev, "alloc ruler fail\n");
			ret = -ENOMEM;
			goto err_put_rules;
		}

		if (of_property_read_u32(child, "meizu,divider-cells",
					 &ruler->divider_num)) {
			dev_err(dev, "read divider cells fail\n");
			ret = -ENOENT;
			goto err_put_rules;
		}

		ruler->up_limit =
			of_find_property(child, "up_limit_enable", NULL) != NULL;
		ruler->dn_limit =
			of_find_property(child, "down_limit_enable", NULL) != NULL;
		ruler->thermal_enable =
			of_find_property(child, "thermal_enable", NULL) != NULL;
		ruler->master_vote_max =
			of_find_property(child, "master_vote_max", NULL) != NULL;
		ruler->user_mode_enable =
			of_find_property(child, "user_mode_enable", NULL) != NULL;

		ret = mrg_device_init(dev, &ruler->master_dev,
				      &ruler->master_num, ruler, child,
				      "meizu,mrg-master");
		if (ret)
			goto err_put_rules;

		ret = mrg_device_init(dev, &ruler->slave_dev,
				      &ruler->slave_num, ruler, child,
				      "meizu,mrg-slave");
		if (ret)
			goto err_put_rules;

		ruler->name = (char *)child->name;
		ruler->enable = !ruler->user_mode_enable;
		ruler->saved_enable = ruler->enable;

		ret = kobject_init_and_add(&ruler->kobj, &ktype_mrg, &dev->kobj,
					   "%s", child->name);
		if (ret) {
			dev_err(dev, "create kobj err %d\n", ret);
			goto err_put_rules;
		}

		list_for_each_entry(other, &g_mrg_rule_list, node) {
			if (other->master_num < ruler->master_num)
				continue;
			if (other->slave_num < ruler->slave_num)
				continue;
			if (other->coop_work)
				continue;
			for (i = 0; i < ruler->master_num; i++) {
				for (j = 0; j < other->master_num; j++)
					if (ruler->master_dev[i].np ==
					    other->master_dev[j].np)
						break;
				if (j == other->master_num)
					break;
			}
			if (i != ruler->master_num)
				continue;
			for (i = 0; i < ruler->slave_num; i++) {
				for (j = 0; j < other->slave_num; j++)
					if (ruler->slave_dev[i].np ==
					    other->slave_dev[j].np)
						break;
				if (j == other->slave_num)
					break;
			}
			if (i != ruler->slave_num)
				continue;
			ruler->coop_work = &other->exec_work;
			break;
		}

		if (!ruler->coop_work)
			kthread_init_work(&ruler->exec_work,
					  mrg_rule_update_work);

		spin_lock_init(&ruler->wip_lock);
		init_irq_work(&ruler->irq_work, mrg_irq_work);
		ruler->work_in_progress = false;
		list_add_tail(&ruler->node, &g_mrg_rule_list);
	}

	g_policy_max.rule_auto_disabled = false;
	spin_lock_init(&g_policy_max.lock);
	memset(&g_policy_max.cpuset, 0, sizeof(g_policy_max.cpuset));

	kthread_init_worker(&g_mrg_worker);
	g_mrg_work_thread =
		kthread_create(kthread_worker_fn, &g_mrg_worker, "mz-mrg");
	if (IS_ERR(g_mrg_work_thread)) {
		dev_err(dev, "create mrg thread fail\n");
		ret = PTR_ERR(g_mrg_work_thread);
		goto err_put_rules;
	}

	ret = sched_setscheduler_nocheck(g_mrg_work_thread, SCHED_FIFO,
					 &param);
	if (ret) {
		kthread_stop(g_mrg_work_thread);
		dev_err(dev, "%s: failed to set SCHED_FIFO\n", __func__);
		goto err_put_rules;
	}
	wake_up_process(g_mrg_work_thread);

	write_lock(&mrg_list_lock);
	list_for_each_entry(ruler, &g_mrg_rule_list, node) {
		list_for_each_entry(freq_dev, &g_mrg_cpufreq_list, node)
			_of_match_mrg_rule(freq_dev, ruler);
		list_for_each_entry(freq_dev, &g_mrg_devfreq_list, node)
			_of_match_mrg_rule(freq_dev, ruler);
	}
	WRITE_ONCE(g_mrg_initialized, true);
	write_unlock(&mrg_list_lock);

	list_for_each_entry(ruler, &g_mrg_rule_list, node)
		mrg_update_state(ruler, false);

	tracepoint_probe_register(&__tracepoint_android_vh_cpufreq_fast_switch,
				  mrg_cpufreq_freq_update, NULL);
	return 0;

err_put_rules:
	list_for_each_entry(ruler, &g_mrg_rule_list, node)
		kobject_del(&ruler->kobj);
	INIT_LIST_HEAD(&g_mrg_rule_list);
	return ret;
}

static int mrg_device_init(struct device *dev, struct mrg_device **mrg_dev,
			   int *dev_num, struct mrg_rule *ruler,
			   struct device_node *np, char *prop)
{
	struct of_phandle_args args;
	struct mrg_device *mdev;
	int i, num;
	unsigned int size;

	num = of_property_count_elems_of_size(np, prop, sizeof(u32));
	if (num < 1 || num % (ruler->divider_num + 1)) {
		dev_err(dev, "count %s err:%d\n", prop, num);
		return -ENOENT;
	}
	num /= ruler->divider_num + 1;
	*dev_num = num;

	*mrg_dev = devm_kzalloc(dev, num * sizeof(**mrg_dev), GFP_KERNEL);
	if (IS_ERR_OR_NULL(*mrg_dev)) {
		dev_err(dev, "alloc %s fail\n", prop);
		return -ENOMEM;
	}

	size = ruler->divider_num * sizeof(u32);
	if (size > MZ_MRG_DIVIDER_MAX) {
		dev_err(dev, "divider size too big:%u\n", size);
		return -ENOMEM;
	}

	for (i = 0; i < num; i++) {
		mdev = &(*mrg_dev)[i];
		mdev->divider = devm_kzalloc(dev, size, GFP_KERNEL);
		if (IS_ERR_OR_NULL(mdev->divider)) {
			dev_err(dev, "alloc %s%d fail\n", prop, i);
			return -ENOMEM;
		}
		if (of_parse_phandle_with_fixed_args(np, prop,
						     ruler->divider_num, i,
						     &args)) {
			dev_err(dev, "parse %s%d err\n", prop, i);
			return -ENOENT;
		}
		mdev->np = args.np;
		mdev->ruler = ruler;
		mdev->state = -1;
		mdev->max_freq = ~0UL;
		memcpy(mdev->divider, args.args, size);
	}

	return 0;
}

static void mrg_irq_work(struct irq_work *w)
{
	struct mrg_rule *ruler = container_of(w, struct mrg_rule, irq_work);

	kthread_queue_work(&g_mrg_worker,
			   ruler->coop_work ? ruler->coop_work :
					      &ruler->exec_work);
}

static void mrg_cpufreq_freq_update(void *data, struct cpufreq_policy *policy,
				    unsigned int *target_freq,
				    unsigned int old_freq)
{
	struct mrg_freq_device *freq_dev;
	struct mrg_rule *ruler;
	unsigned long flags;
	unsigned int cpu;

	if (!target_freq)
		return;

	spin_lock_irqsave(&g_policy_max.lock, flags);
	cpu = policy->cpu;
	if (cpumask_test_cpu(cpu, &g_policy_max.cpuset)) {
		if (g_policy_max.unmask_freq > *target_freq) {
			if (g_policy_max.rule_auto_disabled) {
				g_policy_max.rule_auto_disabled = false;
				spin_unlock_irqrestore(&g_policy_max.lock, flags);
				list_for_each_entry(ruler, &g_mrg_rule_list,
						    node) {
					if (!ruler->saved_enable)
						continue;
					ruler->enable = true;
					mrg_update_state(ruler, true);
				}
			} else {
				spin_unlock_irqrestore(&g_policy_max.lock, flags);
			}
		} else {
			if (g_policy_max.rule_auto_disabled) {
				spin_unlock_irqrestore(&g_policy_max.lock, flags);
				goto out;
			}
			g_policy_max.rule_auto_disabled = true;
			spin_unlock_irqrestore(&g_policy_max.lock, flags);
			list_for_each_entry(ruler, &g_mrg_rule_list, node) {
				ruler->enable = false;
				mrg_disable_rule(ruler);
			}
			goto out;
		}
	} else {
		if (g_policy_max.rule_auto_disabled) {
			spin_unlock_irqrestore(&g_policy_max.lock, flags);
			goto out;
		}
		spin_unlock_irqrestore(&g_policy_max.lock, flags);
	}

	if (IS_ERR_OR_NULL(policy))
		goto out;

	freq_dev = mrg_get_cpufreq_dev(policy->cpu);
	if (IS_ERR_OR_NULL(freq_dev))
		goto out;

	if (!list_empty(&freq_dev->master_list) ||
	    !list_empty(&freq_dev->slave_list))
		*target_freq = mrg_freq_check_limit(freq_dev, *target_freq);

	policy->cached_resolved_idx =
		cpufreq_frequency_table_target(policy, *target_freq,
					       CPUFREQ_RELATION_C);
	policy->cached_target_freq = *target_freq;
out:
	trace_mrg_freq_update(policy->cpu, *target_freq, old_freq);
}

static ssize_t show(struct kobject *kobj, struct attribute *attr, char *buf)
{
	struct mrg_rule *ruler = container_of(kobj, struct mrg_rule, kobj);
	struct mrg_attr *mattr = container_of(attr, struct mrg_attr, attr);

	if (!mattr->show)
		return -EIO;

	return mattr->show(ruler, buf);
}

static ssize_t store(struct kobject *kobj, struct attribute *attr,
		     const char *buf, size_t count)
{
	struct mrg_rule *ruler = container_of(kobj, struct mrg_rule, kobj);
	struct mrg_attr *mattr = container_of(attr, struct mrg_attr, attr);

	if (!mattr->store)
		return -EIO;

	return mattr->store(ruler, buf, count);
}

static ssize_t show_ruler_enable(const struct mrg_rule *ruler, char *buf)
{
	return scnprintf(buf, PAGE_SIZE, "%s\n",
			 ruler->enable ? "enabled" : "disabled");
}

static ssize_t store_ruler_enable(struct mrg_rule *ruler, const char *buf,
				  size_t count)
{
	int value = 0;

	if (sscanf(buf, "%d", &value) != 1)
		return -EINVAL;

	ruler->enable = !!value;
	ruler->saved_enable = !!value;
	if (value)
		mrg_update_state(ruler, true);
	else
		mrg_disable_rule(ruler);

	return count;
}

static void mrg_disable_rule(struct mrg_rule *ruler)
{
	unsigned long flags;

	spin_lock_irqsave(&ruler->wip_lock, flags);
	ruler->disable_rule = true;
	if (!ruler->work_in_progress) {
		ruler->work_in_progress = true;
		if (cpu_online(raw_smp_processor_id()))
			irq_work_queue(&ruler->irq_work);
		else
			irq_work_queue_on(&ruler->irq_work,
					  cpumask_first(cpu_online_mask));
	}
	spin_unlock_irqrestore(&ruler->wip_lock, flags);
}

static ssize_t show_ruler_freq_dev_list(const struct mrg_rule *ruler,
					char *buf)
{
	int i, len = 0;

	for (i = 0; i < ruler->slave_num; i++) {
		if (IS_ERR_OR_NULL(ruler->slave_dev[i].freq_dev))
			continue;
		len += scnprintf(buf + len, PAGE_SIZE - len, "slave%d:%s ",
				 i, ruler->slave_dev[i].freq_dev->np->full_name);
	}
	for (i = 0; i < ruler->master_num; i++) {
		if (IS_ERR_OR_NULL(ruler->master_dev[i].freq_dev))
			continue;
		len += scnprintf(buf + len, PAGE_SIZE - len, "master%d:%s ",
				 i,
				 ruler->master_dev[i].freq_dev->np->full_name);
	}
	len += scnprintf(buf + len, PAGE_SIZE - len, "\n");

	return len;
}

static void mrg_rule_update_work(struct kthread_work *work)
{
	struct mrg_rule *ruler = container_of(work, struct mrg_rule, exec_work);
	struct mrg_freq_device *freq_dev;
	unsigned long flags, min_freq, max_freq;
	bool disable;
	int i, cpu, ret;

	spin_lock_irqsave(&ruler->wip_lock, flags);
	disable = ruler->disable_rule;
	spin_unlock_irqrestore(&ruler->wip_lock, flags);

	cpus_read_lock();
	if (disable) {
		for (i = 0; i < ruler->slave_num; i++) {
			freq_dev = ruler->slave_dev[i].freq_dev;
			if (IS_ERR_OR_NULL(freq_dev))
				continue;
			if (cpumask_first_and(&freq_dev->cpus,
					      cpu_online_mask) >= nr_cpu_ids)
				goto out;
			if (freq_qos_update_request(&freq_dev->min_qos_req,
						    freq_dev->cpuinfo_min_freq /
							    MZ_MRG_AMP) < 0)
				goto out;
			if (freq_qos_update_request(&freq_dev->max_qos_req,
						    freq_dev->cpuinfo_max_freq /
							    MZ_MRG_AMP) < 0)
				goto out;
		}
	} else {
		for (i = 0; i < ruler->slave_num; i++) {
			freq_dev = ruler->slave_dev[i].freq_dev;
			if (IS_ERR_OR_NULL(freq_dev))
				continue;
			cpu = cpumask_first_and(&freq_dev->cpus,
						cpu_online_mask);
			if (cpu >= nr_cpu_ids)
				continue;
			if (g_mrg_initialized != 1)
				continue;

			min_freq = 0;
			max_freq = ~0UL;
			freq_dev = mrg_get_cpufreq_dev(cpu);
			if (IS_ERR_OR_NULL(freq_dev))
				continue;

			mrg_get_slave_freq_range(freq_dev, &min_freq, &max_freq);
			if (max_freq < freq_dev->amp)
				continue;
			if (max_freq / freq_dev->amp ==
				    freq_dev->prev_max_freq &&
			    min_freq / freq_dev->amp ==
				    freq_dev->prev_min_freq)
				continue;

			freq_dev->prev_max_freq = max_freq / freq_dev->amp;
			freq_dev->prev_min_freq = min_freq / freq_dev->amp;
			ret = freq_qos_update_request(&freq_dev->min_qos_req,
						      freq_dev->prev_min_freq);
			if (ret < 0)
				pr_err("fail to update min freq for CPU%d ret=%d\n",
				       cpu, ret);
			ret = freq_qos_update_request(&freq_dev->max_qos_req,
						      freq_dev->prev_max_freq);
			if (ret < 0)
				pr_err("fail to update max freq for CPU%d ret=%d\n",
				       cpu, ret);
		}
	}
	cpus_read_unlock();

out:
	spin_lock_irqsave(&ruler->wip_lock, flags);
	ruler->work_in_progress = false;
	spin_unlock_irqrestore(&ruler->wip_lock, flags);
}

static const struct sysfs_ops mrg_sysfs_ops = {
	.show = show,
	.store = store,
};

static struct mrg_attr ruler_enable = {
	.attr = { .name = "ruler_enable", .mode = 0640 },
	.show = show_ruler_enable,
	.store = store_ruler_enable,
};

static struct mrg_attr ruler_freq_dev_list = {
	.attr = { .name = "ruler_freq_dev_list", .mode = 0440 },
	.show = show_ruler_freq_dev_list,
};

static struct attribute *mrg_attrs[] = {
	&ruler_enable.attr,
	&ruler_freq_dev_list.attr,
	NULL,
};

static const struct attribute_group mrg_group = {
	.attrs = mrg_attrs,
};

static const struct attribute_group *mrg_groups[] = {
	&mrg_group,
	NULL,
};

static struct kobj_type ktype_mrg = {
	.sysfs_ops = &mrg_sysfs_ops,
	.default_groups = mrg_groups,
};

static const struct of_device_id mrg_of_match[] = {
	{ .compatible = "meizu,qcom-mrg" },
	{ },
};
MODULE_DEVICE_TABLE(of, mrg_of_match);

static struct platform_driver mrg_driver = {
	.probe = mrg_probe,
	.driver = {
		.name = "mz-mrg",
		.of_match_table = mrg_of_match,
	},
};

static int __init mrg_module_init(void)
{
	return platform_driver_register(&mrg_driver);
}
module_init(mrg_module_init);

static void __exit mrg_module_exit(void)
{
	platform_driver_unregister(&mrg_driver);
}
module_exit(mrg_module_exit);

MODULE_DESCRIPTION("Meizu Multiple Rail Governor Driver");
MODULE_LICENSE("GPL v2");
