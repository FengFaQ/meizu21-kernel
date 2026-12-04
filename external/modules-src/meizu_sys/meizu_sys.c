// SPDX-License-Identifier: GPL-2.0
/*
 * meizu_sys.c - Meizu sysfs helper library.
 *
 * Reconstructed from the ROM module `meizu-sys.ko` (module identity
 * "meizu_sys"), see 07-verify/REBUILD-meizu_sys.md for the full derivation.
 *
 * The module exports:
 *   - meizu_sysfslink_*  : helpers that add/remove a symlink below
 *                          /sys/class/meizu pointing at a device kobject.
 *   - mz_sysfs_*         : helpers that create/destroy a sysfs directory
 *                          filled from a `struct mz_sysfs_attr` table.
 *
 * The module itself only creates the "meizu" class at load time:
 *   /sys/class/meizu
 * and every helper hangs its own directory/link below that kobject.
 *
 * All printk() line numbers are the constants found in the ROM disassembly
 * (they come from __LINE__ in the original source); they are kept verbatim so
 * the emitted instructions are identical.
 */

#include <linux/err.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/printk.h>

#include "meizu_sys.h"

/*
 * `struct class::p` points at drivers/base/base.h's `struct subsys_private`.
 * That type is private to the driver core, so only the prefix that is needed
 * to reach `p->subsys.kobj` (the class' own kobject, i.e. /sys/class/meizu)
 * is mirrored here.  The layout is taken from the ROM module BTF:
 * subsys_private.subsys is at +0x00 and kset.kobj at +0x18.
 */
struct mz_subsys_private {
	struct kset subsys;
};

#define MZ_CLASS_KOBJ() \
	(&((struct mz_subsys_private *)meizu_class->p)->subsys.kobj)

static struct class *meizu_class;
static DEFINE_MUTEX(meizu_sysfslink_lock);

int meizu_sysfslink_register(struct device *dev)
{
	int ret;

	if (!dev)
		return -1;

	ret = sysfs_create_link(MZ_CLASS_KOBJ(), &dev->kobj, dev->driver->name);
	if (ret < 0) {
		printk(KERN_ERR "%s()->%d:can not create sysfs link!\n",
		       __func__, 44);
		return ret;
	}

	return 0;
}

int meizu_sysfslink_register_name(struct device *dev, char *name)
{
	int ret;

	if (!dev)
		return -1;

	if (!name)
		name = (char *)dev->driver->name;

	ret = sysfs_create_link(MZ_CLASS_KOBJ(), &dev->kobj, name);
	if (ret < 0) {
		printk(KERN_ERR "%s()->%d:can not create sysfs link!\n",
		       __func__, 68);
		return ret;
	}

	return 0;
}

int meizu_sysfslink_register_kobj_name(struct kobject *kobj, char *name)
{
	int ret;

	if (!kobj)
		return -1;

	if (!name) {
		printk(KERN_ERR "%s()->%d: kobj name is null\n", __func__, 85);
		return -1;
	}

	ret = sysfs_create_link(MZ_CLASS_KOBJ(), kobj, name);
	if (ret < 0) {
		printk(KERN_ERR "%s()->%d:can not create sysfs link!\n",
		       __func__, 94);
		return ret;
	}

	return 0;
}

int meizu_sysfslink_remove_name(char *name)
{
	if (!name)
		return -EINVAL;

	if (meizu_class)
		sysfs_remove_link(MZ_CLASS_KOBJ(), name);

	return 0;
}

struct kobject *meizu_sysfslink_get_kobj(const char *name)
{
	struct kobject *kobj;

	mutex_lock(&meizu_sysfslink_lock);
	if (meizu_class)
		kobj = kobject_create_and_add(name, MZ_CLASS_KOBJ());
	else
		kobj = NULL;
	mutex_unlock(&meizu_sysfslink_lock);

	return kobj;
}

void meizu_sysfslink_unregister(struct device *dev)
{
	device_unregister(dev);
}

void meizu_sysfslink_unregister_name(const char *name)
{
	sysfs_remove_link(MZ_CLASS_KOBJ(), name);
}

void meizu_sysfslink_unregister_kobj_name(const char *name)
{
	sysfs_remove_link(MZ_CLASS_KOBJ(), name);
}

