// SPDX-License-Identifier: GPL-2.0
/*
 * mz_hang_dump.c - reconstructed from vendor_dlkm/mz_hang_dump.ko
 *
 * Meizu "hang dump": hooks android_vh_show_mem to print a per-process memory
 * table, a dma-buf ("ion") summary and a dump of the biggest slab caches, then
 * queues a work item that issues the sysrq 'w'/'l' dumps.  A volume-key
 * sequence ("wdbite trigger") can force the emergency dump through an irq_work.
 *
 * Facts recovered from the ROM module (names verbatim from its .symtab/.BTF):
 *
 *   int mhd_dump_in_progress            (GLOBAL, exported, .bss 4 B)
 *   void (*kgsl_usage)(void)            (GLOBAL, exported GPL, .bss 8 B)
 *   int dump_processes(void)            (GLOBAL)
 *   void android_vh_show_mem(void *data, unsigned int filter,
 *                            nodemask_t *nodemask)  (GLOBAL)
 *   static struct input_handler mhd_handler          (.data 128 B)
 *   static struct mutex mhd_mutex                    (.data 48 B)
 *   static DECLARE_WORK(mhd_sysrq_work, mhd_sysrq)   (.data 48 B)
 *   static int wdbite_trigger_pattern[13]            (.data 52 B)
 *   static struct irq_work mhd_dump_work             (.bss 32 B)
 *
 * Functions that the kernel does not export are resolved with
 * kallsyms_lookup_name(), which the ROM itself looks up through a kprobe on
 * "kallsyms_lookup_name" (pre_handler returns 0 and lets the probe continue).
 *
 * All evidence is in 07-verify/REBUILD-mz_hang_dump.md.
 */

#include <linux/atomic.h>
#include <linux/cred.h>
#include <linux/delay.h>
#include <linux/dma-buf.h>
#include <linux/errno.h>
#include <linux/fdtable.h>
#include <linux/fs.h>
#include <linux/input.h>
#include <linux/irq_work.h>
#include <linux/kernel.h>
#include <linux/kprobes.h>
#include <linux/ktime.h>
#include <linux/mm.h>
#include <linux/mmzone.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/oom.h>
#include <linux/panic.h>
#include <linux/pid.h>
#include <linux/printk.h>
#include <linux/rcupdate.h>
#include <linux/sched.h>
#include <linux/sched/debug.h>
#include <linux/sched/signal.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/string.h>
#include <linux/swap.h>
#include <linux/sysrq.h>
#include <linux/types.h>
#include <linux/vmstat.h>
#include <linux/workqueue.h>

#include <linux/android_debug_symbols.h>
#include <linux/qcom_dma_heap.h>

#include <trace/hooks/mm.h>

/* Provided by mz_info.ko (depends=...mz_info). */
extern bool is_minidump(void);

/* Static in mm/oom_kill.c, reached through kallsyms_lookup_name(). */
extern int sysctl_oom_dump_tasks;

/* mm/slab.h is not a public header; the ROM was built in-tree and used it. */
#include <slab.h>

/*
 * Exported to other Meizu modules: mhd_dump_in_progress lets a peer avoid
 * dumping while a dump is already running; kgsl_usage is an optional hook.
 */
int mhd_dump_in_progress;
EXPORT_SYMBOL(mhd_dump_in_progress);

void (*kgsl_usage)(void);
EXPORT_SYMBOL_GPL(kgsl_usage);

static struct task_struct *(*_mz_find_lock_task_mm)(struct task_struct *p);
static void (*_mz_sched_show_task)(struct task_struct *p);
static int *_mz_console_printk;
static void *(*_mz_android_debug_symbol)(enum android_debug_symbol symbol);

static bool mhd_do_panic;
static struct irq_work mhd_dump_work;
static unsigned long (*kallsyms_lookup_name_sym)(const char *name);

static int mhd_connect(struct input_handler *handler, struct input_dev *dev,
		       const struct input_device_id *id);
