// SPDX-License-Identifier: GPL-2.0
/*
 * meizu_private (meizu_storage part) - Meizu private partition / slot access.
 *
 * Reconstructed from the ROM module meizu_private.ko (33,064 B, 8 exports).
 * All prototypes are taken from the module's own split BTF (see
 * 07-verify/REBUILD-meizu_private.md section 2), which records the exact
 * signatures the vendor built with; genksyms reproduces the ROM CRCs from
 * those declarations.
 *
 * The file name matters: the ROM's BUG() in sd_partition_rw() records
 * __FILE__ = "MZkernelLib/kversion-6.1/slot/meizu_storage.c" in __bug_table.
 * Kbuild maps the build directory to that prefix (-ffile-prefix-map).
 */
#include <linux/blkdev.h>
#include <linux/buffer_head.h>
#include <linux/errno.h>
#include <linux/fs.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/mount.h>
#include <linux/mutex.h>
#include <linux/notifier.h>
#include <linux/pm_runtime.h>
#include <linux/printk.h>
#include <linux/rwsem.h>
#include <linux/stddef.h>
#include <linux/string.h>
#include <linux/types.h>

/* Provided by mzprobe.ko (ROM export CRC 0x7b24a04a). */
extern unsigned long mzprobe_lookup_function(const char *name);

#define MZKV_TAG		"mzkv_blk_get_by_partname"
#define SD_RW_TAG		"sd_partition_rw"
#define SD_BLOCK_RW_TAG		"sd_block_rw"

#define MZK_SECTOR_SIZE		512
#define MZK_BLOCK_SIZE		4096

struct partition_info {
	const char *partname;
	struct block_device *bdev;
};

static struct blocking_notifier_head meizu_storage_chain_head = {
	.rwsem = __RWSEM_INITIALIZER(meizu_storage_chain_head.rwsem),
};


static struct partition_info g_part_infos[] = {
	{ .partname = "private" },
	{ .partname = "camera" },
	{ .partname = "rstinfo" },
	{ .partname = "sd_block_rw" },
};

static DEFINE_MUTEX(g_part_infos_lock);

/*
 * __brelse() and end_buffer_write_sync() are not exported to modules on this
 * kernel, so the vendor resolves them by name through mzprobe at init time
 * and calls them through these slots.
 */
static void (*g_end_buffer_write_sync)(struct buffer_head *bh, int uptodate);
static void (*g__brelse)(struct buffer_head *bh);

/*
 * The vendor's own log tag inside the resolver is "mzkv_blk_get_by_partname",
 * not the symbol name (the resolver body was inlined from a helper of that
 * name).  Keep the literal so the strings match the ROM byte for byte.
 */
static struct block_device *mzkv_blkdev_from_cache(const char *partname)
{
	struct block_device *bdev;
	struct partition_info *entry;
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(g_part_infos); i++) {
		if (!strcmp(g_part_infos[i].partname, partname))
			break;
	}
	if (i == ARRAY_SIZE(g_part_infos))
		return NULL;

	entry = &g_part_infos[i];
	bdev = entry->bdev;
	if (bdev && !IS_ERR(bdev))
		return bdev;

	mutex_lock(&g_part_infos_lock);
	if (!entry->bdev || IS_ERR(entry->bdev)) {
		char buf[76];
		dev_t dev;

		if (snprintf(buf, 75, "PARTLABEL=%s", partname) > 73) {
			pr_err("%s: The partition name[%s] was large.\n",
			       MZKV_TAG, partname);
			entry->bdev = NULL;
		} else if (!(dev = name_to_dev_t(buf))) {
			pr_err("%s: The partition[%s] was not found.\n",
			       MZKV_TAG, partname);
			entry->bdev = NULL;
		} else {
			bdev = blkdev_get_by_dev(dev,
						 FMODE_READ | FMODE_WRITE, NULL);
			if (!bdev || IS_ERR(bdev)) {
				pr_err("%s: The partition[%s] was not found.\n",
				       MZKV_TAG, partname);
				entry->bdev = NULL;
			} else {
				entry->bdev = bdev;
			}
		}
	}
	mutex_unlock(&g_part_infos_lock);

	return entry->bdev;
}

