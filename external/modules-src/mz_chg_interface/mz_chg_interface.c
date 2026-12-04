// SPDX-License-Identifier: GPL-2.0-only
/*
 * Meizu charger interface (mz_chg_interface)
 *
 * Reconstruction of the ROM vendor_dlkm module mz_chg_interface.ko
 * (Meizu 21 / M2461 / SM8650 / 6.1.25).  Facts used (see
 * 07-verify/REBUILD-mz_chg_interface.md):
 *
 *  - module-local split BTF (32 types) gives the two exported prototypes,
 *    enum discharging_voter, the fcc-limit cooling-device callbacks, the
 *    Meizu property-id enums and struct soh_count;
 *  - exports (__ksymtab, not _gpl): mz_chg_discharging_vote=a2f5cb8c,
 *    mz_chg_interface_register_cd=3358eded;
 *  - imports meizu-sys's mz_sysfs_{create,destory}_directory* for its sysfs
 *    tree ("charger" / "usb_c" under it / "wired");
 *  - the discharge votes are pushed into power_supply "battery" through the
 *    Meizu private property MZ_BATT_CMD_DISCHARGING (305);
 *  - SoH is computed from CHARGE_FULL vs a per-battery-model design capacity
 *    and clamped with a 16-entry cycle-count table (soh_count).
 *
 * The ROM log formats embed a literal file name and take __LINE__ as the %5d
 * argument.  The original line layout is not recoverable, so the ROM's
 * line-number immediates are passed explicitly (same approach as
 * mz_chg_thermal/mz_enhance_qcom_wdog); the machine code is identical.
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/types.h>
#include <linux/err.h>
#include <linux/device.h>
#include <linux/kobject.h>
#include <linux/of.h>
#include <linux/of_device.h>
#include <linux/platform_device.h>
#include <linux/power_supply.h>
#include <linux/string.h>
#include <linux/thermal.h>
#include <linux/minmax.h>

#include "mz_chg_interface.h"

/* printk level bytes are part of the ROM .rodata.str1.1: "\0013" = KERN_ERR,
 * "\0014" = KERN_WARNING (same macro as mz_chg_thermal). */
