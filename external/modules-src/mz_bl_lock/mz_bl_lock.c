// SPDX-License-Identifier: GPL-2.0
/*
 * mz_bl_lock - Meizu bootloader lock state sysfs attribute.
 *
 * Reconstructed from the vendor mz_bl_lock.ko (ROM image).  The module hangs
 * a single 0644 attribute named "bl_lock" under the "bootloader" sysfs
 * directory obtained from meizu_sysfslink_get_kobj().  The attribute exposes
 * two Meizu private slots (0x44 and 0x50) through private_slot_rw():
 *
 *   show: a slot is "clear" when all 1024 bytes read back are zero.  Both
 *         slots must be clear; the attribute then reads "1\n", otherwise
 *         "0\n" and an error is logged.
 *   store: accepts only input beginning with "lock"; clears both slots by
 *         writing a zeroed 1024-byte buffer and returns the write count.
 *
 * store serialises writers with a module-wide mutex; show reuses the same
 * staging buffer without taking the mutex (vendor behaviour, kept as-is).
 */

#include <linux/kernel.h>
#include <linux/kobject.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/string.h>
#include <linux/sysfs.h>
#include <linux/types.h>

#define BL_LOCK_DATA_SIZE	1024
#define BL_LOCK_SLOT0		0x44
#define BL_LOCK_SLOT1		0x50

/* Provided by meizu_private.ko (vendor export CRC 0x6fb08a8a). */
extern int private_slot_rw(int write, int slot, char *data, int size);

/* Provided by meizu-sys.ko (vendor export CRC 0x05cb6499). */
extern struct kobject *meizu_sysfslink_get_kobj(const char *name);

/*
 * These three objects are global (not static) in the vendor symbol table
 * (.symtab binding B/B/D), which is also why the sub-.text relocations name
 * them directly instead of a section symbol + addend.  Keep them global.
 *
 * Layout note: this compiler always emits bl_lock_kobj before buffer in .bss,
 * so buffer lands at .bss+0x8 here while the ROM has it at .bss+0x0 (and
 * bl_lock_kobj at +0x400).  Trying either declaration order does not change
 * it.  .bss is NOBITS and every reference is symbolic, so this is cosmetic.
 */
struct kobject *bl_lock_kobj;
char buffer[BL_LOCK_DATA_SIZE];
DEFINE_MUTEX(mz_bl_lock_mutex);

static ssize_t show_bl_lock(struct kobject *kobj, struct kobj_attribute *attr,
			    char *buf)
{
	int ret;
	int i;
	int value = 0;

	memset(buffer, 0xff, sizeof(buffer));

	ret = private_slot_rw(0, BL_LOCK_SLOT0, buffer, sizeof(buffer));
	if (ret < 0) {
		printk("[bl_lock]ERROR: read  lock data failed\n");
	} else {
		for (i = 0; i < sizeof(buffer); i++) {
			if (buffer[i]) {
				printk("[bl_lock]ERROR: lock data not clear\n");
				goto out;
			}
		}

		ret = private_slot_rw(0, BL_LOCK_SLOT1, buffer, sizeof(buffer));
		if (ret < 0) {
			printk("[bl_lock]ERROR: read  lock data failed\n");
		} else {
			for (i = 0; i < sizeof(buffer); i++) {
				if (buffer[i]) {
					printk("[bl_lock]ERROR: lock data not clear\n");
					goto out;
				}
			}
			value = 1;
		}
	}

out:
	return sprintf(buf, "%d\n", value);
}

static ssize_t store_bl_lock(struct kobject *kobj, struct kobj_attribute *attr,
			     const char *buf, size_t count)
{
	int ret;

	if (strncmp(buf, "lock", 4))
		return -EINVAL;

	memset(buffer, 0, sizeof(buffer));

	mutex_lock(&mz_bl_lock_mutex);

	ret = private_slot_rw(1, BL_LOCK_SLOT0, buffer, sizeof(buffer));
	if (ret < 0)
		printk("[bl_lock]ERROR: clear lock data failed\n");

	ret = private_slot_rw(1, BL_LOCK_SLOT1, buffer, sizeof(buffer));
	if (ret < 0)
		printk("[bl_lock]ERROR: clear lock data failed\n");

	mutex_unlock(&mz_bl_lock_mutex);

	return count;
}

static struct kobj_attribute mz_bl_lock =
	__ATTR(bl_lock, 0644, show_bl_lock, store_bl_lock);

int __init init_module(void)
{
	int ret;

	bl_lock_kobj = meizu_sysfslink_get_kobj("bootloader");
	if (!bl_lock_kobj)
		return -ENOMEM;

	ret = sysfs_create_file_ns(bl_lock_kobj, &mz_bl_lock.attr, NULL);
	if (ret) {
		kobject_put(bl_lock_kobj);
		return ret;
	}

	return 0;
}

void __exit cleanup_module(void)
{
	if (bl_lock_kobj) {
		sysfs_remove_file_ns(bl_lock_kobj, &mz_bl_lock.attr, NULL);
		kobject_put(bl_lock_kobj);
	}
}

/*
 * The ROM was built with clang LTO (+lto in .comment), which folds the alias
 * that module_init()/module_exit() create into the aliasee and leaves only
 * `init_module` / `cleanup_module` in .symtab.  This tree is not built with
 * LTO, so module_init(initfn) would emit a second function symbol for initfn.
 * Open-code the two non-alias parts of the macro to keep the same symbol set
 * and the same .init.data/.exit.data pointer words as the ROM.
 */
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

MODULE_AUTHOR("bsp@meizu");
MODULE_LICENSE("GPL v2");
