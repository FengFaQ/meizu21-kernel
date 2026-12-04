// SPDX-License-Identifier: GPL-2.0-only
/*
 * Meizu Enhanced Qcom Watchdog Driver
 *
 * Reconstruction of the ROM vendor_ramdisk module mz_enhance_qcom_wdog.ko
 * (Meizu 21 / M2461 / SM8650 / 6.1.25).  The module exports three helpers that
 * the Meizu build of qcom_wdt_core.ko calls from its bark handler / pet
 * kthread:
 *
 *   mz_dump_cpu_online_smp_call()   - dump cpu_online_mask + last smp_call info
 *   mz_get_cpu_ping_mask(mask, arr) - online cpus that got irqs since last pet
 *   mz_dump_wdog_cpu(task)          - dump watchdog kthread's CPU + top irqs
 *
 * Every function body, global layout and the three export CRCs are taken from
 * the ROM machine code (see 07-verify/REBUILD-mz_enhance_qcom_wdog.md).
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/types.h>
#include <linux/slab.h>
#include <linux/sched.h>
#include <linux/cpumask.h>
#include <linux/percpu.h>
#include <linux/irq.h>
#include <linux/irqdesc.h>
#include <linux/interrupt.h>
#include <linux/printk.h>

#define MASK_SIZE		32
/* irq counters are allocated for MAX_IRQ_NUM entries (4800 B = 1200 * 4) */
#define MAX_IRQ_NUM		1200
/* nr of "hottest irq" slots kept by print_top10_irqs() */
#define NR_TOP_HITTERS		10

/*
 * The ROM tests bit 13 of
 * irq_desc->core_internal_state__do_not_mess_with_it (byte load at +0x85,
 * tbnz #5) next to IRQ_PER_CPU|IRQ_PER_CPU_DEVID in status_use_accessors.
 */
#define IRQ_CORE_NO_BALANCING	(1 << 13)

/*
 * irq stat snapshots.  Block scoped statics in the original source (clang
 * emitted them as o_irq_counter.0 .. .3); kept as file statics here with the
 * ROM's exact .bss offsets.
 */
static unsigned int o_irq_counter_prev __aligned(8);	/* .bss+0x30 (4 B) */
static unsigned int o_irq_counter_delta __aligned(8);	/* .bss+0x38 (4 B) */
static unsigned int *o_irq_counter_old;		/* .bss+0x40 (8 B) */
static unsigned int *o_irq_counter_cur;		/* .bss+0x48 (8 B) */
static int irqno_sort[NR_TOP_HITTERS];		/* .bss+0x50 (40 B) */

/* last smp_call_function_*() information, printed by the dump helper */
int smp_call_any_cpu;				/* .bss+0x20 (4 B, GLOBAL) */
unsigned long smp_call_many_cpumask;		/* .bss+0x28 (8 B, GLOBAL) */

/*
 * Per-irq interrupt count.  Per-cpu interrupts are summed over the possible
 * cpus, everything else uses irq_desc->tot_count (ROM +0x80/+0x85/+0x90).
 */
static inline unsigned int mz_irq_count(unsigned int irq)
{
	struct irq_desc *desc = irq_to_desc(irq);
	unsigned int sum = 0;
	int cpu;

	if (!desc || !desc->kstat_irqs)
		return 0;

	if (!(desc->status_use_accessors & (IRQ_PER_CPU | IRQ_PER_CPU_DEVID)) &&
	    !(desc->core_internal_state__do_not_mess_with_it &
	      IRQ_CORE_NO_BALANCING))
		return desc->tot_count;

	for_each_possible_cpu(cpu)
		sum += *per_cpu_ptr(desc->kstat_irqs, cpu);

	return sum;
}

/* Snapshot the irq statistics, keeping "total" and "delta since last pet". */
static void update_irq_counter(void)
{
	int irq;
	unsigned int count, total = 0;

	BUG_ON(nr_irqs > MAX_IRQ_NUM);

	if (!o_irq_counter_cur || !o_irq_counter_old)
		return;

	for (irq = 0; irq < nr_irqs; irq++) {
		struct irq_desc *desc = irq_to_desc(irq);

		if (!desc)
			continue;

		count = mz_irq_count(irq);
		if (!desc->action && !count)
			continue;

		o_irq_counter_cur[irq] = count > o_irq_counter_old[irq] ?
					 count - o_irq_counter_old[irq] : 0;
		o_irq_counter_old[irq] = count;
		total += count;
	}

	o_irq_counter_delta = total - o_irq_counter_prev;
	o_irq_counter_prev = total;
}

