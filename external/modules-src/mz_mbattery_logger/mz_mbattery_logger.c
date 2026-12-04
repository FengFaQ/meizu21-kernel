// SPDX-License-Identifier: GPL-2.0
/* mz_mbattery_logger - Meizu battery/charger logger (reconstructed from ROM). */
#include <linux/alarmtimer.h>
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

/* Provided by mpower_logger.ko (vendor export CRC 0xa441477e). */
extern void mpower_print(const char *fmt, ...);

#include "mz_mbattery_logger.h"

#define mz_chg_log(level, fmt, args...) printk(level "BATTERY_CHG [" __FILE__ " %5d] %s: " fmt, __LINE__, __func__, ##args)
#define mz_chg_err(fmt, args...) mz_chg_log(KERN_ERR, fmt, ##args)
#define mz_chg_warn(fmt, args...) do { mz_chg_log(KERN_WARNING, fmt, ##args); mpower_print(fmt, ##args); } while (0)

/* which batch of properties the sampler walks (ROM BTF enum logger_type) */
enum logger_type {
	FUEL_GAGE,
	WIRED_CHG,
	WLS_CHG
};

/* fuel gauge property table slots (ROM BTF anonymous enum) */
enum {
	BATT_PROP_CAPACITY,
	BATT_PROP_STATUS,
	BATT_PROP_HEALTH,
	BATT_PROP_CURRENT_NOW,
	BATT_PROP_VOLTAGE_NOW,
	BATT_PROP_TEMP,
	BATT_PROP_CHARGE_FULL,
	BATT_PROP_CHARGE_COUNTER,
	BATT_PROP_CYCLE_COUNT,
	BATT_PROP_TTF,
	BATT_PROP_TTE,
	BATT_PROP_LPD_EN,
	BATT_PROP_LPD_STA
};

/* wired charger property table slots (ROM BTF anonymous enum) */
enum {
	WIRED_CHG_PROP_ONLINE,
	WIRED_CHG_PROP_TYPE,
	WIRED_CHG_PROP_CURRENT_NOW,
	WIRED_CHG_PROP_VOLTAGE_NOW,
	WIRED_CHG_PROP_TEMP,
	WIRED_CHG_PROP_ICL,
	WIRED_CHG_PROP_CHG_LEVEL
};

/* vendor-specific power supply properties (not in the GKI enum) */
#define MZ_PROP_USB_REAL_TYPE	286
#define MZ_PROP_LPD_EN		287
#define MZ_PROP_LPD_STA		288
#define MZ_PROP_WIRED_LEVEL	306

/* ROM BTF struct logger_element */
struct logger_element {
	const char *psy_name;
	int prop;
	int prop_val;
};

/* status / health / real-type indices are clamped with a single unsigned
 * compare in the ROM (`cmp wN,#N; csel wN,wN,wzr,lo`), so the vendor source
 * folded an out-of-range index back to 0 right at the array subscript. */
static __always_inline int logger_text_index(int index, int count)
{
	return (unsigned int)index < (unsigned int)count ? index : 0;
}

static const char *const battery_status_text[] = {
	"Unknown",
	"Charging",
	"Discharging",
	"Not charging",
	"Full",
};

static const char *const battery_health_text[] = {
	"Unknown",
	"Good",
	"Overheat",
	"Dead",
	"Over voltage",
	"Unspecified failure",
	"Cold",
	"Watchdog timer expire",
	"Safety timer expire",
	"Over current",
	"Calibration required",
	"Warm",
	"Cool",
	"Hot",
};

static const char *const partner_type_text[] = {
	"NONE",
	"UNKNOWN",
	"SDP",
	"OCP",
	"CDP",
	"DCP",
	"FLOAT",
	"DEFAULT",
	"RP_MEDIUM_1P5A",
	"RP_HIGH_3A",
	"DEBUG_ACCESS",
	"QC_2P0",
	"QC_3P0",
	"QC_3P5",
	"UFCS",
	"PD",
	"PPS",
	"POWERCABLE",
	"UNORIENTED_DEBUG_ACCESS",
	"AUDIO_ACCESS",
	"WLS_REV",
	"BPP",
	"EPP",
	"MZ_EPP",
	"PDDE",
	"INVALID",
};