static void mhd_disconnect(struct input_handle *handle);
static void mhd_event(struct input_handle *handle, unsigned int type,
		      unsigned int code, int value);
static void mhd_events(struct input_handle *handle,
		       const struct input_value *vals, unsigned int count);
static void mhd_dump(struct irq_work *irq_work);
static void mhd_sysrq(struct work_struct *work);
static void mhd_panic(void);
static int _kallsyms_lookup_kprobe(struct kprobe *p, struct pt_regs *regs);

static const char *const task_state_array[] = {
	"R (running)",
	"S (sleeping)",
	"D (disk sleep)",
	"T (stopped)",
	"t (tracing stop)",
	"X (dead)",
	"Z (zombie)",
	"P (parked)",
	"I (idle)",
};

static DECLARE_WORK(mhd_sysrq_work, mhd_sysrq);
static DEFINE_MUTEX(mhd_mutex);

static const struct input_device_id mhd_ids[] = {
	{
		.flags = INPUT_DEVICE_ID_MATCH_EVBIT |
			 INPUT_DEVICE_ID_MATCH_KEYBIT,
		.evbit = { BIT_MASK(EV_KEY) },
	},
	{ },
};

static struct input_handler mhd_handler = {
	.event = mhd_event,
	.events = mhd_events,
	.connect = mhd_connect,
	.disconnect = mhd_disconnect,
	.name = "mhd",
	.id_table = mhd_ids,
};

/*
 * The ROM keeps the pressed-key match index in the last (13th) slot of the
 * table: .data+0x110 is read/written by both mhd_events() and mhd_dump(),
 * and wdbite_trigger_pattern is a 52-byte local object (13 x int).
 */
#define WDBITE_PATTERN_LEN	12
#define WDBITE_STATE		wdbite_trigger_pattern[WDBITE_PATTERN_LEN]

static int wdbite_trigger_pattern[WDBITE_PATTERN_LEN + 1] = {
	KEY_VOLUMEUP, KEY_VOLUMEUP, KEY_VOLUMEUP, KEY_VOLUMEUP, KEY_VOLUMEUP,
	KEY_VOLUMEUP, KEY_VOLUMEDOWN, KEY_VOLUMEDOWN, KEY_VOLUMEDOWN,
	KEY_VOLUMEDOWN, KEY_VOLUMEDOWN, KEY_VOLUMEDOWN,
};

int dump_processes(void)
{
	struct task_struct *p, *t;
	struct mm_struct *mm;
	struct signal_struct *sig;
	unsigned int state;

	printk(KERN_INFO "mhd: ==============  show processes  =============\n");
	printk(KERN_INFO "mhd:    pid   ppid    uid total_vm pgtab_byt      adj score_adj      rss   rss_anon   swapents    rssfile        chp            state task_name\n");

	rcu_read_lock();
	for_each_process(p) {
		t = _mz_find_lock_task_mm(p);
		if (!t)
			continue;

		if (t->flags & PF_KTHREAD) {
			spin_unlock(&t->alloc_lock);
			continue;
		}

		mm = t->mm;
		sig = t->signal;
		state = READ_ONCE(t->__state);

		printk(KERN_INFO "mhd: %6d %6d %6d %8lu %8lu %8d %8d %10lu %10lu %10lu %10lu %10lu %16s %c%s\n",
		       t->pid,
		       pid_alive(t) ? t->real_parent->pid : 0,
		       __task_cred(t)->uid.val,
		       mm->total_vm,
		       atomic_long_read(&mm->pgtables_bytes),
		       sig->oom_score_adj * 18 / 1000,
		       (int)sig->oom_score_adj,
		       get_mm_rss(mm),
		       get_mm_counter(mm, MM_ANONPAGES),
		       get_mm_counter(mm, MM_SWAPENTS),
		       get_mm_counter(mm, MM_FILEPAGES),
		       0UL,
		       task_state_array[task_state_index(t)],
		       (state & (TASK_FROZEN | TASK_FREEZABLE)) ? '*' : ' ',
		       t->comm);

		spin_unlock(&t->alloc_lock);
	}

	printk(KERN_INFO "mhd: start show key memory processes:\n");
	for_each_process(p) {
		if (p->real_parent && p->real_parent->pid > 2)
			continue;

		spin_lock(&p->alloc_lock);
		if (!strncmp(p->comm, "kswapd", 6) ||
		    !strncmp(p->comm, "smartswapd", 10))
			_mz_sched_show_task(p);
		spin_unlock(&p->alloc_lock);
	}
	rcu_read_unlock();

	return 0;
}

