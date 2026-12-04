// SPDX-License-Identifier: GPL-2.0
/* mz_vbat_monitor - Meizu battery voltage monitor (reconstructed from ROM). */
#include <linux/device.h>
#include <linux/errno.h>
#include <linux/jiffies.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/power_supply.h>
#include <linux/types.h>
#include <linux/workqueue.h>
#include "boot_mode.h"
/* Provided by mpower_logger.ko (vendor export CRC 0xa441477e). */
extern void mpower_print(const char *fmt, ...);

#define VBAT_LOW_UV		3300000
#define VBAT_LOW_MAX_TIMES	2
#define VBAT_SAMPLE_MS		10000
#define VBAT_FIRST_SAMPLE_MS	60000

static bool vbat_monitor_vbat_low;
struct workqueue_struct *vbat_monitor_wq;
struct delayed_work vbat_monitor_delayed_work;

#define mz_chg_log(level, fmt, args...) printk(level "BATTERY_CHG [" __FILE__ " %5d] %s: " fmt, __LINE__, __func__, ##args)
#define mz_chg_err(fmt, args...) mz_chg_log(KERN_ERR, fmt, ##args)
#define mz_chg_warn(fmt, args...) do { mz_chg_log(KERN_WARNING, fmt, ##args); mpower_print(fmt, ##args); } while (0)

static void vbat_monitor_delayed_work_cb(struct work_struct *work)
{
	struct power_supply *batt_psy = power_supply_get_by_name("battery");
	struct power_supply *usb_psy = power_supply_get_by_name("usb");
	struct power_supply *wls_psy = power_supply_get_by_name("wireless");
	union power_supply_propval vbat = { 0 };
	union power_supply_propval usb_online = { 0 };
	union power_supply_propval dc_online = { 0 };
	union power_supply_propval wls_online = { 0 };
	union power_supply_propval cap = { 0 };
	static int vbat_low_counter;
	if (!batt_psy || !usb_psy || !wls_psy) {
		mz_chg_err("Failed to get psy\n");
		goto out;
	}
	if (get_boot_mode() == BOOT_MODE_CHARGE) {
		vbat_monitor_vbat_low = false;
		power_supply_get_property(batt_psy, POWER_SUPPLY_PROP_CAPACITY, &cap);
		return;
	}

	/*
	 * Both charger inputs are sampled; the vendor code asks the "usb"
	 * supply twice with the same property and two destinations (kept
	 * verbatim, it is what the ROM does).
	 */
	power_supply_get_property(batt_psy, POWER_SUPPLY_PROP_VOLTAGE_NOW, &vbat);
	power_supply_get_property(usb_psy, POWER_SUPPLY_PROP_ONLINE,
				  &usb_online);
	power_supply_get_property(usb_psy, POWER_SUPPLY_PROP_ONLINE,
				  &dc_online);
	power_supply_get_property(wls_psy, POWER_SUPPLY_PROP_ONLINE,
				  &wls_online);
	if (dc_online.intval && !vbat_monitor_vbat_low &&
	    usb_online.intval != 1)
		goto reset;
	if (wls_online.intval && !vbat_monitor_vbat_low)
		goto reset;

	if (vbat.intval < VBAT_LOW_UV) {
		if (vbat_low_counter < VBAT_LOW_MAX_TIMES)
			vbat_low_counter++;
		if (vbat_monitor_vbat_low)
			goto out;

		mz_chg_warn("[mpower][battery] warning: vbat < %duV, times %d\n", VBAT_LOW_UV, vbat_low_counter);
		if (vbat_low_counter < VBAT_LOW_MAX_TIMES)
			goto out;
		mz_chg_warn("[mpower][battery] warning: update soc as 0 percent\n");
		vbat_monitor_vbat_low = true;
		power_supply_get_property(batt_psy, POWER_SUPPLY_PROP_CAPACITY, &cap);
	} else {
		if (vbat_low_counter > 0)
			vbat_low_counter--;

		/* only reported while the low state is latched */
		if (!vbat_monitor_vbat_low)
			goto out;
		mz_chg_warn("[mpower][battery] warning: vbat >= %duV, times %d\n", VBAT_LOW_UV, VBAT_LOW_MAX_TIMES - vbat_low_counter);
		if (vbat_low_counter) goto out;
		mz_chg_warn("[mpower][battery] warning: update soc as fuelgauge percent\n");
		vbat_monitor_vbat_low = false;
		power_supply_get_property(batt_psy, POWER_SUPPLY_PROP_CAPACITY, &cap);
	}
	goto out;

reset:
	vbat_low_counter = 0;
out:
	if (vbat_monitor_wq)
		queue_delayed_work(vbat_monitor_wq, &vbat_monitor_delayed_work, msecs_to_jiffies(VBAT_SAMPLE_MS));
}

