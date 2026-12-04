// SPDX-License-Identifier: GPL-2.0-only
/*
 * Meizu charger/battery thermal driver (mz_chg_thermal)
 *
 * Reconstruction of the ROM vendor_dlkm module mz_chg_thermal.ko
 * (Meizu 21 / M2461 / SM8650 / 6.1.25).  Facts used (see
 * 07-verify/REBUILD-mz_chg_thermal.md):
 *
 *  - module-local BTF gives struct charger_thermal_dev (376 B), the function
 *    prototypes and enum discharging_voter (identical to the one in the ROM
 *    mz_chg_interface.ko that provides mz_chg_discharging_vote());
 *  - exports: mz_chg_thermal_update_tbat(unsigned int),
 *             mz_chg_thermal_update_tusb(unsigned int);
 *  - the three thermal zones are registered through
 *    devm_thermal_of_zone_register(&pdev->dev, id, pdev, ops) with ids 0/1/2;
 *  - the workqueue is create_singlethread_workqueue("charger_thermal_workqueue")
 *    (flags 0x000e000a in the ROM = WQ_UNBOUND|WQ_MEM_RECLAIM|__WQ_LEGACY|
 *    __WQ_ORDERED|__WQ_ORDERED_EXPLICIT).
 *
 * The four ROM log formats embed a literal file name and take __LINE__ as the
 * %5d argument.  The original line layout is not recoverable, so the ROM's
 * line-number immediates (50/79/118/185/200) are passed explicitly; this keeps
 * the machine code identical.
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/types.h>
#include <linux/err.h>
#include <linux/slab.h>
#include <linux/mutex.h>
#include <linux/workqueue.h>
#include <linux/thermal.h>
#include <linux/power_supply.h>
#include <linux/platform_device.h>
#include <linux/of.h>

/* enum discharging_voter, byte-identical to ROM mz_chg_interface.ko BTF.
 * The ROM header spells the enumerators without explicit values and with a
 * trailing comma; that text is what makes mz_chg_discharging_vote's genksyms
 * CRC come out as 0xa2f5cb8c (verified, see the rebuild report). */
enum discharging_voter {
	CMD_DISCHARGING,
	USB_CONNECTOR_HOT,
	USER_CHARGE_LIMIT,
	USER_WLS_CHARGE_LIMIT,
	DISCHARGING_VOTER_MAX,
};

extern void mz_chg_discharging_vote(enum discharging_voter voter,
				    bool discharging);

/*
 * ROM struct layout (BTF + the 0x178-byte devm_kzalloc / devm_kmalloc call):
 *   dev=0x00 usb_hot=0x08 thermal_wq=0x10
 *   usb_thermal_delayed_work=0x18 battery_thermal_delayed_work=0xa0
 *   pusb_tzd=0x128 pbattery_tzd_high=0x130 pbattery_tzd_low=0x138
 *   battery_thermal_lock=0x140 batt_thm_update=0x170 thermal_update_en=0x171
 */
struct charger_thermal_dev {
	struct device *dev;
	bool usb_hot;
	struct workqueue_struct *thermal_wq;
	struct delayed_work usb_thermal_delayed_work;
	struct delayed_work battery_thermal_delayed_work;
	struct thermal_zone_device *pusb_tzd;
	struct thermal_zone_device *pbattery_tzd_high;
	struct thermal_zone_device *pbattery_tzd_low;
	struct mutex battery_thermal_lock;
	bool batt_thm_update;
	bool thermal_update_en;
};

/* ROM .symtab shows both as LOCAL OBJECT.  The ROM body reloads the pointer
 * after every external call (LTO build); our non-LTO clang CSEs it, which is
 * why usb_thermal_cb/battery_thermal_cb come out 12 B / 4 B shorter. */
static bool probe_done;
static struct charger_thermal_dev *g_charger_thermal_dev;

/* ROM .data initial values are 0x9c4 (2500) for both; the ROM compares them
 * with signed branches (b.lt/b.gt), so they are int, not unsigned. */
