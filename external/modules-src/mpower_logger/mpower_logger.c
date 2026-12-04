// SPDX-License-Identifier: GPL-2.0
/*
 * mpower_logger.ko — Meizu "mpower" persistent (dram) console.
 *
 * Rebuild of the ROM-only vendor module.  A 128 KiB ring buffer lives in
 * .bss; mpower_print() appends a "[date] [uptime] message" record to it,
 * and /proc/mpower_kmsg streams it to userspace.  Exports mpower_print()
 * (vendor CRC 0xa441477e).
 */
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/fs.h>
#include <linux/proc_fs.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/wait.h>
#include <linux/time.h>
#include <linux/rtc.h>
#include <linux/ktime.h>
#include <linux/string.h>
#include <linux/uaccess.h>

#define MPRINT_SIG		0x4347424d	/* "MBGC" */
#define MPRINT_LOG_SIZE		(128 * 1024)
#define MPRINT_TMPBUF_SIZE	2048

struct dram_console_buffer {
	u32 sig;
	u32 datalen;
	u32 datalen_mask;
	u64 start;
	u8 data[MPRINT_LOG_SIZE];
};

struct dram_console_reader {
	u64 offset;
	int block_len;
	int buflen;
	unsigned char *buffer;
};

struct dram_console_buffer mpower_console_buffer;
static DEFINE_SPINLOCK(mpower_spinlock);
static DECLARE_WAIT_QUEUE_HEAD(usr_wq);

static __always_inline int __mpower_ram_console_store(
		struct dram_console_buffer *buffer, char *format, va_list args)
{
	static char tmpbuf[MPRINT_TMPBUF_SIZE];
	int offset = buffer->start & buffer->datalen_mask;
	int size = buffer->datalen - offset;
	int len, len2, i;

	len = vscnprintf(buffer->data + offset, size, format, args);
	if (len < size - 1)
		goto out;

	len2 = vscnprintf(tmpbuf, sizeof(tmpbuf), format, args);
	if (len < len2) {
		for (i = len; i < len2; i++)
			buffer->data[(buffer->start + i) & buffer->datalen_mask] =
				tmpbuf[i];
	}
	len = len2;
out:
	buffer->start += len;
	return len;
}

static int __store_jiffies(struct dram_console_buffer *buffer, char *format, ...)
{
	va_list args;
	int len;

	va_start(args, format);
	len = __mpower_ram_console_store(buffer, format, args);
	va_end(args);
	return len;
}

int mpower_print(char *format, ...)
{
	va_list args;
	struct timespec64 ts;
	struct timespec64 wall;
	struct rtc_time tm;
	struct dram_console_buffer *buffer = &mpower_console_buffer;
	unsigned long flags;
	int n1, n2, n3;

	ktime_get_real_ts64(&wall);
	rtc_time64_to_tm(wall.tv_sec - sys_tz.tz_minuteswest * 60, &tm);

	if (buffer->sig != MPRINT_SIG) {
		spin_lock_irqsave(&mpower_spinlock, flags);
		if (buffer->sig != MPRINT_SIG) {
			memset((u8 *)buffer +
			       offsetof(struct dram_console_buffer, datalen_mask),
			       0, sizeof(*buffer) -
			       offsetof(struct dram_console_buffer, datalen_mask));
			buffer->sig = MPRINT_SIG;
			buffer->datalen = MPRINT_LOG_SIZE;
			buffer->datalen_mask = MPRINT_LOG_SIZE - 1;
		}
		spin_unlock_irqrestore(&mpower_spinlock, flags);
	}

	ktime_get_ts64(&ts);

	spin_lock_irqsave(&mpower_spinlock, flags);

	va_start(args, format);
	n1 = __store_jiffies(buffer, "[%d-%02d-%02d %02d:%02d:%02d]",
			     tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
			     tm.tm_hour, tm.tm_min, tm.tm_sec);
	n2 = __store_jiffies(buffer, "[%5lld]", ts.tv_sec);
	n3 = __mpower_ram_console_store(buffer, format, args);

	spin_unlock_irqrestore(&mpower_spinlock, flags);

	__wake_up(&usr_wq, TASK_INTERRUPTIBLE, 1, NULL);

	va_end(args);
	return n1 + n2 + n3;
}
EXPORT_SYMBOL(mpower_print);

