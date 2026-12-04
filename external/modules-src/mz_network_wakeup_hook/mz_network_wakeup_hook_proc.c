// SPDX-License-Identifier: GPL-2.0-only
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/string.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/spinlock.h>
#include <linux/fs.h>
#include <linux/in.h>

#include "mz_network_wakeup_hook.h"

u64 wakeup_ts;
spinlock_t pm_wakeup_lock;
char *wakeup_ltime;
rx_data_ipv4_t rx_data_ipv4;

static int wakeup_data_open(struct inode *inode, struct file *file);
static int wakeup_data_seq_show(struct seq_file *f, void *ptr);

static const struct proc_ops wakeup_data_ops = {
	.proc_open = wakeup_data_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

int proc_mz_net_init(void)
{
	struct proc_dir_entry *dir;

	dir = proc_mkdir("mz_net", NULL);
	if (!dir) {
		printk("[mz_net_data_set] Failed to create /proc/ entry\n");
		return -ENOMEM;
	}

	if (!proc_create("wakeup_data", 0444, dir, &wakeup_data_ops)) {
		printk("[mz_net_data_set] Failed to create /proc/mz_net entry nodes\n");
		return -ENOMEM;
	}

	return 0;
}

static int wakeup_data_open(struct inode *inode, struct file *file)
{
	return single_open(file, wakeup_data_seq_show, inode->i_private);
}

static int wakeup_data_seq_show(struct seq_file *f, void *ptr)
{
	char buf[256];
	char time[40];
	rx_data_ipv4_t data;

	spin_lock_bh(&pm_wakeup_lock);
	memcpy(time, wakeup_ltime, sizeof(time));
	data = rx_data_ipv4;
	spin_unlock_bh(&pm_wakeup_lock);

	if (rx_data_ipv4.ts > wakeup_ts)
		scnprintf(buf, sizeof(buf), "%s%s[uid:%d pid:%d %s:%d %s:%d]",
			  time, data.ltime, data.uid, data.pid,
			  data.src_ip, data.src_port,
			  data.dest_ip, data.dest_port);
	else
		scnprintf(buf, sizeof(buf), "%s[null]", wakeup_ltime);

	seq_printf(f, "%s\n", buf);
	return 0;
}