void android_vh_show_mem(void *data, unsigned int filter, nodemask_t *nodemask)
{
	struct task_struct *p;
	struct mutex *slab_mutex;
	struct list_head *slab_caches;
	struct kmem_cache *s;
	struct slabinfo sinfo;
	unsigned long slab_reclaim, slab_unreclaim;
	unsigned long total;

	printk(KERN_INFO "mhd: =================== mem info ====================\n");

	slab_reclaim = atomic_long_read(&vm_node_stat[NR_UNEVICTABLE]) << 12;
	slab_unreclaim = atomic_long_read(&vm_node_stat[NR_SLAB_RECLAIMABLE_B]) << 12;

	printk(KERN_INFO "mhd: MemAvailable:   %8ld kB\n",
	       si_mem_available() << 2);
	printk(KERN_INFO "mhd: ZramUsed:       %8lu kB\n",
	       atomic_long_read(&vm_zone_stat[NR_ZSPAGES]) << 2);
	printk(KERN_INFO "mhd: slab_reclaim=%lu slab_unreclaim=%lu SLAB_PRINT=%lu\n",
	       slab_reclaim, slab_unreclaim, 0x32000000UL);

	if (slab_reclaim > 0x32000000UL || slab_unreclaim > 0x32000000UL) {
		slab_mutex = _mz_android_debug_symbol(ADS_SLAB_MUTEX);
		slab_caches = _mz_android_debug_symbol(ADS_SLAB_CACHES);
		if (!slab_mutex || !slab_caches) {
			printk(KERN_ERR "mhd: fail to fetch addrs of slab symbols");
		} else if (!mutex_trylock(slab_mutex)) {
			printk(KERN_WARNING "mhd: excessive unreclaimable slab but cannot dump stats\n");
		} else {
			printk(KERN_INFO "mhd: =============== Unreclaimable slab ==============\n");
			printk(KERN_INFO "mhd: Name                      Used          Total\n");
			total = 0;
			list_for_each_entry(s, slab_caches, list) {
				if (s->flags & SLAB_RECLAIM_ACCOUNT)
					continue;
				get_slabinfo(s, &sinfo);
				if (!sinfo.num_objs)
					continue;
				if (sinfo.num_objs * s->size > 512000)
					printk(KERN_INFO "mhd: %-17s %10luKB %10luKB\n",
					       s->name,
					       sinfo.active_objs * s->size >> 10,
					       sinfo.num_objs * s->size >> 10);
				total += sinfo.num_objs * s->size;
			}
			printk(KERN_INFO "mhd: Totol unreclaimable slab size: %luKB\n",
			       total >> 10);
			mutex_unlock(slab_mutex);
		}

		slab_mutex = _mz_android_debug_symbol(ADS_SLAB_MUTEX);
		slab_caches = _mz_android_debug_symbol(ADS_SLAB_CACHES);
		if (!slab_mutex || !slab_caches) {
			printk(KERN_ERR "mhd: fail to fetch addrs of slab symbols");
		} else if (!mutex_trylock(slab_mutex)) {
			printk(KERN_WARNING "mhd: excessive unreclaimable slab but cannot dump stats\n");
		} else {
			printk(KERN_INFO "mhd: ============== reclaimable slab ===============\n");
			printk(KERN_INFO "mhd: Name                      Used          Total\n");
			total = 0;
			list_for_each_entry(s, slab_caches, list) {
				if (!(s->flags & SLAB_RECLAIM_ACCOUNT))
					continue;
				get_slabinfo(s, &sinfo);
				if (!sinfo.num_objs)
					continue;
				if (sinfo.num_objs * s->size > 512000)
					printk(KERN_INFO "mhd: %-17s %10luKB %10luKB\n",
					       s->name,
					       sinfo.active_objs * s->size >> 10,
					       sinfo.num_objs * s->size >> 10);
				total += sinfo.num_objs * s->size;
			}
			printk(KERN_INFO "mhd: Totol reclaimable slab size: %luKB\n",
			       total >> 10);
			mutex_unlock(slab_mutex);
		}
	}

	rcu_read_lock();
	printk(KERN_INFO "mhd: =================== task ion ====================\n");
	for_each_process(p) {
		struct files_struct *files;
		struct fdtable *fdt;
		unsigned long ion_size = 0;
		unsigned int i;

		spin_lock(&p->alloc_lock);
		files = p->files;
		if (!files)
			goto unlock;
		fdt = files_fdtable(files);
		if (!fdt->fd || !fdt->max_fds)
			goto unlock;
		for (i = 0; i < fdt->max_fds; i++) {
			struct file *file = fdt->fd[i];
			struct dma_buf *dmabuf;

			if (!file)
				continue;
			if (qcom_is_dma_buf_file(file)) {
				dmabuf = file->private_data;
				ion_size += dmabuf->size >> 10;
			}
		}
		if (ion_size)
			printk(KERN_INFO "mhd: %-17s(pid:%-6d) size: %14ldkB\n",
			       p->comm, p->pid, ion_size);
unlock:
		spin_unlock(&p->alloc_lock);
	}
	rcu_read_unlock();

	dump_processes();
	queue_work_on(WORK_CPU_UNBOUND, system_wq, &mhd_sysrq_work);
}

