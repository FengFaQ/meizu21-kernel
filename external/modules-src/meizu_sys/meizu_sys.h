/* SPDX-License-Identifier: GPL-2.0 */
/*
 * meizu_sys.h - Meizu sysfs helper library ("meizu_sys" module, ROM file
 *               meizu-sys.ko) public interface.
 *
 * Reconstructed from the ROM module's split BTF (see
 * 07-verify/REBUILD-meizu_sys.md).  The structures below are byte-for-byte the
 * ones recorded in the ROM module BTF:
 *
 *   struct mz_sysfs_directory { sizeof = 40 }
 *     +0x00 const char *dirname;
 *     +0x08 struct kobject *dir;
 *     +0x10 struct mz_sysfs_attr *attrs;
 *     +0x18 size_t attrs_size;
 *     +0x20 void *args;
 *
 *   struct mz_sysfs_attr { sizeof = 40 }
 *     +0x00 struct kobj_attribute kattr;   (sizeof 0x20)
 *     +0x20 struct mz_sysfs_directory *parent;
 */
#ifndef _MEIZU_SYS_H
#define _MEIZU_SYS_H

#include <linux/device.h>
#include <linux/kobject.h>
#include <linux/sysfs.h>
#include <linux/types.h>

struct mz_sysfs_attr;

struct mz_sysfs_directory {
	const char *dirname;
	struct kobject *dir;
	struct mz_sysfs_attr *attrs;
	size_t attrs_size;
	void *args;
};

struct mz_sysfs_attr {
	struct kobj_attribute kattr;
	struct mz_sysfs_directory *parent;
};

/* sysfs link helpers (exported) */
int meizu_sysfslink_register(struct device *dev);
int meizu_sysfslink_register_name(struct device *dev, char *name);
int meizu_sysfslink_register_kobj_name(struct kobject *kobj, char *name);
int meizu_sysfslink_remove_name(char *name);
struct kobject *meizu_sysfslink_get_kobj(const char *name);
void meizu_sysfslink_unregister(struct device *dev);
void meizu_sysfslink_unregister_name(const char *name);
void meizu_sysfslink_unregister_kobj_name(const char *name);

/* sysfs directory helpers (exported) */
int mz_sysfs_create_directory(struct mz_sysfs_directory *directory, void *args);
int mz_sysfs_create_directory_specify_parent(struct mz_sysfs_directory *directory,
					     void *args, struct kobject *parent);
void mz_sysfs_destory_directory(struct mz_sysfs_directory *directory);

#endif /* _MEIZU_SYS_H */
