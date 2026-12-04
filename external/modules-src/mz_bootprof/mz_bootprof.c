// SPDX-License-Identifier: GPL-2.0-only
/*
 * Meizu boot time profiling driver (mz_bootprof).
 *
 * Reconstruction of the ROM vendor_ramdisk module mz_bootprof.ko
 * (Meizu 21 / M2461 / SM8650 / 6.1.25).  It keeps a boot log (name + pid +
 * sched_clock timestamp) and an initcall duration log, both exported through
 * /proc/bootprof and through two GPL exports used by other Meizu modules:
 *
 *   bootprof_log_boot(name)              - append an entry to the boot log
 *   set_boootloader_time(ll, kernel)     - record the pre-kernel offsets
 *
 * Every structure layout, string, global offset, function body and the
 * export CRCs are taken from the ROM machine code; see
 * 07-verify/REBUILD-mz_bootprof.md.
 */

#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/init.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/spinlock.h>
#include <linux/sched.h>
#include <linux/sched/clock.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/list.h>
#include <linux/tracepoint.h>
#include <linux/uaccess.h>

/* boot log capacity: 12 blocks of 80 entries */
#define BOOTPROF_MAX		960
#define BOOTPROF_ENTRIES	80

/* boot time structures are allocated from atomic context (initcall hooks) */
#define BOOTPROF_GFP	(GFP_ATOMIC | __GFP_NOWARN | __GFP_NORETRY)

/* smallest initcall worth logging: 15 ms, in ns */
#define INITCALL_THRESHOLD	15000000ULL

struct log_t {
	char *comm_event;	/* 16 byte comm followed by the log string */
	pid_t pid;
	u64 timestamp;
};

struct initcall_list_t {
	pid_t pid;
	pid_t tid;
	u64 timestamp;
	struct list_head dev_entry;
};

struct tracepoints_table {
	const char *name;
	void *func;
	struct tracepoint *tp;
	void *data;
	bool init;
};

static int __init mz_bootprof_init(void);
static void __exit mz_bootprof_exit(void);

static void tp_initcall_start_cb(void *data, initcall_t fn);
static void tp_initcall_finish_cb(void *data, initcall_t fn, int ret);
static void tp_deinit(void);
static int mt_bootprof_show(struct seq_file *m, void *v);

static struct tracepoints_table tracepoints_table[] = {
	{
		.name = "initcall_start",
		.func = (void *)tp_initcall_start_cb,
	},
	{
		.name = "initcall_finish",
		.func = (void *)tp_initcall_finish_cb,
	},
};

/* ---- globals (ROM .bss order: initcall_num, start_*, lock, enabled, ...) -- */

atomic_t initcall_num;
static unsigned int start_linuxloader;
static unsigned int start_kernel;
static spinlock_t bootprof_lock;
static bool enabled;
static u64 log_count;
static struct log_t *bootprof[BOOTPROF_MAX / BOOTPROF_ENTRIES];
static u64 timestamp_on;
static u64 timestamp_off;
static struct list_head initcall_list;
static spinlock_t initcall_lock;
static bool boot_finish;

void set_boootloader_time(uint32_t linuxloader, uint32_t kernel)
{
	start_linuxloader = linuxloader;
	start_kernel = kernel;
}
EXPORT_SYMBOL_GPL(set_boootloader_time);

void bootprof_log_boot(char *name)
{
	struct log_t *log;
	unsigned long len;
	u64 t;
	int ret = 0;

	if (!name)
		return;

	len = strlen(name);
	t = sched_clock();

	spin_lock(&bootprof_lock);
	if (!enabled) {
		spin_unlock(&bootprof_lock);
		return;
	}

	if (log_count >= BOOTPROF_MAX) {
		ret = 1;
		enabled = false;
		goto out;
	}

	if (log_count && !(log_count % BOOTPROF_ENTRIES))
		bootprof[log_count / BOOTPROF_ENTRIES] =
			kzalloc(sizeof(struct log_t) * BOOTPROF_ENTRIES,
				BOOTPROF_GFP);

	if (!bootprof[log_count / BOOTPROF_ENTRIES]) {
		ret = 2;
		goto out;
	}

	log = &bootprof[log_count / BOOTPROF_ENTRIES][log_count % BOOTPROF_ENTRIES];
	log->timestamp = t;
	log->pid = current->pid;
	log->comm_event = kzalloc(len + sizeof(current->comm) + 1, BOOTPROF_GFP);
	if (!log->comm_event) {
		ret = 3;
		enabled = false;
		goto out;
	}

	memcpy(log->comm_event, current->comm, sizeof(current->comm));
	memcpy(log->comm_event + sizeof(current->comm), name, len + 1);

	log_count++;
out:
	spin_unlock(&bootprof_lock);

	printk(KERN_INFO "BOOTPROF:%10lld.%06ld:%s\n",
	       t / 1000000, t % 1000000, name);
	if (ret)
		printk(KERN_INFO "[BOOTPROF] Error(Ret:%d): Skip log.\n", ret);
}
EXPORT_SYMBOL_GPL(bootprof_log_boot);