static void mhd_sysrq(struct work_struct *work)
{
	int saved_loglevel;

	if (!mutex_trylock(&mhd_mutex))
		return;

	saved_loglevel = _mz_console_printk[0];
	_mz_console_printk[0] = 15;
	printk(KERN_INFO "mhd: start dump system state\n");

	mhd_dump_in_progress = 1;
	if (kgsl_usage)
		kgsl_usage();
	handle_sysrq('w');
	handle_sysrq('l');

	_mz_console_printk[0] = saved_loglevel;
	mhd_dump_in_progress = 0;
	if (mhd_do_panic == 1)
		mhd_panic();

	mutex_unlock(&mhd_mutex);
}

static noinline void mhd_panic(void)
{
	msleep(1000);
	if (is_minidump())
		return;
	panic("trigger emergency system dump\n");
}

static __always_inline unsigned long
__mz_kallsyms_lookup_name(const char *name)
{
	struct kprobe kp = { };
	int ret;

	kp.symbol_name = "kallsyms_lookup_name";
	kp.pre_handler = _kallsyms_lookup_kprobe;

	if (kallsyms_lookup_name_sym)
		return kallsyms_lookup_name_sym(name);

	ret = register_kprobe(&kp);
	if (ret < 0) {
		printk(KERN_INFO "mhd: register kallsyms_lookup_name failed with %d\n",
		       ret);
		kallsyms_lookup_name_sym = NULL;
	} else {
		kallsyms_lookup_name_sym = (void *)kp.addr;
		unregister_kprobe(&kp);
	}

	if (!kallsyms_lookup_name_sym) {
		printk(KERN_INFO "mhd: kallsyms_lookup_name symbol get failed\n");
		return 0;
	}

	return kallsyms_lookup_name_sym(name);
}

/*
 * The ROM's LTO build inlined the first two lookups in mhd_init() and the one
 * in mhd_exit(), and kept this out-of-line copy for the other five call sites.
 * An out-of-tree non-LTO build makes a different decision, so the two shapes
 * are spelled out: callers that the ROM inlined use the always-inline core,
 * the rest use this wrapper (its body is the same code).
 */
