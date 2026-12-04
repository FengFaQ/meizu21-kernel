// SPDX-License-Identifier: GPL-2.0
/*
 * mz_kshrink_slabd.c - reconstructed from vendor_dlkm/mz_kshrink_slabd.ko
 *
 * Async slab shrinker for Meizu's "kshrink" tuning.  A vendor hook on
 * android_vh_shrink_slab_bypass diverts the caller's shrink_slab() work to a
 * dedicated kthread running on a dedicated CPU, so the caller does not block
 * in reclaim.
 *
 * Facts recovered from the ROM module (all names below are taken verbatim from
 * its .symtab / .BTF):
 *
 *   struct async_slabd_parameter asp          (GLOBAL, .bss, 24 B)
 *   wait_queue_head_t shrink_slabd_wait       (GLOBAL, .bss, 24 B)
 *   static bool async_shrink_slabd_setup
 *   static struct task_struct *shrink_slabd_tsk
 *   static unsigned long (*shrink_slab)(gfp_t, int, struct mem_cgroup *, int)
 *   static struct proc_dir_entry *d_slabd_opt, *proc_node
 *   static struct reclaim_state async_reclaim_state
 *   static bool opt_enabled = true            (.data, 1 B)
 *
 * shrink_slab() is static in mm/vmscan.c and not exported, so the address is
 * obtained through mzprobe_lookup_function("shrink_slab") and called through a
 * function pointer (the ROM does an inline kCFI check, type id 0xc3b4beac).
 *
 * Evidence for every instruction below is in
 * 07-verify/REBUILD-mz_kshrink_slabd.md.
 */

#include <linux/atomic.h>
#include <linux/cpufreq.h>
#include <linux/cpumask.h>
#include <linux/freezer.h>
#include <linux/gfp.h>
#include <linux/kernel.h>
#include <linux/kthread.h>
#include <linux/memcontrol.h>
#include <linux/module.h>
#include <linux/proc_fs.h>
#include <linux/sched.h>
#include <linux/swap.h>
#include <linux/types.h>
#include <linux/uaccess.h>
#include <linux/wait.h>

#include <trace/hooks/vmscan.h>

/* Provided by mzprobe.ko: kallsyms lookup of any function by name. */
extern unsigned long mzprobe_lookup_function(const char *name);

struct async_slabd_parameter {
	struct mem_cgroup *shrink_slabd_memcg;
	gfp_t shrink_slabd_gfp_mask;
	atomic_t shrink_slabd_runnable;
	int shrink_slabd_nid;
	int priority;
};

struct async_slabd_parameter asp;
wait_queue_head_t shrink_slabd_wait;

static bool opt_enabled = true;
static bool async_shrink_slabd_setup;
static struct task_struct *shrink_slabd_tsk;
static unsigned long (*shrink_slab)(gfp_t gfp_mask, int nid,
				    struct mem_cgroup *memcg, int priority);
static struct proc_dir_entry *d_slabd_opt;
static struct proc_dir_entry *proc_node;
static struct reclaim_state async_reclaim_state;

/*
 * Called by consumers that want the shrink work deferred.  Returns false if the
 * helper is not up yet; true otherwise (including "already pending").
 */
bool wakeup_shrink_slabd(gfp_t gfp_mask, int nid, struct mem_cgroup *memcg,
			 int priority)
{
	if (!async_shrink_slabd_setup)
		return false;

	if (atomic_read(&asp.shrink_slabd_runnable) == 1)
		return true;

	asp.shrink_slabd_gfp_mask = gfp_mask;
	asp.shrink_slabd_memcg = memcg;
	asp.shrink_slabd_nid = nid;
	asp.priority = priority;
	atomic_set(&asp.shrink_slabd_runnable, 1);
	wake_up_interruptible(&shrink_slabd_wait);

	return true;
}

/*
 * The ROM is an LTO build: clang outlined the (static inline) cpumask_copy()
 * call below into a local function symbol, with cpu_online_mask constant
 * propagated into the body.  An out-of-tree non-LTO build inlines it instead,
 * which also exposes the destination object size to FORTIFY and adds a
 * fortify_panic() import the ROM does not have.  Keep the outlined shape --
 * same symbol name, same body -- so the module stays ABI-identical.
 */
static noinline void cpumask_copy_online(struct cpumask *dst)
	__asm__("cpumask_copy");
static noinline void cpumask_copy_online(struct cpumask *dst)
{
	bitmap_copy(cpumask_bits(dst), cpumask_bits(cpu_online_mask),
		    nr_cpu_ids);
}

/*
 * Pin the kthread to one CPU: take the online mask, remove the CPUs belonging
 * to the policy with the highest max_freq, and use (one of) the rest.
 */
void set_async_slabd_cpus(void)
{
	static bool set_slabd_cpus_success;
	struct cpufreq_policy *policy, *max_policy = NULL;
	unsigned int max_freq = 0;
	cpumask_var_t mask;
	unsigned int cpu;

	if (!async_shrink_slabd_setup)
		return;

	if (!set_slabd_cpus_success) {
		cpumask_copy_online(mask);

		for_each_possible_cpu(cpu) {
			policy = cpufreq_cpu_get(cpu);
			if (!policy)
				continue;
			if (policy->cpuinfo.max_freq >= max_freq) {
				max_freq = policy->cpuinfo.max_freq;
				max_policy = policy;
			}
		}

		cpumask_andnot(mask, mask, max_policy->related_cpus);
		cpu = cpumask_first(mask);
		if (cpu == nr_cpu_ids)
			return;

		set_cpus_allowed_ptr(shrink_slabd_tsk, mask);
		set_slabd_cpus_success = true;
	}
}