struct logger_element fuel_gage_list[] = {
	{ "battery", POWER_SUPPLY_PROP_CAPACITY },
	{ "battery", POWER_SUPPLY_PROP_STATUS },
	{ "battery", POWER_SUPPLY_PROP_HEALTH },
	{ "battery", POWER_SUPPLY_PROP_CURRENT_NOW },
	{ "battery", POWER_SUPPLY_PROP_VOLTAGE_NOW },
	{ "battery", POWER_SUPPLY_PROP_TEMP },
	{ "battery", POWER_SUPPLY_PROP_CHARGE_FULL },
	{ "battery", POWER_SUPPLY_PROP_CHARGE_COUNTER },
	{ "battery", POWER_SUPPLY_PROP_CYCLE_COUNT },
	{ "battery", POWER_SUPPLY_PROP_TIME_TO_FULL_AVG },
	{ "battery", POWER_SUPPLY_PROP_TIME_TO_EMPTY_AVG },
	{ "battery", MZ_PROP_LPD_EN },
	{ "usb",     MZ_PROP_LPD_STA },
};

struct logger_element wired_charging_list[] = {
	{ "usb", POWER_SUPPLY_PROP_ONLINE },
	{ "usb", MZ_PROP_USB_REAL_TYPE },
	{ "usb", POWER_SUPPLY_PROP_CURRENT_NOW },
	{ "usb", POWER_SUPPLY_PROP_VOLTAGE_NOW },
	{ "usb", POWER_SUPPLY_PROP_TEMP },
	{ "usb", POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT },
	{ "usb", MZ_PROP_WIRED_LEVEL },
};

static struct workqueue_struct *mbattery_logger_wq;
static struct delayed_work mbattery_logger_delayed_work;
static struct alarm mbattery_logger_alarm;
static u8 probe_done;

void mz_mbattery_logger_update_plug_in_status(enum mbattery_plug_in_type type,
					      int plug_in)
{
	static bool plug_in_status[PLUG_TYPE_MAX];
	bool plugged = !!plug_in;

	if (plug_in_status[type] == plugged)
		return;

	plug_in_status[type] = plugged;

#line 252 "mz_mbattery_logger.c"
	mz_chg_warn("[mpower][charger] usb_in = %d, wls_in = %d\n", plug_in_status[USB_IN], plug_in_status[WLS_IN]);

	if (probe_done != 1)
		return;

	alarm_cancel(&mbattery_logger_alarm);
	mbattery_logger_alarm.type = ALARM_BOOTTIME;
	alarm_start_relative(&mbattery_logger_alarm, 5 * NSEC_PER_SEC);
}
EXPORT_SYMBOL(mz_mbattery_logger_update_plug_in_status);

static void mbattery_logger_delayed_work_cb(struct work_struct *work);
static enum alarmtimer_restart mbattery_logger_alarm_cb(struct alarm *alarm,
							ktime_t now);

static int mz_mbattery_logger_probe(struct platform_device *pdev)
{
	mbattery_logger_wq = create_singlethread_workqueue("mbattery_logger_wq");
	if (!mbattery_logger_wq) {
#line 288 "mz_mbattery_logger.c"
		mz_chg_err("Failed to create mbattery_logger_wq\n");
	} else {
		INIT_DELAYED_WORK(&mbattery_logger_delayed_work,
				  mbattery_logger_delayed_work_cb);
		/* 60 s for the first sample, 40 s afterwards (HZ=250) */
		queue_delayed_work(mbattery_logger_wq,
				   &mbattery_logger_delayed_work,
				   msecs_to_jiffies(60000));
		alarm_init(&mbattery_logger_alarm, ALARM_BOOTTIME,
			   mbattery_logger_alarm_cb);
	}

	probe_done = 1;
#line 298 "mz_mbattery_logger.c"
	mz_chg_err("probe done\n");
	return 0;
}

static int mz_mbattery_logger_remove(struct platform_device *pdev)
{
	if (mbattery_logger_wq)
		destroy_workqueue(mbattery_logger_wq);
	return 0;
}

static __always_inline void mbattery_logger_update_prop(enum logger_type type)
{
	int i;

	if (type == FUEL_GAGE) {
		for (i = 0; i < ARRAY_SIZE(fuel_gage_list); i++) {
			struct logger_element *elem = &fuel_gage_list[i];
			union power_supply_propval val = { 0 };
			struct power_supply *psy;

			psy = power_supply_get_by_name(elem->psy_name);
			if (!psy) {
#line 140 "mz_mbattery_logger.c"
				mz_chg_err("Failed to get %s psy\n", elem->psy_name);
				continue;
			}
			power_supply_get_property(psy, elem->prop, &val);
			elem->prop_val = val.intval;
		}
		return;
	}

	/* The ROM has this seven-entry walk fully unrolled (an LTO-build
	 * artifact); ask for the same shape explicitly. */
#pragma clang loop unroll(full)
	for (i = 0; i < ARRAY_SIZE(wired_charging_list); i++) {
		struct logger_element *elem = &wired_charging_list[i];
		union power_supply_propval val = { 0 };
		struct power_supply *psy;

		psy = power_supply_get_by_name(elem->psy_name);
		if (!psy) {
#line 140 "mz_mbattery_logger.c"
			mz_chg_err("Failed to get %s psy\n", elem->psy_name);
			continue;
		}
		power_supply_get_property(psy, elem->prop, &val);
		elem->prop_val = val.intval;
	}
}

