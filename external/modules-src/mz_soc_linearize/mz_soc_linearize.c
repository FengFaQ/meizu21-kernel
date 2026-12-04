// SPDX-License-Identifier: GPL-2.0
/* mz_soc_linearize - Meizu SoC linearize (reconstructed from ROM .ko). */
#include <linux/alarmtimer.h>
#include <linux/device.h>
#include <linux/errno.h>
#include <linux/jiffies.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/power_supply.h>
#include <linux/types.h>
#include <linux/workqueue.h>
#include "mz_soc_linearize.h"

/* Provided by mpower_logger.ko (vendor export CRC 0xa441477e). */
extern void mpower_print(const char *fmt, ...);
/* Provided by mz_vbat_monitor.ko (vendor export CRC 0xd8f7c2bf). */
extern bool mz_vbat_monitor_get_vbat_low(void);

/*
 * The ROM embeds "BATTERY_CHG [mz_soc_linearize.c %5d] %s: " with the
 * level byte from KERN_ERR/KERN_WARNING, and every warn goes out twice:
 * once through printk() and once through mpower_print() (that is why the
 * same text exists in .rodata.str1.1 with and without the prefix).
 */
#define mz_chg_log(level, fmt, args...) \
	printk(level "BATTERY_CHG [" __FILE__ " %5d] %s: " fmt, __LINE__, __func__, ##args)
#define mz_chg_err(fmt, args...) mz_chg_log(KERN_ERR, fmt, ##args)
#define mz_chg_warn(fmt, args...) \
	do { \
		mz_chg_log(KERN_WARNING, fmt, ##args); \
		mpower_print(fmt, ##args); \
	} while (0)

#define MZ_CURRENT_NOW			POWER_SUPPLY_PROP_CURRENT_NOW
#define MZ_VOLTAGE_NOW			POWER_SUPPLY_PROP_VOLTAGE_NOW
#define MZ_STATUS			POWER_SUPPLY_PROP_STATUS
#define MZ_ONLINE			POWER_SUPPLY_PROP_ONLINE
#define MZ_USB_PARTNER_TYPE		286
#define MZ_USB_PROP_MAX			289

#define SOC_DELTA_MAX			10
#define UI_SOC_MAX			100
#define LINEARIZE_UI_SOC_TH		90
/*
 * Stock ROM decodes the 100% jump as "lsr #3; cmp #0x4c8", i.e. it is taken
 * only above 9799; 9792..9799 still fall through to the 8300 segment.
 */
#define FAST_SOC_JUMP			9799
#define ALARM_NONE_PLUGGED_SEC		30
#define ALARM_PLUGGED_SEC		5
#define ALARM_STEP_SEC			1

struct mz_soc_linearize {
	bool probe_done;
	bool inited;
	u8 ui_soc;
	u8 target_soc;
	struct mutex linearize_lock;
	struct workqueue_struct *soc_linearize_wq;
	struct delayed_work linearize_entry_delayed_work;
	struct delayed_work linearize_delayed_work;
	struct delayed_work ibat_record_delayed_work;
	bool linearize_running;
	struct alarm linearize_alarm;
	u32 ibat_record[4];
	u32 updating_soc;
};

static struct mz_soc_linearize mz_soc_linearize;

/*
 * soc_lock_time_dec_sec[soc] is the re-arm delay used while nothing is
 * plugged and the UI soc is above LINEARIZE_UI_SOC_TH; the ROM stores it as
 * a 101-entry const table (zeros below 90, 60..300 s above).
 */
static const u32 soc_lock_time_dec_sec[UI_SOC_MAX + 1] = {
	[LINEARIZE_UI_SOC_TH + 0] = 60,
	[LINEARIZE_UI_SOC_TH + 1] = 120,
	[LINEARIZE_UI_SOC_TH + 2] = 180,
	[LINEARIZE_UI_SOC_TH + 3] = 180,
	[LINEARIZE_UI_SOC_TH + 4] = 120,
	[LINEARIZE_UI_SOC_TH + 5] = 240,
	[LINEARIZE_UI_SOC_TH + 6] = 180,
	[LINEARIZE_UI_SOC_TH + 7] = 180,
	[LINEARIZE_UI_SOC_TH + 8] = 240,
	[LINEARIZE_UI_SOC_TH + 9] = 180,
	[LINEARIZE_UI_SOC_TH + 10] = 300,
};

/* USB partner type -> "external adapter present" (12 QC3.0, 15 PD, 16 PPS) */
static const int hv_usb_adpt_table[5];

static int mz_soc_linearize_probe(struct platform_device *pdev);
static int mz_soc_linearize_remove(struct platform_device *pdev);
static enum alarmtimer_restart mz_soc_linearize_alarm_cb(struct alarm *alarm,
							 ktime_t now);
static void linearize_delayed_work_cb(struct work_struct *work);
static void linearize_entry_delayed_work_cb(struct work_struct *work);
static void ibat_record_delayed_work_cb(struct work_struct *work);

u32 mz_battery_mapping(u32 mapping_soc)
{
	u32 ret;

	if (mapping_soc > FAST_SOC_JUMP)
		return 10000;
	if (mapping_soc >= 8300) {
		ret = (mapping_soc - 8300) / 150 * 100 + 9000;
		return ret & 0xfffc;
	}
	if (mapping_soc >= 5300)
		return (mapping_soc - 5300) / 100 * 100 + 6000;
	if (mapping_soc >= 4000)
		return (mapping_soc - 4000) / 65 * 100 + 4000;
	return mapping_soc / 100 * 100;
}
EXPORT_SYMBOL(mz_battery_mapping);

u32 mz_soc_linearize_entry(u32 fg_soc)
{
	if (!mz_soc_linearize.inited || !mz_soc_linearize.probe_done) {
		mz_soc_linearize.target_soc = fg_soc;
		mz_soc_linearize.inited = true;
		mz_soc_linearize.ui_soc = fg_soc;
		return fg_soc;
	}

	mutex_lock(&mz_soc_linearize.linearize_lock);
	mz_soc_linearize.updating_soc = fg_soc;
	if (mz_soc_linearize.soc_linearize_wq) {
		cancel_delayed_work(&mz_soc_linearize.linearize_entry_delayed_work);
		queue_delayed_work(mz_soc_linearize.soc_linearize_wq,
				   &mz_soc_linearize.linearize_entry_delayed_work,
				   msecs_to_jiffies(100));
	}
	mutex_unlock(&mz_soc_linearize.linearize_lock);

	return mz_soc_linearize.ui_soc;
}
EXPORT_SYMBOL(mz_soc_linearize_entry);

/*
 * plug_in_status[] mirrors the two charger inputs; a status edge re-arms the
 * linearize alarm: fast (5 s) while some input is online, slow (30 s, or the
 * soc dependent table) while nothing is plugged.
 */
void mz_soc_linearize_plug_in_status(enum chg_manager_plug_in_type type,
				     int plug_in)
{
	static bool plug_in_status[PLUG_IN_TYPE_MAX];
	bool online = !!plug_in;
	u32 sec;

	if (plug_in_status[type] == online)
		return;
	plug_in_status[type] = online;
	if (!mz_soc_linearize.probe_done)
		return;

	alarm_cancel(&mz_soc_linearize.linearize_alarm);
	if (plug_in_status[USB_PLUG_IN] || plug_in_status[WLS_PLUG_IN]) {
		sec = ALARM_PLUGGED_SEC;
	} else if (mz_soc_linearize.ui_soc > LINEARIZE_UI_SOC_TH - 1) {
		sec = soc_lock_time_dec_sec[mz_soc_linearize.ui_soc];
	} else {
		sec = ALARM_NONE_PLUGGED_SEC;
	}
	mz_soc_linearize.linearize_running = true;
	alarm_start_relative(&mz_soc_linearize.linearize_alarm,
			     (ktime_t)sec * NSEC_PER_SEC);
}
EXPORT_SYMBOL(mz_soc_linearize_plug_in_status);

int hv_usb_adpt(void)
{
	union power_supply_propval prop = { 0 };
	struct power_supply *usb_psy;
	u32 idx;

	usb_psy = power_supply_get_by_name("usb");
	power_supply_get_property(usb_psy, MZ_USB_PARTNER_TYPE, &prop);

	mz_chg_err("hv_usb_adpt =%d\n", prop.intval);

	idx = prop.intval - 12;
	if (idx > 4)
		return 0;
	return hv_usb_adpt_table[idx];
}

static int mz_soc_linearize_probe(struct platform_device *pdev)
{
	mz_soc_linearize.soc_linearize_wq =
		create_singlethread_workqueue("soc_linearize_wq");
	if (!mz_soc_linearize.soc_linearize_wq) {
		mz_chg_err("Failed to create soc_linearize_wq\n");
		goto err;
	}

	alarm_init(&mz_soc_linearize.linearize_alarm, ALARM_BOOTTIME,
		   mz_soc_linearize_alarm_cb);
	mutex_init(&mz_soc_linearize.linearize_lock);
	INIT_DELAYED_WORK(&mz_soc_linearize.linearize_entry_delayed_work,
			  linearize_entry_delayed_work_cb);
	INIT_DELAYED_WORK(&mz_soc_linearize.linearize_delayed_work,
			  linearize_delayed_work_cb);
	INIT_DELAYED_WORK(&mz_soc_linearize.ibat_record_delayed_work,
			  ibat_record_delayed_work_cb);
	queue_delayed_work(mz_soc_linearize.soc_linearize_wq,
			   &mz_soc_linearize.ibat_record_delayed_work,
			   msecs_to_jiffies(60000));

	mz_chg_err("probe done\n");
	mz_soc_linearize.probe_done = true;
	return 0;

err:
	mz_chg_err("probe failed\n");
	return -ENOMEM;
}

static int mz_soc_linearize_remove(struct platform_device *pdev)
{
	alarm_cancel(&mz_soc_linearize.linearize_alarm);
	return 0;
}

static enum alarmtimer_restart mz_soc_linearize_alarm_cb(struct alarm *alarm,
							 ktime_t now)
{
	if (mz_soc_linearize.soc_linearize_wq)
		queue_delayed_work(mz_soc_linearize.soc_linearize_wq,
				   &mz_soc_linearize.linearize_delayed_work,
				   msecs_to_jiffies(100));
	return ALARMTIMER_NORESTART;
}

/* re-arm the linearize alarm with a delay expressed in seconds */
static void mz_soc_linearize_schedule(unsigned int sec)
{
	alarm_cancel(&mz_soc_linearize.linearize_alarm);
	mz_soc_linearize.linearize_running = true;
	alarm_start_relative(&mz_soc_linearize.linearize_alarm,
			     (ktime_t)sec * NSEC_PER_SEC);
}

static void linearize_delayed_work_cb(struct work_struct *work)
{
	struct power_supply *batt_psy = power_supply_get_by_name("battery");
	struct power_supply *usb_psy = power_supply_get_by_name("usb");
	struct power_supply *wls_psy = power_supply_get_by_name("wireless");
	union power_supply_propval ibat = { 0 };
	union power_supply_propval usb_online = { 0 };
	union power_supply_propval wls_online = { 0 };
	union power_supply_propval status = { 0 };
	union power_supply_propval prop = { 0 };
	int ui_soc, target_soc, soc_delta, abs_delta;
	int soc_updated = 0;
	u32 sec;

	if (batt_psy)
		power_supply_get_property(batt_psy, MZ_CURRENT_NOW, &ibat);
	if (usb_psy)
		power_supply_get_property(usb_psy, MZ_ONLINE, &usb_online);
	if (wls_psy)
		power_supply_get_property(wls_psy, MZ_ONLINE, &wls_online);

	ui_soc = mz_soc_linearize.ui_soc;
	target_soc = mz_soc_linearize.target_soc;
	soc_delta = ui_soc - target_soc;
	abs_delta = abs(soc_delta);

	if (soc_delta >= SOC_DELTA_MAX && target_soc == 0) {
		mz_chg_warn("[mpower][fuelgauge] ui_soc = %d, target_soc = %d, delta >= %d, ui_soc = target_soc = %d\n",
			    ui_soc, target_soc, SOC_DELTA_MAX, target_soc);
		mz_soc_linearize.ui_soc = target_soc;
		goto read_prop;
	}
	if (abs_delta >= 2)
		mz_chg_warn("[mpower][fuelgauge] soc linearize ui_soc = %d, target_soc = %d\n",
			    ui_soc, target_soc);

	if (soc_delta >= 1) {
		if (batt_psy)
			power_supply_get_property(batt_psy, MZ_STATUS,
						  &status);
		if (mz_soc_linearize.ibat_record[0] < 0 &&
		    mz_soc_linearize.ibat_record[1] < 0 &&
		    mz_soc_linearize.ibat_record[2] < 0 &&
		    mz_soc_linearize.ibat_record[3] < 0)
			goto dec_ui_soc;
		if (status.intval != POWER_SUPPLY_STATUS_CHARGING)
			goto dec_ui_soc;
		soc_updated = 1;
		goto read_prop;
	}
	if (soc_delta == 0) {
		mz_soc_linearize.ui_soc = target_soc;
		goto read_prop;
	}

	if (wls_online.intval)
		goto inc_ui_soc;
	if (usb_online.intval) {
		if (ibat.intval < 0) {
			if (hv_usb_adpt()) {
				goto inc_ui_soc;
			}
		} else {
			goto inc_ui_soc;
		}
	} else if (ibat.intval < 0) {
		if (hv_usb_adpt())
			goto inc_ui_soc;
	} else {
		goto inc_ui_soc;
	}
	if (batt_psy)
		power_supply_get_property(batt_psy, MZ_STATUS, &status);
	if (status.intval == POWER_SUPPLY_STATUS_FULL)
		goto inc_ui_soc;
	soc_updated = 1;
	goto read_prop;

inc_ui_soc:
	mz_chg_err("[mpower][fuelgauge] updating_soc =%d, ui_soc = %d, target_soc = %d ibat.intval %d usb_online.intval %d wls_online.intval %d ",
		   mz_soc_linearize.updating_soc, ui_soc, target_soc,
		   ibat.intval, usb_online.intval, wls_online.intval);
	mz_soc_linearize.ui_soc = ui_soc + 1;
	soc_updated = 1;
	goto read_prop;

dec_ui_soc:
	mz_chg_err("[mpower][fuelgauge] updating_soc =%d, ui_soc = %d, target_soc = %d soc_delta %d\n",
		   mz_soc_linearize.updating_soc, ui_soc, target_soc,
		   soc_delta);
	mz_soc_linearize.ui_soc = ui_soc - 1;
	soc_updated = 1;
	goto read_prop;

read_prop:
	if (batt_psy)
		power_supply_get_property(batt_psy, MZ_USB_PARTNER_TYPE, &prop);
	if (!soc_updated) {
		mz_soc_linearize.linearize_running = false;
		return;
	}
	if (soc_delta >= 1) {
		if (ui_soc < LINEARIZE_UI_SOC_TH)
			sec = ALARM_NONE_PLUGGED_SEC;
		else
			sec = soc_lock_time_dec_sec[ui_soc];
	} else {
		sec = (soc_delta < 0) ? ALARM_PLUGGED_SEC :
					ALARM_NONE_PLUGGED_SEC;
	}
	mz_soc_linearize_schedule(sec);
}

static void linearize_entry_delayed_work_cb(struct work_struct *work)
{
	struct power_supply *batt_psy = power_supply_get_by_name("battery");
	union power_supply_propval vbat = { 0 };
	u8 target;

	if (batt_psy) {
		power_supply_get_property(batt_psy, MZ_VOLTAGE_NOW, &vbat);
		if (vbat.intval >= 3300000 && !mz_soc_linearize.updating_soc)
			mz_soc_linearize.updating_soc = 1;
	}

	mutex_lock(&mz_soc_linearize.linearize_lock);
	if (mz_vbat_monitor_get_vbat_low())
		mz_soc_linearize.updating_soc = 0;

	target = mz_soc_linearize.updating_soc;
	if (target != mz_soc_linearize.target_soc) {
		mz_soc_linearize.target_soc = target;
		if (!mz_soc_linearize.linearize_running) {
			mz_soc_linearize.linearize_running = true;
			alarm_start_relative(&mz_soc_linearize.linearize_alarm,
					     NSEC_PER_SEC);
		}
	}
	mutex_unlock(&mz_soc_linearize.linearize_lock);
}

static void ibat_record_delayed_work_cb(struct work_struct *work)
{
	struct power_supply *batt_psy = power_supply_get_by_name("battery");
	union power_supply_propval ibat = { 0 };
	int i;

	if (batt_psy)
		power_supply_get_property(batt_psy, MZ_CURRENT_NOW, &ibat);

	for (i = 0; i < 3; i++)
		mz_soc_linearize.ibat_record[i] = mz_soc_linearize.ibat_record[i + 1];
	mz_soc_linearize.ibat_record[3] = ibat.intval;

	if (mz_soc_linearize.soc_linearize_wq)
		queue_delayed_work(mz_soc_linearize.soc_linearize_wq,
				   &mz_soc_linearize.ibat_record_delayed_work,
				   msecs_to_jiffies(10000));
}

static const struct of_device_id mz_soc_linearize_match_table[] = {
	{ .compatible = "meizu,soc_linearize" },
	{ }
};

/* defined after the match table so .rodata placement matches the ROM */
static const int hv_usb_adpt_table[5] = { 1, 0, 0, 1, 1 };

static struct platform_driver mz_soc_linearize_driver = {
	.probe = mz_soc_linearize_probe,
	.remove = mz_soc_linearize_remove,
	.driver = {
		.name = "mz_soc_linearize",
		.of_match_table = mz_soc_linearize_match_table,
	},
};

/*
 * The ROM was built with clang LTO, which folds the module_init()/module_exit()
 * alias away and leaves only init_module/cleanup_module in .symtab.  This tree
 * is not built with LTO, so open-code the two non-alias parts to keep the same
 * symbol set (same trick as mz_vbat_monitor).
 */
int __init init_module(void)
{
	return platform_driver_register(&mz_soc_linearize_driver);
}

void __exit cleanup_module(void)
{
	platform_driver_unregister(&mz_soc_linearize_driver);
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

MODULE_DESCRIPTION("Meizu SoC Linearize Module");
MODULE_AUTHOR("<chenyongjian@meizu.com>");
MODULE_LICENSE("GPL v2");