static noinline unsigned long mz_kallsyms_lookup_name(const char *name)
{
	return __mz_kallsyms_lookup_name(name);
}

static int register_android_vh_show_mem(void)
{
	int ret;

	ret = tracepoint_probe_register(&__tracepoint_android_vh_show_mem,
					android_vh_show_mem, NULL);
	if (ret)
		printk(KERN_ERR "mhd: register_trace_android_vh_show_mem failed! ret=%d\n",
		       ret);

	return ret;
}

static void mhd_dump(struct irq_work *irq_work)
{
	if (WDBITE_STATE < WDBITE_PATTERN_LEN + 1)
		return;

	WDBITE_STATE = 0;
	mhd_do_panic = true;
	_mz_console_printk[0] = 15;
	printk(KERN_INFO "mhd: dump triggered!\n");
	handle_sysrq('m');
}

/*
 * kprobe pre_handler: returning 0 lets the probed instruction run.  This is
 * not a placeholder, it is the whole purpose of the probe (address capture).
 */
static int _kallsyms_lookup_kprobe(struct kprobe *p, struct pt_regs *regs)
{
	return 0;
}

static void mhd_event(struct input_handle *handle, unsigned int type,
		      unsigned int code, int value)
{
	struct input_value v = {
		.type = type,
		.code = code,
		.value = value,
	};

	mhd_events(handle, &v, 1);
}

static void mhd_events(struct input_handle *handle,
		       const struct input_value *vals, unsigned int count)
{
	static ktime_t last_time;
	static int last_code;
	unsigned int i;

	for (i = 0; i < count; i++) {
		const struct input_value *v = &vals[i];
		ktime_t now, delta;
		unsigned int idx;

		if (v->code >= KEY_VOLUMEDOWN && v->code <= KEY_POWER)
			printk((const char *const []){
				       KERN_INFO "mhd: vol- key %s\n",
				       KERN_INFO "mhd: vol+ key %s\n",
				       KERN_INFO "mhd: power key %s\n",
			       }[v->code - KEY_VOLUMEDOWN],
			       v->value ? "up" : "down");

		if (v->value != 1)
			continue;
		if (v->type != EV_KEY)
			continue;
		if ((v->code & ~1) != KEY_VOLUMEDOWN)
			continue;

		now = ktime_get();
		delta = ktime_sub(now, last_time);

		idx = WDBITE_STATE;
		if (delta > 500000000LL)
			idx = 0;

		if (idx >= WDBITE_PATTERN_LEN) {
			if (idx == WDBITE_PATTERN_LEN) {
				WDBITE_STATE = WDBITE_PATTERN_LEN + 1;
			} else if (delta >= 50000000LL ||
				   last_code == v->code) {
				WDBITE_STATE = 0;
			} else {
				irq_work_queue(&mhd_dump_work);
			}
		} else if (wdbite_trigger_pattern[idx] != v->code) {
			WDBITE_STATE = 0;
		} else {
			WDBITE_STATE = idx + 1;
		}

		last_time = now;
		last_code = v->code;
	}
}

static int mhd_connect(struct input_handler *handler, struct input_dev *dev,
		       const struct input_device_id *id)
{
	struct input_handle *handle;
	int ret;

	handle = kzalloc(sizeof(*handle), GFP_KERNEL);
	if (!handle)
		return -ENOMEM;

	handle->dev = dev;
	handle->handler = handler;
	handle->name = "mhd";

	ret = input_register_handle(handle);
	if (ret)
		goto err_free;

	ret = input_open_device(handle);
	if (ret) {
		input_unregister_handle(handle);
		goto err_free;
	}

	return 0;

err_free:
	kfree(handle);
	return ret;
}

static void mhd_disconnect(struct input_handle *handle)
{
	input_close_device(handle);
	input_unregister_handle(handle);
	kfree(handle);
}