static void mbattery_logger_delayed_work_cb(struct work_struct *work)
{
	mbattery_logger_update_prop(FUEL_GAGE);

#line 201 "mz_mbattery_logger.c"
	mz_chg_warn("[mpower][fuelgauge] <ui_soc=%d><status=%s><health=%s><ibat=%d><vbat=%d><tbat=%d><learned_cap=%d><remaining_cap=%d><cycle=%d><TTF=%d><TTE=%d><lpd_en=%d><lpd_sta=%d>\n", fuel_gage_list[BATT_PROP_CAPACITY].prop_val, battery_status_text[logger_text_index(fuel_gage_list[BATT_PROP_STATUS].prop_val, ARRAY_SIZE(battery_status_text))], battery_health_text[logger_text_index(fuel_gage_list[BATT_PROP_HEALTH].prop_val, ARRAY_SIZE(battery_health_text))], fuel_gage_list[BATT_PROP_CURRENT_NOW].prop_val, fuel_gage_list[BATT_PROP_VOLTAGE_NOW].prop_val, fuel_gage_list[BATT_PROP_TEMP].prop_val / 10, fuel_gage_list[BATT_PROP_CHARGE_FULL].prop_val, fuel_gage_list[BATT_PROP_CHARGE_COUNTER].prop_val, fuel_gage_list[BATT_PROP_CYCLE_COUNT].prop_val, fuel_gage_list[BATT_PROP_TTF].prop_val, fuel_gage_list[BATT_PROP_TTE].prop_val, fuel_gage_list[BATT_PROP_LPD_EN].prop_val, fuel_gage_list[BATT_PROP_LPD_STA].prop_val);

	mbattery_logger_update_prop(WIRED_CHG);

	if (wired_charging_list[WIRED_CHG_PROP_ONLINE].prop_val) {
#line 214 "mz_mbattery_logger.c"
		mz_chg_warn("[mpower][chg_usb] <usb_online=%d><real_type=%s><ibus=%d><vbus=%d><usb_temp=%d><usb_icl=%d><wired_level=%d>\n", wired_charging_list[WIRED_CHG_PROP_ONLINE].prop_val, partner_type_text[logger_text_index(wired_charging_list[WIRED_CHG_PROP_TYPE].prop_val, ARRAY_SIZE(partner_type_text))], wired_charging_list[WIRED_CHG_PROP_CURRENT_NOW].prop_val, wired_charging_list[WIRED_CHG_PROP_VOLTAGE_NOW].prop_val, wired_charging_list[WIRED_CHG_PROP_TEMP].prop_val / 10, wired_charging_list[WIRED_CHG_PROP_ICL].prop_val, wired_charging_list[WIRED_CHG_PROP_CHG_LEVEL].prop_val);
	}

	queue_delayed_work(mbattery_logger_wq, &mbattery_logger_delayed_work,
			   msecs_to_jiffies(40000));

	if (wired_charging_list[WIRED_CHG_PROP_ONLINE].prop_val) {
		mbattery_logger_alarm.type = ALARM_BOOTTIME;
		alarm_start_relative(&mbattery_logger_alarm, 30 * NSEC_PER_SEC);
	}
}

static enum alarmtimer_restart mbattery_logger_alarm_cb(struct alarm *alarm,
							ktime_t now)
{
	cancel_delayed_work(&mbattery_logger_delayed_work);
	queue_delayed_work(mbattery_logger_wq, &mbattery_logger_delayed_work, 0);
	return ALARMTIMER_NORESTART;
}

static const struct of_device_id mz_mbattery_logger_match_table[] = {
	{ .compatible = "meizu,mbattery_logger" },
	{ }
};

static struct platform_driver mz_mbattery_logger_driver = {
	.probe = mz_mbattery_logger_probe,
	.remove = mz_mbattery_logger_remove,
	.driver = {
		.name = "mz_mbattery_logger",
		.of_match_table = mz_mbattery_logger_match_table,
	},
};

int __init init_module(void)
{
	return platform_driver_register(&mz_mbattery_logger_driver);
}

void __exit cleanup_module(void)
{
	platform_driver_unregister(&mz_mbattery_logger_driver);
}

/*
 * The ROM was built with clang LTO (+lto in .comment), which folds the alias
 * module_init()/module_exit() create into the aliasee, leaving only
 * init_module/cleanup_module in .symtab.  This tree is not LTO-built, so
 * open-code the two non-alias parts of the macros to keep the symbol set.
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

MODULE_DESCRIPTION("MEIZU mbattery logger driver");
MODULE_LICENSE("GPL v2");