static int dram_console_open(struct inode *inode, struct file *fp)
{
	struct dram_console_reader *reader;

	reader = kmalloc(sizeof(*reader), GFP_KERNEL);
	if (!reader) {
		printk("Malloc Memory Failed.\n");
		return -ENOMEM;
	}
	reader->offset = 0;
	reader->block_len = 0;
	reader->buflen = 4096;
	reader->buffer = kmalloc(reader->buflen, GFP_KERNEL);
	if (!reader->buffer) {
		printk("Malloc Memory Failed.\n");
		kfree(reader);
		return -ENOMEM;
	}
	fp->private_data = reader;
	return 0;
}

static ssize_t dram_console_read(struct file *fp, char __user *dest,
				 size_t len, loff_t *offset)
{
	struct dram_console_reader *reader = fp->private_data;
	struct dram_console_buffer *buffer = &mpower_console_buffer;
	unsigned long flags;
	unsigned int i;
	ssize_t n;

	if (wait_event_interruptible(usr_wq,
				     reader->offset + reader->block_len <
				     buffer->start) < 0)
		return -EIO;

	if ((int)len > reader->buflen)
		len = reader->buflen;

	spin_lock_irqsave(&mpower_spinlock, flags);

	if (buffer->start - reader->offset >= buffer->datalen) {
		reader->offset = buffer->start - buffer->datalen;
		for (i = 0; i < buffer->datalen; i++) {
			if (buffer->data[reader->offset++ &
					 buffer->datalen_mask] == '\n')
				break;
		}
	}

	n = buffer->start - reader->offset;
	if (n > (ssize_t)len)
		n = len;
	for (i = 0; i < n; i++) {
		reader->buffer[i] =
			buffer->data[reader->offset & buffer->datalen_mask];
		reader->offset++;
	}

	spin_unlock_irqrestore(&mpower_spinlock, flags);

	if (copy_to_user(dest, reader->buffer, n))
		return -EFAULT;

	return n;
}

static ssize_t dram_console_write(struct file *fp, const char __user *buf,
				  size_t len, loff_t *offset)
{
	struct dram_console_reader *reader = fp->private_data;
	u64 val;

	if (copy_from_user(&val, buf, sizeof(val)))
		return -EFAULT;

	reader->block_len = val;
	return len;
}

static int dram_console_release(struct inode *inode, struct file *fp)
{
	struct dram_console_reader *reader = fp->private_data;

	if (reader) {
		kfree(reader->buffer);
		kfree(reader);
	}
	return 0;
}

static const struct proc_ops ram_console_fops = {
	.proc_open = dram_console_open,
	.proc_read = dram_console_read,
	.proc_write = dram_console_write,
	.proc_release = dram_console_release,
};

static int __init dram_console_early_init(void)
{
	unsigned long flags;

	spin_lock_irqsave(&mpower_spinlock, flags);
	if (mpower_console_buffer.sig != MPRINT_SIG) {
		memset((u8 *)&mpower_console_buffer +
		       offsetof(struct dram_console_buffer, datalen_mask), 0,
		       sizeof(mpower_console_buffer) -
		       offsetof(struct dram_console_buffer, datalen_mask));
		mpower_console_buffer.sig = MPRINT_SIG;
		mpower_console_buffer.datalen = MPRINT_LOG_SIZE;
		mpower_console_buffer.datalen_mask = MPRINT_LOG_SIZE - 1;
	}
	spin_unlock_irqrestore(&mpower_spinlock, flags);

	if (!proc_create("mpower_kmsg", S_IFREG | S_IRUGO | S_IWUGO, NULL,
			 &ram_console_fops)) {
		printk("[mpower]%s: failed to create proc entry\n", __func__);
		return -1;
	}
	return 0;
}
module_init(dram_console_early_init);

static void __exit dram_console_exit(void)
{
	remove_proc_entry("mpower_kmsg", NULL);
}
module_exit(dram_console_exit);

MODULE_AUTHOR("Even<chenyuwen@meizu.com>");
MODULE_LICENSE("GPL v2");