int mz_sysfs_create_directory(struct mz_sysfs_directory *directory, void *args)
{
	size_t i;
	int ret;

	if (directory->dir)
		return -EINVAL;

	if (!meizu_class) {
		printk(KERN_ERR "%s: The class was null.\n", __func__);
		return -ENOMEM;
	}

	directory->args = args;
	directory->dir = kobject_create_and_add(directory->dirname,
						MZ_CLASS_KOBJ());
	if (IS_ERR_OR_NULL(directory->dir)) {
		printk(KERN_ERR "%s: Create kobject failed.\n", __func__);
		return -EINVAL;
	}

	if (!directory->attrs_size)
		return 0;

	ret = 0;
	for (i = 0; i < directory->attrs_size; i++) {
		struct mz_sysfs_attr *attr = &directory->attrs[i];

		if (attr->parent)
			goto cleanup;

		ret = sysfs_create_file_ns(directory->dir, &attr->kattr.attr,
					   NULL);
		if (ret < 0)
			goto cleanup;

		attr->parent = directory;
	}

	return 0;

cleanup:
	for (i = 0; i < directory->attrs_size; i++) {
		struct mz_sysfs_attr *attr = &directory->attrs[i];

		if (!attr->parent) {
			sysfs_remove_file_ns(directory->dir, &attr->kattr.attr,
					     NULL);
			attr->parent = NULL;
		}
	}

	kobject_put(directory->dir);
	directory->dir = NULL;

	return ret;
}

void mz_sysfs_destory_directory(struct mz_sysfs_directory *directory)
{
	size_t i;

	for (i = 0; i < directory->attrs_size; i++) {
		struct mz_sysfs_attr *attr = &directory->attrs[i];

		if (!attr->parent) {
			sysfs_remove_file_ns(directory->dir, &attr->kattr.attr,
					     NULL);
			attr->parent = NULL;
		}
	}

	kobject_put(directory->dir);
	directory->dir = NULL;
}

int mz_sysfs_create_directory_specify_parent(struct mz_sysfs_directory *directory,
					     void *args, struct kobject *parent)
{
	size_t i;
	int ret;

	if (directory->dir)
		return -EINVAL;

	if (!meizu_class) {
		printk(KERN_ERR "%s: The class was null.\n", __func__);
		return -ENOMEM;
	}

	directory->args = args;
	directory->dir = kobject_create_and_add(directory->dirname, parent);
	if (IS_ERR_OR_NULL(directory->dir)) {
		printk(KERN_ERR "%s: Create kobject failed.\n", __func__);
		return -EINVAL;
	}

	if (!directory->attrs_size)
		return 0;

	ret = 0;
	for (i = 0; i < directory->attrs_size; i++) {
		struct mz_sysfs_attr *attr = &directory->attrs[i];

		if (attr->parent)
			goto cleanup;

		ret = sysfs_create_file_ns(directory->dir, &attr->kattr.attr,
					   NULL);
		if (ret < 0)
			goto cleanup;

		attr->parent = directory;
	}

	return 0;

cleanup:
	for (i = 0; i < directory->attrs_size; i++) {
		struct mz_sysfs_attr *attr = &directory->attrs[i];

		if (!attr->parent) {
			sysfs_remove_file_ns(directory->dir, &attr->kattr.attr,
					     NULL);
			attr->parent = NULL;
		}
	}

	kobject_put(directory->dir);
	directory->dir = NULL;

	return ret;
}

static int __init meizu_class_init(void)
{
	meizu_class = class_create(THIS_MODULE, "meizu");
	if (IS_ERR(meizu_class)) {
		printk(KERN_ERR "%s, create meizu_class failed.(err=%d)\n",
		       __func__, IS_ERR(meizu_class));
		return PTR_ERR(meizu_class);
	}

	return 0;
}

static void __exit meizu_class_exit(void)
{
	class_destroy(meizu_class);
	meizu_class = NULL;
}

module_init(meizu_class_init);
module_exit(meizu_class_exit);

MODULE_DESCRIPTION("Meizu technology particular class");
MODULE_AUTHOR("bsp@meizu");
MODULE_LICENSE("GPL");

EXPORT_SYMBOL(meizu_sysfslink_register);
EXPORT_SYMBOL(meizu_sysfslink_register_name);
EXPORT_SYMBOL(meizu_sysfslink_register_kobj_name);
EXPORT_SYMBOL(meizu_sysfslink_remove_name);
EXPORT_SYMBOL(meizu_sysfslink_get_kobj);
EXPORT_SYMBOL(meizu_sysfslink_unregister);
EXPORT_SYMBOL(meizu_sysfslink_unregister_name);
EXPORT_SYMBOL(meizu_sysfslink_unregister_kobj_name);
EXPORT_SYMBOL(mz_sysfs_create_directory);
EXPORT_SYMBOL(mz_sysfs_create_directory_specify_parent);
EXPORT_SYMBOL(mz_sysfs_destory_directory);