static int kshrink_slabd_func(void *p)
{
	current->flags |= PF_MEMALLOC | PF_KSWAPD;
	set_freezable();
	current->reclaim_state = &async_reclaim_state;

	asp.shrink_slabd_gfp_mask = 0;
	asp.shrink_slabd_nid = 0;
	asp.priority = 0;
	asp.shrink_slabd_memcg = NULL;
	atomic_set(&asp.shrink_slabd_runnable, 0);

	while (!kthread_should_stop()) {
		wait_event_freezable(shrink_slabd_wait,
				     atomic_read(&asp.shrink_slabd_runnable) == 1);
		set_async_slabd_cpus();
		shrink_slab(asp.shrink_slabd_gfp_mask, asp.shrink_slabd_nid,
			    asp.shrink_slabd_memcg, asp.priority);
		atomic_set(&asp.shrink_slabd_runnable, 0);
	}

	current->flags &= ~(PF_MEMALLOC | PF_KSWAPD);
	current->reclaim_state = NULL;

	return 0;
}

static void should_shrink_async(void *data, gfp_t gfp_mask, int nid,
				struct mem_cgroup *memcg, int priority,
				bool *bypass)
{
	if (!opt_enabled || !async_shrink_slabd_setup ||
	    (current->flags & PF_KSWAPD)) {
		*bypass = false;
		return;
	}

	*bypass = true;
	wakeup_shrink_slabd(gfp_mask, nid, memcg, priority);
}

static ssize_t proc_opt_enabled_read(struct file *file, char __user *buf,
				     size_t count, loff_t *ppos)
{
	char tmp[30] = {0};
	int len;

	len = snprintf(tmp, sizeof(tmp), "%s\n",
		       opt_enabled ? "enabled" : "disabed");
	return simple_read_from_buffer(buf, count, ppos, tmp, len);
}

static ssize_t proc_opt_enabled_write(struct file *file,
				      const char __user *buf, size_t count,
				      loff_t *ppos)
{
	char tmp[20] = {0};
	size_t len = min(count, sizeof(tmp) - 1);

	if (copy_from_user(tmp, buf, len))
		return -EFAULT;

	tmp[len] = '\0';
	opt_enabled = tmp[0] != '0';
	printk("%s opt_enabled %d\n", __func__, opt_enabled);

	return len;
}

static const struct proc_ops proc_opt_enabled_fops = {
	.proc_read = proc_opt_enabled_read,
	.proc_write = proc_opt_enabled_write,
};

static int __init shrink_async_init(void)
{
	int ret;

	shrink_slab = (void *)mzprobe_lookup_function("shrink_slab");
	printk(KERN_INFO "shrink_async: %s shrink_slab_addr %#lx\n", __func__,
	       (unsigned long)shrink_slab);
	if (!shrink_slab) {
		printk(KERN_INFO "shrink_async: %s fail to get shrink_slab_addr\n",
		       __func__);
		return -EINVAL;
	}

	ret = register_trace_android_vh_shrink_slab_bypass(should_shrink_async,
							   NULL);
	if (ret) {
		printk(KERN_ERR "shrink_async: register_trace_android_vh_shrink_slab_bypass failed! ret=%d\n",
		       ret);
		return ret;
	}

	init_waitqueue_head(&shrink_slabd_wait);

	/*
	 * The ROM sends both failure kinds (ERR_PTR and NULL) to the single block
	 * below; keep the same control flow so the generated code matches.
	 */
	shrink_slabd_tsk = kthread_create(kshrink_slabd_func, NULL,
					  "kshrink_slabd");
	if (!IS_ERR(shrink_slabd_tsk)) {
		wake_up_process(shrink_slabd_tsk);
		if (!shrink_slabd_tsk)
			goto tsk_fail;
	} else
		goto tsk_fail;

	d_slabd_opt = proc_mkdir("mz_slabd_opt", NULL);
	if (!d_slabd_opt)
		printk(KERN_ERR "shrink_async: failed to create proc dir d_slabd_opt\n");
	else {
		proc_node = proc_create("enabled", 0666, d_slabd_opt,
					&proc_opt_enabled_fops);
		if (!proc_node)
			printk(KERN_ERR "shrink_async: failed to create proc node d_slabd_opt enabled\n");
	}

	async_shrink_slabd_setup = true;
	printk(KERN_INFO "shrink_async: kshrink_async succeed!\n");

	return 0;

tsk_fail:
	printk(KERN_ERR "shrink_async: Failed to start shrink_slabd on node 0\n");
	ret = PTR_ERR(shrink_slabd_tsk);
	shrink_slabd_tsk = NULL;
	return ret;
}

static void __exit shrink_async_exit(void)
{
	unregister_trace_android_vh_shrink_slab_bypass(should_shrink_async, NULL);
	printk(KERN_INFO "shrink_async: shrink_async exit succeed!\n");
}

module_init(shrink_async_init);
module_exit(shrink_async_exit);

MODULE_LICENSE("GPL v2");