#define CHG_LOG(level, line, fmt, ...)					\
	printk(level "BATTERY_CHG [mz_chg_interface.c %5d] %s: " fmt,	\
	       line, __func__, ##__VA_ARGS__)

/* ROM .data+0x000: cycle-count -> SoH cap table (struct soh_count[16]) */
struct soh_count {
	int count_low;
	int count_high;
	int soh;
};

struct soh_count soh_count[16] = {
	{ 0, 100, 101 },
	{ 100, 200, 100 },
	{ 200, 300, 99 },
	{ 300, 400, 97 },
	{ 400, 500, 96 },
	{ 500, 600, 96 },
	{ 600, 700, 95 },
	{ 700, 800, 94 },
	{ 800, 900, 94 },
	{ 900, 1000, 93 },
	{ 1000, 1100, 92 },
	{ 1100, 1200, 91 },
	{ 1200, 1300, 91 },
	{ 1300, 1400, 90 },
	{ 1400, 1500, 90 },
	{ 1500, 1600, 89 },
};

/* .bss objects, in ROM order:
 *   +0x00 mz_chg_interface_register_cd.inited (static bool, block scope)
 *   +0x08 gdev
 *   +0x10 mz_chg_cd
 *   +0x18 mz_chg_discharging_vote.discharging_vote[4] (block scope)
 *   +0x20 cd_max_fcc_limit
 *   +0x28 mz_charger_attrs (1 byte; only its address is used, attrs_size is 0)
 *   +0x2c wired_level_store.hlos_discharging_state (static bool, block scope)
 */
static struct device *gdev;
static struct thermal_cooling_device *mz_chg_cd;
static unsigned long cd_max_fcc_limit;

static int mz_chg_cd_get_max_fcc_limit(struct thermal_cooling_device *tcd,
				       unsigned long *state);
static int mz_chg_cd_get_fcc_limit(struct thermal_cooling_device *tcd,
				   unsigned long *state);
static int mz_chg_cd_set_fcc_limit(struct thermal_cooling_device *tcd,
				   unsigned long state);

/* .rodata+0x00 (56 B), .rodata+0x38 (400 B): ROM order is ops, match table */
static const struct thermal_cooling_device_ops mz_chg_cd_ops = {
	.get_max_state = mz_chg_cd_get_max_fcc_limit,
	.get_cur_state = mz_chg_cd_get_fcc_limit,
	.set_cur_state = mz_chg_cd_set_fcc_limit,
};

static const struct of_device_id mz_chg_interface_match_table[] = {
	{ .compatible = "meizu,chg_interface" },
	{ }
};

static int mz_chg_interface_probe(struct platform_device *pdev);
static int mz_chg_interface_remove(struct platform_device *pdev);

/* .data+0xc0: driver */
static struct platform_driver mz_chg_interface_driver = {
	.probe = mz_chg_interface_probe,
	.remove = mz_chg_interface_remove,
	.driver = {
		.name = "mz_chg_interface",
		.of_match_table = mz_chg_interface_match_table,
	},
};

static ssize_t usb_typec_orientation_show(struct kobject *kobj,
					  struct kobj_attribute *attr,
					  char *buf);
static ssize_t pps_online_show(struct kobject *kobj,
			       struct kobj_attribute *attr, char *buf);
static ssize_t cmd_discharging_show(struct kobject *kobj,
				    struct kobj_attribute *attr, char *buf);
static ssize_t cmd_discharging_store(struct kobject *kobj,
				     struct kobj_attribute *attr,
				     const char *buf, size_t count);
static ssize_t wired_level_show(struct kobject *kobj,
				struct kobj_attribute *attr, char *buf);
static ssize_t wired_level_store(struct kobject *kobj,
				 struct kobj_attribute *attr,
				 const char *buf, size_t count);
static ssize_t soh_show(struct kobject *kobj, struct kobj_attribute *attr,
			char *buf);
static ssize_t discharge_cur_show(struct kobject *kobj,
				  struct kobj_attribute *attr, char *buf);

/* .data+0x1b8 / 0x1e0 / 0x208: sysfs directories, .data+0x230 / 0x280: attrs */
static struct mz_sysfs_attr mz_usb_c_attrs[2] = {
	{
		.kattr = {
			.attr = { .name = "plug_orient", .mode = 0444 },
			.show = usb_typec_orientation_show,
		},
	},
	{
		.kattr = {
			.attr = { .name = "pps_online", .mode = 0444 },
			.show = pps_online_show,
		},
	},
};

static struct mz_sysfs_attr mz_wired_attrs[4] = {
	{
		.kattr = {
			.attr = { .name = "cmd_discharging", .mode = 0644 },
			.show = cmd_discharging_show,
			.store = cmd_discharging_store,
		},
	},
	{
		.kattr = {
			.attr = { .name = "wired_level", .mode = 0644 },
			.show = wired_level_show,
			.store = wired_level_store,
		},
	},
	{
		.kattr = {
			.attr = { .name = "soh", .mode = 0444 },
			.show = soh_show,
		},
	},
	{
		.kattr = {
			.attr = { .name = "discharge_cur", .mode = 0444 },
			.show = discharge_cur_show,
		},
	},
};

/* The ROM's "charger" directory carries no attributes: mz_charger_attrs is a
 * zero-length array (the ROM .BTF has the ARRAY type struct mz_sysfs_attr[0]),
 * so .attrs_size is 0 and the helper never dereferences it. */
static struct mz_sysfs_attr mz_charger_attrs[0];

static struct mz_sysfs_directory mz_charger = {
	.dirname = "charger",
	.attrs = mz_charger_attrs,
	.attrs_size = ARRAY_SIZE(mz_charger_attrs),
};

static struct mz_sysfs_directory mz_usb_c = {
	.dirname = "usb_c",
	.attrs = mz_usb_c_attrs,
	.attrs_size = ARRAY_SIZE(mz_usb_c_attrs),
};

static struct mz_sysfs_directory mz_wired = {
	.dirname = "wired",
	.attrs = mz_wired_attrs,
	.attrs_size = ARRAY_SIZE(mz_wired_attrs),
};

/*
 * Register the battery cooling device once the platform device is known.
 * No argument in the ROM ABI (BTF FUNC_PROTO "void (void)", kCFI 0xa540670c
 * shared with cleanup_module).
 */
void mz_chg_interface_register_cd(void)
{
	static bool inited;

	if (inited)
		return;
	if (!gdev)
		return;

	inited = true;
	mz_chg_cd = devm_thermal_of_cooling_device_register(gdev, gdev->of_node,
							    "mz_chg", NULL,
							    &mz_chg_cd_ops);
}
EXPORT_SYMBOL(mz_chg_interface_register_cd);

/*
 * One vote (CMD_DISCHARGING / USB_CONNECTOR_HOT / USER_CHARGE_LIMIT /
 * USER_WLS_CHARGE_LIMIT) is latched per voter and the OR of all four is
 * pushed to the battery power_supply as MZ_BATT_CMD_DISCHARGING.
 *
 * The ROM's guard is `voter > DISCHARGING_VOTER_MAX` (not >=), so voter ==
 * DISCHARGING_VOTER_MAX passes the early return and then hits the UBSAN
 * bounds trap (brk #0x5512) in front of discharging_vote[4]; preserved.
 */
noinline void mz_chg_discharging_vote(enum discharging_voter voter, bool discharging)
{
	static bool discharging_vote[DISCHARGING_VOTER_MAX];
	struct power_supply *psy;
	union power_supply_propval val = { 0 };

	if (voter > DISCHARGING_VOTER_MAX)
		return;

	psy = power_supply_get_by_name("battery");
	if (!psy) {
		CHG_LOG(KERN_ERR, 808, "failed to get psy\n");
		return;
	}

	discharging_vote[voter] = discharging;

	if (!discharging_vote[0] && !discharging_vote[1] &&
	    !discharging_vote[2] && !discharging_vote[3])
		val.intval = 0;
	else
		val.intval = 1;

	power_supply_set_property(psy,
				  (enum power_supply_property)MZ_BATT_CMD_DISCHARGING,
				  &val);
}
EXPORT_SYMBOL(mz_chg_discharging_vote);

static int mz_chg_cd_get_max_fcc_limit(struct thermal_cooling_device *tcd,
				       unsigned long *state)
{
	struct power_supply *psy;
	union power_supply_propval val = { 0 };

	psy = power_supply_get_by_name("battery");
	if (!psy) {
		CHG_LOG(KERN_ERR, 715, "Failed to get battery psy\n");
		return 0;
	}

	power_supply_get_property(psy,
				  (enum power_supply_property)MZ_BATT_MAX_FCC,
				  &val);
	cd_max_fcc_limit = val.intval;
	*state = val.intval;

	return 0;
}

static int mz_chg_cd_get_fcc_limit(struct thermal_cooling_device *tcd,
				   unsigned long *state)
{
	struct power_supply *psy;
	union power_supply_propval val = { 0 };

	psy = power_supply_get_by_name("battery");
	if (!psy) {
		CHG_LOG(KERN_ERR, 737, "Failed to get battery psy\n");
		return 0;
	}

	power_supply_get_property(psy,
				  (enum power_supply_property)MZ_BATT_THERMAL_FCC,
				  &val);
	if (val.intval && cd_max_fcc_limit)
		*state = val.intval;

	return 0;
}

static int mz_chg_cd_set_fcc_limit(struct thermal_cooling_device *tcd,
				   unsigned long state)
{
	struct power_supply *psy;
	union power_supply_propval val = { 0 };

	psy = power_supply_get_by_name("battery");
	if (!psy) {
		CHG_LOG(KERN_ERR, 761, "Failed to get battery psy\n");
		return 0;
	}

	if (!cd_max_fcc_limit)
		return 0;

	CHG_LOG(KERN_WARNING, 765,
		"charger cooling devices vote level to %d\n", state);
	val.intval = state;
	power_supply_set_property(psy,
				  (enum power_supply_property)MZ_BATT_THERMAL_FCC,
				  &val);

	return 0;
}

static int mz_chg_interface_probe(struct platform_device *pdev)
{
	mz_sysfs_create_directory(&mz_charger, NULL);
	mz_sysfs_create_directory(&mz_usb_c, NULL);
	mz_sysfs_create_directory_specify_parent(&mz_wired, NULL,
						 mz_charger.dir);

	gdev = &pdev->dev;
	CHG_LOG(KERN_ERR, 874, "probe done\n");

	return 0;
}

static int mz_chg_interface_remove(struct platform_device *pdev)
{
	mz_sysfs_destory_directory(&mz_usb_c);
	mz_sysfs_destory_directory(&mz_wired);
	mz_sysfs_destory_directory(&mz_charger);

	return 0;
}

static ssize_t usb_typec_orientation_show(struct kobject *kobj,
					  struct kobj_attribute *attr,
					  char *buf)
{
	struct power_supply *psy;
	union power_supply_propval val = { 0 };

	psy = power_supply_get_by_name("usb");
	if (!psy) {
		CHG_LOG(KERN_ERR, 43, "Failed to get usb psy\n");
		return scnprintf(buf, PAGE_SIZE, "%d\n", -ENODEV);
	}

	power_supply_get_property(psy,
				  (enum power_supply_property)MZ_USB_TYPEC_ORIENTATION,
				  &val);

	return scnprintf(buf, PAGE_SIZE, "%d\n", val.intval);
}

static ssize_t pps_online_show(struct kobject *kobj,
			       struct kobj_attribute *attr, char *buf)
{
	struct power_supply *psy;
	union power_supply_propval val = { 0 };

	psy = power_supply_get_by_name("usb");
	if (!psy) {
		CHG_LOG(KERN_ERR, 62, "Failed to get usb psy\n");
		return scnprintf(buf, PAGE_SIZE, "%d\n", -ENODEV);
	}

	power_supply_get_property(psy, POWER_SUPPLY_PROP_USB_TYPE, &val);

	return scnprintf(buf, PAGE_SIZE, "%d\n",
			 val.intval == POWER_SUPPLY_USB_TYPE_PD_PPS);
}

static ssize_t cmd_discharging_show(struct kobject *kobj,
				    struct kobj_attribute *attr, char *buf)
{
	struct power_supply *psy;
	union power_supply_propval val = { 0 };

	psy = power_supply_get_by_name("battery");
	if (!psy) {
		CHG_LOG(KERN_ERR, 93, "Failed to get battery psy\n");
		return scnprintf(buf, PAGE_SIZE, "%d\n", -ENODEV);
	}

	power_supply_get_property(psy,
				  (enum power_supply_property)MZ_BATT_CMD_DISCHARGING,
				  &val);

	return scnprintf(buf, PAGE_SIZE, "%d\n", val.intval);
}

static ssize_t cmd_discharging_store(struct kobject *kobj,
				     struct kobj_attribute *attr,
				     const char *buf, size_t count)
{
	struct power_supply *psy;
	bool enable = false;
	int ret;

	ret = kstrtobool(buf, &enable);
	if (ret)
		return -EINVAL;

	psy = power_supply_get_by_name("battery");
	if (!psy) {
		CHG_LOG(KERN_ERR, 117, "Failed to get battery psy\n");
		return -ENODEV;
	}

	CHG_LOG(KERN_WARNING, 121, "cmd_discharging = %d\n", enable);
	mz_chg_discharging_vote(CMD_DISCHARGING, enable);

	return count;
}

static ssize_t wired_level_show(struct kobject *kobj,
				struct kobj_attribute *attr, char *buf)
{
	struct power_supply *psy;
	union power_supply_propval val = { 0 };

	psy = power_supply_get_by_name("battery");
	if (!psy) {
		CHG_LOG(KERN_ERR, 221, "Failed to get battery psy\n");
		return scnprintf(buf, PAGE_SIZE, "%d\n", -ENODEV);
	}

	power_supply_get_property(psy,
				  (enum power_supply_property)MZ_BATT_WIRED_LEVEL,
				  &val);

	return scnprintf(buf, PAGE_SIZE, "%d\n", val.intval);
}

static ssize_t wired_level_store(struct kobject *kobj,
				 struct kobj_attribute *attr,
				 const char *buf, size_t count)
{
	static int hlos_discharging_state;
	struct power_supply *psy;
	int level = 0;
	union power_supply_propval val = { 0 };
	int ret;

	ret = sscanf(buf, "%d\n", &level);
	if (!ret)
		return -EINVAL;

	psy = power_supply_get_by_name("battery");
	if (!psy) {
		CHG_LOG(KERN_ERR, 247, "Failed to get battery psy\n");
		return -ENODEV;
	}

	/* the ROM stores val.intval before the log call (level is still live
	 * in the printk argument register) */
	val.intval = level;
	CHG_LOG(KERN_WARNING, 251, "wired_level = %d\n", level);
	power_supply_set_property(psy,
				  (enum power_supply_property)MZ_BATT_WIRED_LEVEL,
				  &val);

	if (!level && !hlos_discharging_state) {
		mz_chg_discharging_vote(USER_CHARGE_LIMIT, true);
		hlos_discharging_state = true;
	} else if (level > 0 && hlos_discharging_state) {
		mz_chg_discharging_vote(USER_CHARGE_LIMIT, false);
		hlos_discharging_state = false;
	}

	return count;
}

/* State of health: CHARGE_FULL against a per-battery-model design capacity,
 * capped by the cycle-count table above (ROM returns 101 for cycles < 100). */
static ssize_t soh_show(struct kobject *kobj, struct kobj_attribute *attr,
			char *buf)
{
	struct power_supply *psy;
	union power_supply_propval val_cycle = { 0 };
	union power_supply_propval val_full = { 0 };
	union power_supply_propval val_model = { 0 };
	int design;
	int percent;
	int soh = 0;
	int i;

	psy = power_supply_get_by_name("battery");
	if (!psy) {
		CHG_LOG(KERN_ERR, 180, "Failed to get battery psy\n");
		soh = -ENODEV;
	} else {
		power_supply_get_property(psy, POWER_SUPPLY_PROP_CYCLE_COUNT,
					  &val_cycle);
		power_supply_get_property(psy, POWER_SUPPLY_PROP_CHARGE_FULL,
					  &val_full);
		power_supply_get_property(psy, POWER_SUPPLY_PROP_MODEL_NAME,
					  &val_model);

		design = !strcmp(val_model.strval,
				 "MEIZU-V2-4.53-SCUD-ATL-20230821-BA461") ?
			 4685000 : 0;
		design = !strcmp(val_model.strval,
				 "MEIZU-V2-4.53-JIADE-GY-20230731-BA461") ?
			 4675000 : design;
		percent = val_full.intval * 100 / design;

		for (i = 0; i < ARRAY_SIZE(soh_count); i++) {
			if (val_cycle.intval >= soh_count[i].count_low &&
			    val_cycle.intval < soh_count[i].count_high)
				soh = min(soh_count[i].soh, percent);
		}
	}

	return scnprintf(buf, PAGE_SIZE, "%d\n", soh);
}

static ssize_t discharge_cur_show(struct kobject *kobj,
				  struct kobj_attribute *attr, char *buf)
{
	struct power_supply *psy;
	union power_supply_propval val = { 0 };

	psy = power_supply_get_by_name("battery");
	if (!psy) {
		CHG_LOG(KERN_ERR, 276, "Failed to get battery psy\n");
		return scnprintf(buf, PAGE_SIZE, "%d\n", -ENODEV);
	}

	power_supply_get_property(psy,
				  (enum power_supply_property)MZ_BATT_DISCHARGE_CUR,
				  &val);
	CHG_LOG(KERN_ERR, 283, "discharge_cur_show %d\n", val.intval);

	return scnprintf(buf, PAGE_SIZE, "%d\n", val.intval);
}

static int __init mz_chg_interface_init(void)
{
	return __platform_driver_register(&mz_chg_interface_driver,
					  THIS_MODULE);
}

static void __exit mz_chg_interface_exit(void)
{
	platform_driver_unregister(&mz_chg_interface_driver);
}

module_init(mz_chg_interface_init);
module_exit(mz_chg_interface_exit);

MODULE_DESCRIPTION("MEIZU charger interface driver");
MODULE_LICENSE("GPL v2");