#define MZ_GET_SYMBOL_INLINE(sym, name)					\
do {									\
	sym = (void *)__mz_kallsyms_lookup_name(name);			\
	if (!sym) {							\
		printk(KERN_ERR "mhd: MZL symbol %s is not available in this kernel\n", name); \
		return -ENOSYS;						\
	}								\
	printk(KERN_INFO "mhd: MZL symbol %s successfully get\n", name);	\
} while (0)

#define MZ_GET_SYMBOL(sym, name)					\
do {									\
	sym = (void *)mz_kallsyms_lookup_name(name);			\
	if (!sym) {							\
		printk(KERN_ERR "mhd: MZL symbol %s is not available in this kernel\n", name); \
		return -ENOSYS;						\
	}								\
	printk(KERN_INFO "mhd: MZL symbol %s successfully get\n", name);	\
} while (0)

static int __init mhd_init(void)
{
	int (*sysrq_mask_fn)(void);
	int (*sysrq_toggle_fn)(int);
	void *sysctl_addr;
	int ret;

	MZ_GET_SYMBOL_INLINE(_mz_find_lock_task_mm, "find_lock_task_mm");
	MZ_GET_SYMBOL_INLINE(_mz_android_debug_symbol, "android_debug_symbol");
	MZ_GET_SYMBOL(_mz_console_printk, "console_printk");
	MZ_GET_SYMBOL(_mz_sched_show_task, "sched_show_task");

	sysrq_toggle_fn = (void *)mz_kallsyms_lookup_name("sysrq_toggle_support");
	if (!sysrq_toggle_fn) {
		printk(KERN_ERR "mhd: MZL symbol %s is not available in this kernel\n",
		       "sysrq_toggle_support");
		return -ENOSYS;
	}
	printk(KERN_INFO "mhd: MZL symbol %s successfully get\n",
	       "sysrq_toggle_support");

	sysrq_mask_fn = (void *)mz_kallsyms_lookup_name("sysrq_mask");
	if (!sysrq_mask_fn) {
		printk(KERN_ERR "mhd: MZL symbol %s is not available in this kernel\n",
		       "sysrq_mask");
		return -ENOSYS;
	}
	printk(KERN_INFO "mhd: MZL symbol %s successfully get\n", "sysrq_mask");

	sysrq_mask_fn();
	sysrq_toggle_fn(8);

	sysctl_addr = (void *)mz_kallsyms_lookup_name("sysctl_oom_dump_tasks");
	if (!sysctl_addr) {
		printk(KERN_ERR "mhd: MZL symbol %s is not available in this kernel\n",
		       "sysctl_oom_dump_tasks");
		return -ENOSYS;
	}
	printk(KERN_INFO "mhd: MZL symbol %s successfully get\n",
	       "sysctl_oom_dump_tasks");
	*(int *)sysctl_addr = 0;

	ret = input_register_handler(&mhd_handler);
	if (register_android_vh_show_mem())
		ret = -1;
	init_irq_work(&mhd_dump_work, mhd_dump);

	return ret;
}

static void __exit mhd_exit(void)
{
	void *sysctl_addr;

	tracepoint_probe_unregister(&__tracepoint_android_vh_show_mem,
				    android_vh_show_mem, NULL);
	input_unregister_handler(&mhd_handler);

	sysctl_addr = (void *)__mz_kallsyms_lookup_name("sysctl_oom_dump_tasks");
	if (!sysctl_addr) {
		printk(KERN_ERR "mhd: MZL symbol %s is not available in this kernel\n",
		       "sysctl_oom_dump_tasks");
		return;
	}
	printk(KERN_INFO "mhd: MZL symbol %s successfully get\n",
	       "sysctl_oom_dump_tasks");
	*(int *)sysctl_addr = 1;
}

module_init(mhd_init);
module_exit(mhd_exit);

MODULE_AUTHOR("bsp@meizu.com>");
MODULE_IMPORT_NS(MINIDUMP);
MODULE_LICENSE("GPL");