/*
 * Old-style initcall logger kept from the original driver: it is not wired
 * to anything any more (the tracepoints below do the work) but the ROM still
 * carries the body, so it stays non-static.
 */
void bootprof_initcall(initcall_t fn, unsigned long long t)
{
	char buf[128];

	memset(buf, 0, sizeof(buf));
	atomic_inc(&initcall_num);
	if (t < INITCALL_THRESHOLD)
		return;

	if (scnprintf(buf, sizeof(buf), "initcall: %ps %5llu.%06lums", fn,
		      t / 1000000, t % 1000000) < 0)
		printk(KERN_INFO "BOOTPROF: initcall - Invalid argument.\n");

	bootprof_log_boot(buf);
}

static void mt_bootprof_switch(int on)
{
	u64 t = sched_clock();

	spin_lock(&bootprof_lock);
	if (enabled == on) {
		spin_unlock(&bootprof_lock);
		return;
	}
	enabled = on;
	spin_unlock(&bootprof_lock);

	if (on) {
		printk(KERN_INFO "BOOTPROF:%10lld.%06ld: %s%d)\n",
		       t / 1000000, t % 1000000, "ON (TH:", 15);
		timestamp_on = t;
	} else {
		printk(KERN_INFO "BOOTPROF:%10lld.%06ld: %s%d)\n",
		       t / 1000000, t % 1000000, "OFF (KO:",
		       atomic_read(&initcall_num));
		timestamp_off = t;
		if (!boot_finish) {
			boot_finish = true;
			tp_deinit();
		}
	}
}

static int mt_bootprof_open(struct inode *inode, struct file *file)
{
	return single_open(file, mt_bootprof_show, pde_data(inode));
}

static ssize_t mt_bootprof_write(struct file *file, const char *ubuf,
				 size_t count, loff_t *ppos)
{
	char kbuf[256];
	size_t len = count < sizeof(kbuf) - 1 ? count : sizeof(kbuf) - 1;

	memset(kbuf, 0, sizeof(kbuf));
	if (copy_from_user(kbuf, ubuf, len))
		return -EFAULT;

	if (count == 1 && kbuf[0] == '1') {
		mt_bootprof_switch(1);
		return 1;
	}
	if (count == 1 && kbuf[0] == '0') {
		mt_bootprof_switch(0);
		return 1;
	}

	kbuf[len] = '\0';
	bootprof_log_boot(kbuf);

	return count;
}

static int mt_bootprof_show(struct seq_file *m, void *v)
{
	struct log_t *log;
	u64 i;

	if (!m) {
		printk(KERN_INFO "seq_file is Null.\n");
		return 0;
	}

	seq_puts(m, "----------------------------------------\n");
	seq_printf(m, "%-10d BOOT PROF (unit:msec)\n", enabled);
	seq_printf(m, "%-10d Kernel Module Total\n",
		   atomic_read(&initcall_num));
	seq_puts(m, "----------------------------------------\n");
	seq_printf(m, "%10u        : %s\n", start_linuxloader,
		   "start_linuxloader");
	seq_printf(m, "%10u        : %s\n", start_kernel, "start_kernel");
	seq_puts(m, "----------------------------------------\n");
	seq_printf(m, "%10lld.%06ld : ON (Threshold:%5lldms)\n",
		   timestamp_on / 1000000, timestamp_on % 1000000, 15);

	for (i = 0; i < log_count; i++) {
		log = &bootprof[i / BOOTPROF_ENTRIES][i % BOOTPROF_ENTRIES];
		if (!log->comm_event)
			continue;
		seq_printf(m, "%10llu.%06lu :%5d-%-16s: %s\n",
			   log->timestamp / 1000000, log->timestamp % 1000000,
			   log->pid, log->comm_event,
			   log->comm_event + sizeof(current->comm));
	}

	seq_printf(m, "%10lld.%06ld : OFF\n",
		   timestamp_off / 1000000, timestamp_off % 1000000);
	seq_printf(m, "%10lld : Total\n",
		   timestamp_off / 1000000 + start_kernel);
	seq_puts(m, "----------------------------------------\n");

	return 0;
}