static int mz_vbat_monitor_probe(struct platform_device *pdev)
{
	/*
	 * A single-threaded workqueue drives the sampler; the delayed work
	 * re-arms itself, probe only creates the queue and seeds sample 1.
	 */
	vbat_monitor_wq = create_singlethread_workqueue("vbat_monitor_wq");
	if (!vbat_monitor_wq) {
		mz_chg_err("Failed to create vbat_monitor_wq\n");
		goto err;
	}

	INIT_DELAYED_WORK(&vbat_monitor_delayed_work,
			  vbat_monitor_delayed_work_cb);
	queue_delayed_work(vbat_monitor_wq, &vbat_monitor_delayed_work,
			   msecs_to_jiffies(VBAT_FIRST_SAMPLE_MS));

	/* the first sample is VBAT_FIRST_SAMPLE_MS away */
	mz_chg_err("probe done\n");
	return 0;

err:
	mz_chg_err("probe failed\n");
	return -ENOMEM;
}

static int mz_vbat_monitor_remove(struct platform_device *pdev)
{
	cancel_delayed_work(&vbat_monitor_delayed_work);
	if (vbat_monitor_wq)
		destroy_workqueue(vbat_monitor_wq);
	return 0;
}

static const struct of_device_id mz_vbat_monitor_match_table[] = {
	{ .compatible = "meizu,vbat_monitor" },
	{ }
};

static struct platform_driver mz_vbat_monitor_driver = {
	.probe = mz_vbat_monitor_probe,
	.remove = mz_vbat_monitor_remove,
	.driver = {
		.name = "mz_vbat_monitor",
		.of_match_table = mz_vbat_monitor_match_table,
	},
};

bool mz_vbat_monitor_get_vbat_low(void)
{
	return vbat_monitor_vbat_low;
}
EXPORT_SYMBOL(mz_vbat_monitor_get_vbat_low);

int __init init_module(void)
{
	return platform_driver_register(&mz_vbat_monitor_driver);
}

void __exit cleanup_module(void)
{
	platform_driver_unregister(&mz_vbat_monitor_driver);
}

/*
 * Source layout note (deliberate, do not "tidy"):
 *  - the three mz_chg_* macros are single physical lines and the psu lookups
 *    are init-declarators so that the eight __LINE__ constants land exactly on
 *    the ROM's values (42/75/78/88/90 in the callback, 111/121/125 in probe);
 *    the ROM embeds "%5d" + __LINE__ in every BATTERY_CHG prefix;
 *  - every mz_chg_warn() emits the message twice, once through printk() and
 *    once through mpower_print() (that is why .rodata.str1.1 holds each text
 *    both with and without the "\0014BATTERY_CHG [...]" prefix);
 *  - __FILE__ is "mz_vbat_monitor.c" (no directory) because Kbuild maps the
 *    source directory away, exactly like the in-tree ROM build.
 *
 * The ROM was built with clang LTO (+lto in .comment), which folds the alias
 * that module_init()/module_exit() create into the aliasee and leaves only
 * `init_module` / `cleanup_module` in .symtab.  This tree is not built with
 * LTO, so module_init(initfn) would emit a second symbol.  Open-code the two
 * non-alias parts of the macro to keep the same symbol set.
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

MODULE_DESCRIPTION("Meizu Battery Monitor Module");
MODULE_AUTHOR("<chenyongjian@meizu.com>");
MODULE_LICENSE("GPL v2");
