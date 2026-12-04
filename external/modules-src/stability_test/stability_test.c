// SPDX-License-Identifier: GPL-2.0-only
/*
 * Meizu 21 (M2461 / SM8650) `stability_test` DLKM.
 *
 * Reconstructed purely from ROM evidence; no Meizu/QTI source exists for this
 * module.  Primary evidence:
 *   - ROM split BTF (774 B, 18 types) -> struct/field/enum names and layouts
 *   - full llvm-objdump -dr of all 15 functions
 *   - .rodata.str1.1 / .data / .rela.* -> attribute names, order and modes
 * See 07-verify/REBUILD-stability_test.md for the byte-level comparison.
 *
 * The module exposes a small sysfs control surface (under the Meizu
 * "stability" kobject) that toggles bits in a 20-byte record stored in
 * Meizu private slot 0x4e, and installs the fastboot/recovery panic probes
 * consumed by qcom-reboot-reason.
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/kobject.h>
#include <linux/sysfs.h>
#include <linux/mutex.h>
#include <linux/string.h>
#include <linux/types.h>
#include <linux/errno.h>

/* Provider ABI (meizu_private.ko, mz_info.ko, meizu-sys.ko, qcom-reboot-reason.ko) */
extern int private_slot_rw(int write, int slot, void *buffer, size_t len);
extern bool is_minidump(void);
extern struct kobject *meizu_sysfslink_get_kobj(const char *name);
extern bool (*get_fastboot_panic)(void);
extern bool (*get_recovery_panic)(void);

/* Private slot holding the record (ROM uses slot 0x4e / 78). */
#define STABILITY_TEST_SLOT	0x4e
#define STABILITY_TEST_MAGIC	0xfeda8558

/*
 * Layout recovered from the ROM .BTF:
 *   [126140] STRUCT "log_info" size=20
 *             {magic@0, enable@32, reserve@64, stability_test_flag@96,
 *              wlan_test_enable@128}   (bit offsets)
 */
struct log_info {
	int magic;
	int enable;
	int reserve;
	int stability_test_flag;
	int wlan_test_enable;
};

/*
 * [126141] ENUM "test_flag" size=4
 *          {NORMAL=0, FASTBOOT_PANIC=1, RECOVERY_PANIC=2, STABILITY_TEST=3,
 *           PAGE_POISON_FLAG=4, WLAN_SSR=8, MAX_TYPE=65535}
 */
enum test_flag {
	NORMAL			= 0,
	FASTBOOT_PANIC		= 1,
	RECOVERY_PANIC		= 2,
	STABILITY_TEST		= 3,
	PAGE_POISON_FLAG	= 4,
	WLAN_SSR		= 8,
	MAX_TYPE		= 65535,
};

static struct log_info slot_log_info;
static DEFINE_MUTEX(stabilty_test_node_mutex);	/* ROM spelling, kept verbatim */
static struct kobject *stability_kobj;

static int write_private_slot(int flag, const char *buf);

bool meizu_get_fastboot_panic(void)
{
	return !is_minidump() & slot_log_info.stability_test_flag &
	       FASTBOOT_PANIC;
}

bool meizu_get_recovery_panic(void)
{
	return !is_minidump() &
	       ((slot_log_info.stability_test_flag & RECOVERY_PANIC) >> 1);
}

static ssize_t show_stability_test(struct kobject *kobj,
				   struct kobj_attribute *attr, char *buf)
{
	return sprintf(buf, "%s fastboot panic.\n%s recovery panic.\n",
		       (slot_log_info.stability_test_flag & FASTBOOT_PANIC) ?
		       "enable" : "disable",
		       (slot_log_info.stability_test_flag & RECOVERY_PANIC) ?
		       "enable" : "disable");
}

static ssize_t store_stability_test(struct kobject *kobj,
				    struct kobj_attribute *attr,
				    const char *buf, size_t count)
{
	if (write_private_slot(STABILITY_TEST, buf))
		pr_err(" %s write private slot error.\n", __func__);

	memset(&slot_log_info, 0, sizeof(slot_log_info));
	mutex_lock(&stabilty_test_node_mutex);
	private_slot_rw(0, STABILITY_TEST_SLOT, &slot_log_info,
			sizeof(slot_log_info));
	mutex_unlock(&stabilty_test_node_mutex);
	return count;
}

static int write_private_slot(int flag, const char *buf)
{
	int ret;

	if (!strncmp(buf, "enable", 6))
		slot_log_info.stability_test_flag |= flag;
	else if (!strncmp(buf, "disable", 7))
		slot_log_info.stability_test_flag &= ~flag;
	else if (!strncmp(buf, "clean", 5))
		slot_log_info.stability_test_flag = 0;
	else
		return 0;

	if (is_minidump())
		slot_log_info.stability_test_flag = 0;

	slot_log_info.magic = STABILITY_TEST_MAGIC;

	mutex_lock(&stabilty_test_node_mutex);
	ret = private_slot_rw(1, STABILITY_TEST_SLOT, &slot_log_info,
			      sizeof(slot_log_info));
	mutex_unlock(&stabilty_test_node_mutex);
	return ret;
}

static ssize_t show_fastboot_panic(struct kobject *kobj,
				   struct kobj_attribute *attr, char *buf)
{
	return sprintf(buf, "%s fastboot panic.\n",
		       (slot_log_info.stability_test_flag & FASTBOOT_PANIC) ?
		       "enable" : "disable");
}