static int last_tbat = 2500;
static int last_tusb = 2500;

/* ROM log tag: the file name is literal, %5d is __LINE__, %s is __func__ */
#define CHG_LOG(level, line, fmt, ...)					\
	printk(level "BATTERY_CHG [mz_chg_thermal.c %5d] %s: " fmt,	\
	       line, __func__, ##__VA_ARGS__)

static int mz_chg_thermal_probe(struct platform_device *pdev);
static int mz_chg_thermal_remove(struct platform_device *pdev);
static void usb_thermal_cb(struct work_struct *work);
static void battery_thermal_cb(struct work_struct *work);
static int usb_thermal_get_temp(struct thermal_zone_device *tz, int *temp);
static int battery_thermal_get_temp(struct thermal_zone_device *tz, int *temp);

/* ROM .rodata order: match table at 0x000, then the three ops structs */
static const struct of_device_id mz_chg_thermal_match_table[] = {
	{ .compatible = "meizu,charger_thermal" },
	{ }
};

static const struct thermal_zone_device_ops usb_thermal_ops = {
	.get_temp = usb_thermal_get_temp,
};

static const struct thermal_zone_device_ops battery_high_thermal_ops = {
	.get_temp = battery_thermal_get_temp,
};

static const struct thermal_zone_device_ops battery_low_thermal_ops = {
	.get_temp = battery_thermal_get_temp,
};

void mz_chg_thermal_update_tbat(unsigned int tbat)
{
	struct charger_thermal_dev *dev = g_charger_thermal_dev;

	if (!probe_done)
		return;

	if (!dev->thermal_update_en)
		return;

	if (IS_ERR(dev->pbattery_tzd_high) || IS_ERR(dev->pbattery_tzd_low)) {
		CHG_LOG(KERN_WARNING, 50,
			"battery thermal devices is not inited\n");
		return;
	}

	if (last_tbat == tbat)
		return;
	last_tbat = tbat;

	if (!dev || !dev->thermal_wq)
		return;

	queue_delayed_work(dev->thermal_wq, &dev->battery_thermal_delayed_work,
			   0);
}
EXPORT_SYMBOL(mz_chg_thermal_update_tbat);

void mz_chg_thermal_update_tusb(unsigned int tusb)
{
	struct charger_thermal_dev *dev = g_charger_thermal_dev;

	if (!probe_done)
		return;

	if (!dev->thermal_update_en)
		return;

	if (IS_ERR(dev->pusb_tzd)) {
		CHG_LOG(KERN_WARNING, 79,
			"usb thermal devices is not inited\n");
		return;
	}

	if (last_tusb == tusb)
		return;
	last_tusb = tusb;

	if (!dev || !dev->thermal_wq)
		return;

	queue_delayed_work(dev->thermal_wq, &dev->usb_thermal_delayed_work, 0);
}
EXPORT_SYMBOL(mz_chg_thermal_update_tusb);

static int mz_chg_thermal_probe(struct platform_device *pdev)
{
	struct charger_thermal_dev *dev;

	/* ROM immediate is 0xdc0 = GFP_KERNEL | __GFP_ZERO -> devm_kzalloc */
	dev = devm_kzalloc(&pdev->dev, sizeof(*dev), GFP_KERNEL);
	if (!dev)
		return -ENOMEM;

	dev->dev = &pdev->dev;
	dev->usb_hot = false;
	g_charger_thermal_dev = dev;

	dev->thermal_wq = create_singlethread_workqueue("charger_thermal_workqueue");
	if (!dev->thermal_wq) {
		CHG_LOG(KERN_ERR, 185,
			"fail to create workqueue charger_thermal_workqueue.\n");
		return -1;
	}

	INIT_DELAYED_WORK(&dev->usb_thermal_delayed_work, usb_thermal_cb);
	INIT_DELAYED_WORK(&dev->battery_thermal_delayed_work,
			  battery_thermal_cb);

	dev->thermal_update_en = false;
	queue_delayed_work(g_charger_thermal_dev->thermal_wq,
			   &g_charger_thermal_dev->usb_thermal_delayed_work,
			   15000);

	dev->pusb_tzd = devm_thermal_of_zone_register(&pdev->dev, 0, pdev,
						      &usb_thermal_ops);
	dev->pbattery_tzd_high = devm_thermal_of_zone_register(&pdev->dev, 1,
							       pdev,
							       &battery_high_thermal_ops);
	dev->pbattery_tzd_low = devm_thermal_of_zone_register(&pdev->dev, 2,
							      pdev,
							      &battery_low_thermal_ops);

	probe_done = true;
	CHG_LOG(KERN_ERR, 200, "probe done\n");

	return 0;
}

static int mz_chg_thermal_remove(struct platform_device *pdev)
{
	cancel_delayed_work(&g_charger_thermal_dev->usb_thermal_delayed_work);

	return 0;
}

/* usb connector temperature: vote against charging above 60 C, resume at 45 C */
static void usb_thermal_cb(struct work_struct *work)
{
	struct charger_thermal_dev *dev = g_charger_thermal_dev;
	struct power_supply *psy;
	union power_supply_propval val = { 0 };

	psy = power_supply_get_by_name("usb");

	if (!dev->thermal_update_en) {
		dev->thermal_update_en = true;
		return;
	}

	if (!psy) {
		CHG_LOG(KERN_ERR, 118, "failed to get psy");
		return;
	}

	power_supply_get_property(psy, POWER_SUPPLY_PROP_ONLINE, &val);

	if (last_tusb >= 6000) {
		if (dev->usb_hot)
			return;
		if (!val.intval)
			return;
		dev->usb_hot = true;
		mz_chg_discharging_vote(USB_CONNECTOR_HOT, true);
		thermal_zone_device_update(dev->pusb_tzd,
					   THERMAL_EVENT_UNSPECIFIED);
	} else if (last_tusb <= 4500) {
		if (!dev->usb_hot)
			return;
		dev->usb_hot = false;
		mz_chg_discharging_vote(USB_CONNECTOR_HOT, false);
		thermal_zone_device_update(dev->pusb_tzd,
					   THERMAL_EVENT_UNSPECIFIED);
	}
}

static void battery_thermal_cb(struct work_struct *work)
{
	struct charger_thermal_dev *dev = g_charger_thermal_dev;

	if (!dev->thermal_update_en)
		return;

	thermal_zone_device_update(dev->pbattery_tzd_high,
				   THERMAL_EVENT_UNSPECIFIED);
	thermal_zone_device_update(dev->pbattery_tzd_low,
				   THERMAL_EVENT_UNSPECIFIED);
}

/* values are centi-degrees, thermal core expects milli-degrees */
static int usb_thermal_get_temp(struct thermal_zone_device *tz, int *temp)
{
	*temp = last_tusb * 10;

	return 0;
}

static int battery_thermal_get_temp(struct thermal_zone_device *tz, int *temp)
{
	*temp = last_tbat * 10;

	return 0;
}

static struct platform_driver mz_chg_thermal_driver = {
	.probe = mz_chg_thermal_probe,
	.remove = mz_chg_thermal_remove,
	.driver = {
		.name = "mz_charger_thermal",
		.of_match_table = mz_chg_thermal_match_table,
	},
};

static int __init mz_chg_thermal_init(void)
{
	return platform_driver_register(&mz_chg_thermal_driver);
}

static void __exit mz_chg_thermal_exit(void)
{
	platform_driver_unregister(&mz_chg_thermal_driver);
}

module_init(mz_chg_thermal_init);
module_exit(mz_chg_thermal_exit);

MODULE_DESCRIPTION("Meizu Battery Monitor Module");
MODULE_AUTHOR("<chenyongjian@meizu.com>");
MODULE_LICENSE("GPL v2");