/* Print the ten irqs that fired most often since the previous pet. */
static void print_top10_irqs(void)
{
	struct irq_desc *desc;
	unsigned int count;
	int i, j, irq;

	for (i = 0; i < NR_TOP_HITTERS; i++)
		irqno_sort[i] = -1;

	for (irq = 0; irq < nr_irqs; irq++) {
		count = o_irq_counter_cur[irq];
		for (i = 0; i < NR_TOP_HITTERS; i++) {
			if (irqno_sort[i] == -1 ||
			    count > o_irq_counter_cur[irqno_sort[i]]) {
				for (j = NR_TOP_HITTERS - 1; j > i; j--)
					irqno_sort[j] = irqno_sort[j - 1];
				irqno_sort[i] = irq;
				break;
			}
		}
	}

	printk(KERN_INFO "Top10 irqs since last: ");
	for (i = 0; i < NR_TOP_HITTERS; i++) {
		irq = irqno_sort[i];
		desc = irq_to_desc(irq);
		if (!desc || !desc->action)
			continue;
		/* ROM string is exactly "%s(%d):%u" (.rodata.str1.1+0xba):
		 * no KERN_* prefix, no trailing newline -- a continuation
		 * line logged at the default loglevel. */
		printk("%s(%d):%u", desc->action->name, irq,
		       o_irq_counter_cur[irq]);
	}

	printk(KERN_INFO "Total: %u\n", o_irq_counter_delta);
}

void mz_dump_cpu_online_smp_call(void)
{
	static char alive_mask_buf[MASK_SIZE];
	cpumask_t avail_mask = { 0 };

	cpumask_copy(&avail_mask, cpu_online_mask);
	scnprintf(alive_mask_buf, MASK_SIZE, "%*pb1",
		  cpumask_pr_args(&avail_mask));
	printk(KERN_INFO "cpu avail mask %s\n", alive_mask_buf);
	printk(KERN_INFO "cpu of last smp_call_function_any: %d\n",
	       smp_call_any_cpu);
	printk(KERN_INFO "cpumask of last smp_call_function_many: 0x%lx\n",
	       smp_call_many_cpumask);
}
EXPORT_SYMBOL(mz_dump_cpu_online_smp_call);

void mz_get_cpu_ping_mask(cpumask_t *ping_mask, int *cpu_pc_state)
{
	cpumask_t avail_mask = { 0 };
	int cpu;

	update_irq_counter();

	cpumask_copy(ping_mask, cpu_online_mask);
	cpumask_copy(&avail_mask, cpu_online_mask);

	for_each_cpu(cpu, cpu_online_mask) {
		/* drop cpus that sit in a low power state (ROM: cbz skips clear) */
		if (cpu_pc_state[cpu])
			cpumask_clear_cpu(cpu, ping_mask);
	}

	printk(KERN_INFO
	       "[mz_wdog]cpu avail mask: 0x%lx; ping mask: 0x%lx; irqs since last: %u\n",
	       cpumask_bits(&avail_mask)[0], cpumask_bits(ping_mask)[0],
	       o_irq_counter_delta);

	print_top10_irqs();
}
EXPORT_SYMBOL(mz_get_cpu_ping_mask);

void mz_dump_wdog_cpu(struct task_struct *task)
{
	update_irq_counter();
	print_top10_irqs();

	printk(KERN_EMERG "Watchdog work is pending at CPU(%d)\n",
	       task_cpu(task));
}
EXPORT_SYMBOL(mz_dump_wdog_cpu);

static int __init init_mz_watchdog(void)
{
	/* ROM level is KERN_WARNING ("\0014"), not KERN_ERR: see
	 * .rodata.str1.1+0x131 / +0x146. */
	printk(KERN_WARNING "[MZ_WD] %s: start!\n", "mz_wd_init");
	printk(KERN_WARNING "[MZ_WD] %s: start\n", __func__);

	if (!o_irq_counter_old) {
		o_irq_counter_old = kzalloc(MAX_IRQ_NUM * sizeof(unsigned int),
					    GFP_KERNEL);
		if (!o_irq_counter_old)
			goto err;
	}

	if (!o_irq_counter_cur) {
		o_irq_counter_cur = kzalloc(MAX_IRQ_NUM * sizeof(unsigned int),
					    GFP_KERNEL);
		if (!o_irq_counter_cur) {
			kfree(o_irq_counter_old);
			goto err;
		}
	}

	return 0;
err:
	printk(KERN_ERR "Failed to init mz watchlog");
	return -ENOMEM;
}
module_init(init_mz_watchdog);

MODULE_DESCRIPTION("Meizu Enhanced Qcom Watchdog Driver");
MODULE_AUTHOR("<baihaowen@meizu.com>");
MODULE_LICENSE("GPL");