static const struct proc_ops mt_bootprof_fops = {
	.proc_open = mt_bootprof_open,
	.proc_read = seq_read,
	.proc_write = mt_bootprof_write,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static void tp_lookup(struct tracepoint *tp, void *priv)
{
	if (!tp || !tp->name)
		return;

	if (!strcmp(tracepoints_table[0].name, tp->name))
		tracepoints_table[0].tp = tp;

	if (!strcmp(tracepoints_table[1].name, tp->name))
		tracepoints_table[1].tp = tp;
}

static void tp_deinit(void)
{
	struct initcall_list_t *pos, *n;
	int i;

	for (i = 0; i < ARRAY_SIZE(tracepoints_table); i++) {
		if (tracepoints_table[i].init) {
			tracepoint_probe_unregister(tracepoints_table[i].tp,
						    tracepoints_table[i].func,
						    tracepoints_table[i].data);
			tracepoints_table[i].init = false;
		}
	}

	spin_lock(&initcall_lock);
	list_for_each_entry_safe(pos, n, &initcall_list, dev_entry) {
		list_del(&pos->dev_entry);
		kfree(pos);
	}
	spin_unlock(&initcall_lock);

	printk(KERN_INFO "BOOTPROF: Unregister initcalls tracepoint.\n");
}

static void tp_initcall_start_cb(void *data, initcall_t fn)
{
	struct initcall_list_t *entry, *pos, *n;
	struct list_head list;

	INIT_LIST_HEAD(&list);

	entry = kzalloc(sizeof(*entry), BOOTPROF_GFP);
	if (!entry)
		return;

	entry->pid = current->pid;
	entry->tid = task_pid_nr_ns(current, NULL);
	entry->timestamp = sched_clock();

	spin_lock(&initcall_lock);
	list_for_each_entry_safe(pos, n, &initcall_list, dev_entry) {
		if (pos->pid == entry->pid && pos->tid == entry->tid) {
			list_del(&pos->dev_entry);
			list_add_tail(&pos->dev_entry, &list);
		}
	}
	list_add_tail(&entry->dev_entry, &initcall_list);
	spin_unlock(&initcall_lock);

	list_for_each_entry_safe(pos, n, &list, dev_entry) {
		printk(KERN_INFO
		       "[BOOTPROF] Warn:duplicated entry.(pid:%d, tid:%d)\n",
		       pos->pid, pos->tid);
		list_del(&pos->dev_entry);
		kfree(pos);
	}
}

static void tp_initcall_finish_cb(void *data, initcall_t fn, int ret)
{
	struct initcall_list_t *pos, *n;
	struct list_head list;
	u64 timestamp = 0;
	u64 duration;
	u64 t = sched_clock();
	char buf[128];

	INIT_LIST_HEAD(&list);
	spin_lock(&initcall_lock);
	list_for_each_entry_safe(pos, n, &initcall_list, dev_entry) {
		if (pos->pid == current->pid &&
		    pos->tid == task_pid_nr_ns(current, NULL)) {
			timestamp = pos->timestamp;
			list_del(&pos->dev_entry);
			list_add_tail(&pos->dev_entry, &list);
			break;
		}
	}
	spin_unlock(&initcall_lock);

	list_for_each_entry_safe(pos, n, &list, dev_entry) {
		list_del(&pos->dev_entry);
		kfree(pos);
	}

	if (!timestamp) {
		bootprof_log_boot("Kernel_init_done");
		return;
	}

	duration = t - timestamp;
	memset(buf, 0, sizeof(buf));
	atomic_inc(&initcall_num);

	if (duration < INITCALL_THRESHOLD)
		return;

	if (scnprintf(buf, sizeof(buf), "initcall: %ps %5llu.%06lums", fn,
		      duration / 1000000, duration % 1000000) < 0)
		printk(KERN_INFO "BOOTPROF: initcall - Invalid argument.\n");

	bootprof_log_boot(buf);
}

static int __init mz_bootprof_init(void)
{
	int i;

	memset(bootprof, 0, sizeof(bootprof));
	bootprof[0] = kzalloc(sizeof(struct log_t) * BOOTPROF_ENTRIES,
			      BOOTPROF_GFP);
	if (!bootprof[0]) {
		printk(KERN_INFO "[BOOTPROF] fail to allocate memory\n");
		return -ENOMEM;
	}

	if (!proc_create("bootprof", 0664, NULL, &mt_bootprof_fops)) {
		printk(KERN_INFO "[BOOTPROF] fail to create file node\n");
		return -ENOMEM;
	}

	INIT_LIST_HEAD(&initcall_list);
	for_each_kernel_tracepoint(tp_lookup, NULL);

	for (i = 0; i < ARRAY_SIZE(tracepoints_table); i++) {
		if (!tracepoints_table[i].tp) {
			printk(KERN_INFO "[BOOTPROF]TP: %s not found\n",
			       tracepoints_table[i].name);
			tp_deinit();
			break;
		}
		tracepoint_probe_register(tracepoints_table[i].tp,
					  tracepoints_table[i].func,
					  tracepoints_table[i].data);
		tracepoints_table[i].init = true;
	}

	mt_bootprof_switch(1);

	return 0;
}
module_init(mz_bootprof_init);

static void __exit mz_bootprof_exit(void)
{
	u64 i;

	tp_deinit();

	if (log_count) {
		spin_lock(&bootprof_lock);
		enabled = false;
		for (i = 0; i < log_count; i++)
			kfree(bootprof[i / BOOTPROF_ENTRIES][i % BOOTPROF_ENTRIES].comm_event);
		/* the ROM frees one block past log_count/ENTRIES: with a full
		 * log this walks into bootprof[12] and trips the UBSAN bound */
		for (i = 0; i <= log_count / BOOTPROF_ENTRIES; i++)
			kfree(bootprof[i]);
		spin_unlock(&bootprof_lock);
	}

	remove_proc_entry("bootprof", NULL);

	printk(KERN_INFO "bootprof module exit.\n");
}
module_exit(mz_bootprof_exit);

MODULE_DESCRIPTION("MEIZU BOOT TIME PROFILING");
MODULE_LICENSE("GPL v2");