static ssize_t store_fastboot_panic(struct kobject *kobj,
				    struct kobj_attribute *attr,
				    const char *buf, size_t count)
{
	if (write_private_slot(FASTBOOT_PANIC, buf))
		pr_err(" %s write private slot error.\n", __func__);

	memset(&slot_log_info, 0, sizeof(slot_log_info));
	mutex_lock(&stabilty_test_node_mutex);
	private_slot_rw(0, STABILITY_TEST_SLOT, &slot_log_info,
			sizeof(slot_log_info));
	mutex_unlock(&stabilty_test_node_mutex);
	return count;
}

static ssize_t show_recovery_panic(struct kobject *kobj,
				   struct kobj_attribute *attr, char *buf)
{
	return sprintf(buf, "%s recovery panic.\n",
		       (slot_log_info.stability_test_flag & RECOVERY_PANIC) ?
		       "enable" : "disable");
}

static ssize_t store_recovery_panic(struct kobject *kobj,
				    struct kobj_attribute *attr,
				    const char *buf, size_t count)
{
	if (write_private_slot(RECOVERY_PANIC, buf))
		pr_err(" %s write private slot error.\n", __func__);

	memset(&slot_log_info, 0, sizeof(slot_log_info));
	mutex_lock(&stabilty_test_node_mutex);
	private_slot_rw(0, STABILITY_TEST_SLOT, &slot_log_info,
			sizeof(slot_log_info));
	mutex_unlock(&stabilty_test_node_mutex);
	return count;
}

static ssize_t show_page_poison(struct kobject *kobj,
				struct kobj_attribute *attr, char *buf)
{
	return sprintf(buf, "%s page poison.\n",
		       (slot_log_info.stability_test_flag & PAGE_POISON_FLAG) ?
		       "enable" : "disable");
}

static ssize_t store_page_poison(struct kobject *kobj,
				 struct kobj_attribute *attr,
				 const char *buf, size_t count)
{
	if (write_private_slot(PAGE_POISON_FLAG, buf))
		pr_err(" %s write private slot error.\n", __func__);

	memset(&slot_log_info, 0, sizeof(slot_log_info));
	mutex_lock(&stabilty_test_node_mutex);
	private_slot_rw(0, STABILITY_TEST_SLOT, &slot_log_info,
			sizeof(slot_log_info));
	mutex_unlock(&stabilty_test_node_mutex);
	return count;
}

static ssize_t show_wlan_ssr(struct kobject *kobj,
			     struct kobj_attribute *attr, char *buf)
{
	return sprintf(buf, "%s wlan ssr.\n",
		       (slot_log_info.stability_test_flag & WLAN_SSR) ?
		       "enable" : "disable");
}

static ssize_t store_wlan_ssr(struct kobject *kobj,
			      struct kobj_attribute *attr,
			      const char *buf, size_t count)
{
	if (write_private_slot(WLAN_SSR, buf))
		pr_err(" %s write private slot error.\n", __func__);

	memset(&slot_log_info, 0, sizeof(slot_log_info));
	mutex_lock(&stabilty_test_node_mutex);
	private_slot_rw(0, STABILITY_TEST_SLOT, &slot_log_info,
			sizeof(slot_log_info));
	mutex_unlock(&stabilty_test_node_mutex);
	return count;
}

static struct kobj_attribute stability_test =
	__ATTR(stability_test, 0644, show_stability_test, store_stability_test);
static struct kobj_attribute fastboot_panic =
	__ATTR(fastboot_panic, 0644, show_fastboot_panic, store_fastboot_panic);
static struct kobj_attribute recovery_panic =
	__ATTR(recovery_panic, 0644, show_recovery_panic, store_recovery_panic);
static struct kobj_attribute page_poison =
	__ATTR(page_poison, 0644, show_page_poison, store_page_poison);
static struct kobj_attribute wlan_ssr =
	__ATTR(wlan_ssr, 0644, show_wlan_ssr, store_wlan_ssr);

static int __init stability_test_init(void)
{
	int ret;

	memset(&slot_log_info, 0, sizeof(slot_log_info));
	mutex_lock(&stabilty_test_node_mutex);
	private_slot_rw(0, STABILITY_TEST_SLOT, &slot_log_info,
			sizeof(slot_log_info));
	mutex_unlock(&stabilty_test_node_mutex);

	get_fastboot_panic = meizu_get_fastboot_panic;
	get_recovery_panic = meizu_get_recovery_panic;

	stability_kobj = meizu_sysfslink_get_kobj("stability");
	if (!stability_kobj)
		return -ENOMEM;

	ret = sysfs_create_file(stability_kobj, &stability_test.attr);
	ret |= sysfs_create_file(stability_kobj, &fastboot_panic.attr);
	ret |= sysfs_create_file(stability_kobj, &recovery_panic.attr);
	ret |= sysfs_create_file(stability_kobj, &page_poison.attr);
	ret |= sysfs_create_file(stability_kobj, &wlan_ssr.attr);
	if (ret)
		kobject_put(stability_kobj);
	return ret;
}

static void __exit stability_test_exit(void)
{
	if (stability_kobj) {
		sysfs_remove_file(stability_kobj, &stability_test.attr);
		sysfs_remove_file(stability_kobj, &fastboot_panic.attr);
		/*
		 * ROM quirk, preserved on purpose: the exit path removes only
		 * four of the five attributes and never removes
		 * recovery_panic.attr (the .rela.exit.text set has 0x30/0x50/
		 * 0x90/0xb0 and no 0x70).  Do not "fix" this.
		 */
		sysfs_remove_file(stability_kobj, &page_poison.attr);
		sysfs_remove_file(stability_kobj, &wlan_ssr.attr);
		kobject_put(stability_kobj);
	}
}

module_init(stability_test_init);
module_exit(stability_test_exit);

MODULE_AUTHOR("bsp@meizu");
MODULE_LICENSE("GPL v2");
