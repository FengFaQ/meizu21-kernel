// SPDX-License-Identifier: GPL-2.0
/*
 * mz_debug_vendor_hooks - Meizu debug vendor hook driver.
 *
 * Reconstructed from the vendor mz_debug_vendor_hooks.ko (ROM image:
 * llvm-objdump + ROM split BTF).  The module is a platform driver that
 * only lives to register two Android vendor hooks ("debug" probes that
 * log scheduling/signal activity):
 *
 *   android_vh_do_send_sig_info(sig, killer, dst)
 *       -> send_signal_handler()  logs sender/recipient and dst state
 *   android_rvh_sched_setaffinity(p, in_mask, retval)
 *       -> set_affinity_handler() logs when the task's allowed cpuset
 *          differs from the requested affinity mask
 *
 * Both hooks are registered from probe() with data == NULL.  The
 * restricted (rvh) hook cannot be unregistered, so remove() only undoes
 * the do_send_sig_info registration.
 *
 * NOTE: the ROM .comment says the original was built with clang LTO; the
 * source text below is a reconstruction.  Equivalence is asserted at the
 * machine-code level (see 07-verify/REBUILD-mz_debug_vendor_hooks.md).
 */

#include <linux/bitops.h>
#include <linux/cpumask.h>
#include <linux/cpuset.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_device.h>
#include <linux/platform_device.h>
#include <linux/sched.h>
#include <linux/sched/signal.h>
#include <linux/types.h>
#include <trace/hooks/sched.h>
#include <trace/hooks/signal.h>

/*
 * Same table as the kernel's task_index_to_char() (include/linux/sched.h),
 * but as strings to feed printk's %s: index is fls() of the TASK_REPORT
 * state word, see get_task_state().
 */
static const char * const task_state_array[] = {
	"R", "S", "D", "T", "t", "X", "Z", "P", "I",
};

/*
 * Signals that are deliberately not logged: SIGUSR1(10), SIGSEGV(11),
 * SIGPIPE(13), SIGCHLD(17); anything above 31 is ignored as well (the
 * original uses a 32-bit mask, so >=32 cannot be represented).
 */
#define MZ_DEBUG_SKIP_SIGS	0x22c00u

static const char *get_task_state(struct task_struct *tsk);

void send_signal_handler(void *data, int sig,
			struct task_struct *cur, struct task_struct *dst)
{
	if (sig > 31)
		return;
	if (sig >= 0 && sig <= SIGCHLD &&
	    (MZ_DEBUG_SKIP_SIGS & (1u << sig)))
		return;

	pr_info("MZ VendorHooks: [%d:%s] sig %d to [%d:%s] state=%s\n",
	       cur->pid, cur->comm, sig, dst->pid, dst->comm,
	       get_task_state(dst));
}

/* Equivalent of task_state_index() + task_index_to_char(), as a string. */
static noinline const char *get_task_state(struct task_struct *tsk)
{
	unsigned int tsk_state = READ_ONCE(tsk->__state);
	unsigned int state = (tsk_state | tsk->exit_state) & TASK_REPORT;

	if (tsk_state == TASK_IDLE)
		state = TASK_REPORT_IDLE;
	if (tsk_state == TASK_RTLOCK_WAIT)
		state = TASK_UNINTERRUPTIBLE;

	return task_state_array[fls(state)];
}

void set_affinity_handler(void *data, struct task_struct *p,
			  const struct cpumask *in_mask, int *retval)
{
	struct cpumask mask = { };
	unsigned int allowed = 0, wanted = 0;
	int i;

	cpuset_cpus_allowed(p, &mask);
	for (i = 0; i < NR_CPUS; i++) {
		if (cpumask_test_cpu(i, &mask))
			allowed |= 1u << i;
		if (cpumask_test_cpu(i, in_mask))
			wanted |= 1u << i;
	}
	if (allowed != wanted)
		pr_info("MZ VendorHooks: set affinity, s:%s-%d, o:%s-%d-"
			"allowed mask:%x-" "new mask:%x\n",
			current->comm, current->pid, p->comm, p->pid,
			allowed, wanted);
}

static int mz_debug_vendor_hooks_driver_probe(struct platform_device *pdev)
{
	int ret;

	ret = register_trace_android_vh_do_send_sig_info(send_signal_handler,
							NULL);
	if (ret) {
		pr_err("MZ VendorHooks: register_trace_android_vh_do_send_sig_info fail, ret=%d\n",
		       ret);
		return ret;
	}

	ret = register_trace_android_rvh_sched_setaffinity(set_affinity_handler,
							  NULL);
	if (ret) {
		pr_err("MZ VendorHooks: register_trace_android_rvh_sched_setaffinity fail, ret=%d\n",
		       ret);
		return ret;
	}

	return ret;
}

static int mz_debug_vendor_hooks_driver_remove(struct platform_device *pdev)
{
	unregister_trace_android_vh_do_send_sig_info(send_signal_handler, NULL);

	return 0;
}

static const struct of_device_id mz_debug_vendor_hooks_of_match[] = {
	{ .compatible = "meizu,debug-vendor-hooks" },
	{ }
};
MODULE_DEVICE_TABLE(of, mz_debug_vendor_hooks_of_match);

static struct platform_driver mz_debug_vendor_hooks_driver = {
	.probe = mz_debug_vendor_hooks_driver_probe,
	.remove = mz_debug_vendor_hooks_driver_remove,
	.driver = {
		.name = "meizu-debug-vendor-hooks",
		.of_match_table = mz_debug_vendor_hooks_of_match,
	},
};

/*
 * The ROM was built with clang LTO (+lto in .comment), which folds the alias
 * that module_init()/module_exit() create into the aliasee and leaves only
 * `init_module` / `cleanup_module` in .symtab.  This tree is not LTO built,
 * so module_init(initfn) would emit a second function symbol for initfn.
 * Open-code the two non-alias parts of the macro to keep the same symbol set
 * and the same .init.data/.exit.data pointer words as the ROM.
 */
int __init init_module(void)
{
	return platform_driver_register(&mz_debug_vendor_hooks_driver);
}

void __exit cleanup_module(void)
{
	platform_driver_unregister(&mz_debug_vendor_hooks_driver);
}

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

MODULE_DESCRIPTION("MEIZU Debug Vendor Hooks Driver");
MODULE_AUTHOR("baihaowen@mz.com>");
MODULE_LICENSE("GPL v2");