int sd_partition_rw(const char *part_name, int write,
		    loff_t offset, void *buffer, size_t len)
{
	struct block_device *bdev;
	sector_t block;
	size_t left, off, n;
	int ret;

	if (!buffer)
		return -EINVAL;

	if (offset & (MZK_SECTOR_SIZE - 1)) {
		pr_err("%s: offset(%lld) unalign to 512Byte!\n",
		       SD_RW_TAG, offset);
		return -EINVAL;
	}

	if (system_state == SYSTEM_POWER_OFF || system_state == SYSTEM_RESTART) {
		pr_err("%s: system reboot/shutdown is under way\\n", SD_RW_TAG);
		return -EACCES;
	}

	bdev = mzkv_blkdev_from_cache(part_name);
	if (!bdev || IS_ERR(bdev)) {
		pr_err("%s: can't find partition(%s)\n", SD_RW_TAG, part_name);
		BUG();
	}

	if (offset < 0 || offset + len > bdev->bd_inode->i_size) {
		pr_err("%s: access area exceed parition(%s) range.\n",
		       SD_RW_TAG, part_name);
		return -EINVAL;
	}

	if (!len)
		return 0;

	left = len;
	off = offset & (MZK_BLOCK_SIZE - 1);
	block = offset >> 12;

	for (;;) {
		struct buffer_head *bh;

		n = min(left, (size_t)MZK_BLOCK_SIZE - off);

		set_blocksize(bdev, MZK_BLOCK_SIZE);
		bh = __getblk(bdev, block, MZK_BLOCK_SIZE);
		if (!bh) {
			pr_info("%s __getblk() error\n", SD_BLOCK_RW_TAG);
			ret = -ENOMEM;
			goto out_err;
		}

		__pm_runtime_resume(&bdev->bd_device, RPM_GET_PUT);

		clear_buffer_uptodate(bh);
		get_bh(bh);
		lock_buffer(bh);
		bh->b_end_io = end_buffer_read_sync;
		submit_bh(REQ_OP_READ, bh);
		wait_on_buffer(bh);
		if (!buffer_uptodate(bh)) {
			pr_err("%s: read error!!\n", SD_BLOCK_RW_TAG);
			ret = -EIO;
			goto out_release;
		}

		if (!write) {
			memcpy(buffer, bh->b_data + off, n);
		} else {
			lock_buffer(bh);
			memcpy(bh->b_data + off, buffer, n);
			bh->b_end_io = g_end_buffer_write_sync;
			get_bh(bh);
			submit_bh(REQ_OP_WRITE, bh);
			wait_on_buffer(bh);
			if (!buffer_uptodate(bh)) {
				pr_err("%s: write error!!\n", SD_BLOCK_RW_TAG);
				ret = -EIO;
				goto out_release;
			}
		}
		ret = 0;

out_release:
		__pm_runtime_idle(&bdev->bd_device, RPM_GET_PUT);
		g__brelse(bh);
		if (ret)
			break;
		ret = 0;

		left -= n;
		block++;
		buffer += n;
		off = 0;
		if (!left)
			return 0;
	}

	return ret;

out_err:
	pr_err("%s (%lu) error %d\n", SD_RW_TAG, left, ret);
	return ret;
}

int private_slot_rw(int write, int slot, void *buffer, size_t len)
{
	if ((unsigned int)slot >= 0x401) {
		pr_err("out of private partition range\n");
		return -EINVAL;
	}

	return sd_partition_rw("private", write,
			       (loff_t)((unsigned int)slot << 10), buffer, len);
}
EXPORT_SYMBOL(private_slot_rw);

int private_slot_rw_speaker(int write, void *buffer, size_t len)
{
	return sd_partition_rw("private", write, 0x11c00, buffer, len);
}
EXPORT_SYMBOL(private_slot_rw_speaker);

int param_slot_rw(int write, int slot, void *buffer, size_t len)
{
	if ((unsigned int)slot >= 0x401) {
		pr_err("out of private partition range\n");
		return -EINVAL;
	}

	return sd_partition_rw("param", write, 0, buffer, len);
}
EXPORT_SYMBOL(param_slot_rw);

EXPORT_SYMBOL(sd_partition_rw);

int sd_get_storage_block_size(void)
{
	return MZK_BLOCK_SIZE;
}
EXPORT_SYMBOL(sd_get_storage_block_size);

int sd_is_storage_ready(const char *part_name)
{
	return mzkv_blkdev_from_cache(part_name) != NULL;
}
EXPORT_SYMBOL(sd_is_storage_ready);

int register_meizu_storage_notifier(struct notifier_block *nb)
{
	return blocking_notifier_chain_register(&meizu_storage_chain_head, nb);
}
EXPORT_SYMBOL(register_meizu_storage_notifier);

void sd_partition_init(void)
{
	unsigned int i;

	g_end_buffer_write_sync =
		(void *)mzprobe_lookup_function("end_buffer_write_sync");
	if (!g_end_buffer_write_sync)
		return;

	g__brelse = (void *)mzprobe_lookup_function("__brelse");
	if (!g__brelse)
		return;

	for (i = 0; i < ARRAY_SIZE(g_part_infos); i++) {
		if (mzkv_blkdev_from_cache(g_part_infos[i].partname))
			blocking_notifier_call_chain(&meizu_storage_chain_head,
						     1, (void *)g_part_infos[i].partname);
	}
}

int __init init_module(void)
{
	sd_partition_init();
	return 0;
}

void __exit cleanup_module(void)
{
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

MODULE_AUTHOR("<bsp@meizu.com>");
MODULE_LICENSE("GPL");
