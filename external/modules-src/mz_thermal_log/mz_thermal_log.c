// SPDX-License-Identifier: GPL-2.0
/*
 * Meizu periodic thermal log (mz_thermal_log)
 *
 * Reconstruction of the ROM vendor_dlkm module mz_thermal_log.ko
 * (Meizu 21 / M2461 / SM8650 / 6.1.25).  No source was published; every
 * function body, global object, string constant and immediate below is
 * derived from the ROM machine code (see 07-verify/REBUILD-mz_thermal_log.md).
 *
 * The module registers a single platform driver for "qcom,thermal-log",
 * creates the sysfs directory "mz_thermal_log" through meizu_sys.ko and
 * publishes three attributes there:
 *
 *   interval  - sampling period in ms (default 10000, rw)
 *   helper    - one-shot header line + the column help text (ro)
 *   scene     - free-form scene name printed in the log line (rw)
 *
 * A delayed work (tm_work) samples 10 thermal zones, the cpufreq policies
 * 0/2/5/7 and the battery power supply, formats one log line and prints it
 * through pr_info().  An init work (init_work) waits until all 10 thermal
 * zones exist and then registers the per-zone sysfs symlinks.
 *
 * Two GPL exports (get_gpu_freq / get_gpu_freq_max) are function-pointer
 * slots published for the GPU driver; this module only reads them.
 */

#include <linux/module.h>
#include <linux/moduleparam.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/types.h>
#include <linux/err.h>
#include <linux/string.h>
#include <linux/slab.h>
#include <linux/jiffies.h>
#include <linux/timer.h>
#include <linux/workqueue.h>
#include <linux/kobject.h>
#include <linux/sysfs.h>
#include <linux/platform_device.h>
#include <linux/of.h>
#include <linux/of_device.h>
#include <linux/thermal.h>
#include <linux/cpufreq.h>
#include <linux/power_supply.h>
#include <linux/rtc.h>
#include <linux/time.h>
#include <linux/timekeeping.h>
#include <linux/math.h>

#define MZ_TAG	"mz_thermal_log"

/* boot_mode.ko interface: the ROM enum is anonymous (vendor BOOT_MODE_NOMAL
 * typo kept verbatim), get_boot_mode() returns int. */
enum {
	BOOT_MODE_NONE = 0,
	BOOT_MODE_NOMAL,
	BOOT_MODE_RECOVERY,
	BOOT_MODE_CHARGE,
	BOOT_MODE_FFBM,
	BOOT_MODE_ALARM,
};

extern int get_boot_mode(void);

/* mzprobe.ko / procs_load.ko / meizu_sys.ko interfaces */
extern unsigned long mzprobe_lookup_function(const char *name);
extern int print_cpu_usage(void);
extern struct kobject *meizu_sysfslink_get_kobj(const char *name);
extern int meizu_sysfslink_register_name(struct device *dev, char *name);
extern int meizu_sysfslink_remove_name(char *name);

/* ROM BTF type mz_battery_property_id: the third power_supply property used
 * below is the 308 (0x134) enumerator. */
enum mz_battery_property_id {
	MZ_BATT_PROP_MIN = 305,
	MZ_BATT_CMD_DISCHARGING = 305,
	MZ_BATT_WIRED_LEVEL = 306,
	MZ_BATT_MAX_FCC = 307,
	MZ_BATT_THERMAL_FCC = 308,
	MZ_BATT_DISCHARGE_CUR = 309,
	MZ_BATT_PROP_MAX = 310,
};

/* ROM BTF struct mz_thermal_log, size 640 (0x280); every offset below is
 * the ROM's (BTF member bit offsets + the probe devm_kzalloc immediate). */
struct mz_thermal_log {
	struct kobject *kobj;			/* 0x000 */
	struct kobj_attribute attr;		/* 0x008 interval */
	struct kobj_attribute helper_attr;	/* 0x028 helper */
	struct kobj_attribute scene_attr;	/* 0x048 scene */
	struct delayed_work tm_work;		/* 0x068 */
	struct delayed_work init_work;		/* 0x0f0 */
	unsigned int interval;			/* 0x178 */
	unsigned int interval_help;		/* 0x17c */
	char scene[32];				/* 0x180 */
	struct timespec64 tv;			/* 0x1a0 */
	struct timespec64 tv_android;		/* 0x1b0 */
	struct rtc_time tm;			/* 0x1c0 */
	struct rtc_time tm_android;		/* 0x1e4 */
	int temp[16];				/* 0x208 */
	unsigned int freq[4];			/* 0x248 */
	unsigned int freq_max[4];		/* 0x258 */
	int bat_curr;				/* 0x268 */
	int bat_vol;				/* 0x26c */
	int uclamp_min;				/* 0x270 */
	int uclamp_max;				/* 0x274 */
	unsigned int chg_lmt;			/* 0x278 */
};

/* .bss+0x00 / .bss+0x08; GLOBAL, EXPORT_SYMBOL_GPL.  Set by the GPU driver. */
unsigned int (*get_gpu_freq)(void);
unsigned int (*get_gpu_freq_max)(void);
EXPORT_SYMBOL_GPL(get_gpu_freq);
EXPORT_SYMBOL_GPL(get_gpu_freq_max);

/* .bss+0x10 / 56 B: 'tps_timer' (timer_list) */
static struct timer_list tps_timer;

/* .bss+0x48 / 8 B: 'g_sched_uclamp_get' */
static void (*g_sched_uclamp_get)(unsigned int *min, unsigned int *max);

/* .data+0x00 / 4 B = 1 */
unsigned int cpu_usage_debug = 1;
module_param(cpu_usage_debug, uint, 0644);

static int mz_thermal_log_probe(struct platform_device *pdev);
static int mz_thermal_log_remove(struct platform_device *pdev);
static int mz_thermal_log_suspend(struct platform_device *pdev,
				  pm_message_t state);
static int mz_thermal_log_resume(struct platform_device *pdev);

/* .rodata+0x10 / 400 B: two of_device_id, compatible "qcom,thermal-log" */
static const struct of_device_id tm_log_of_match_table[] = {
	{ .compatible = "qcom,thermal-log" },
	{ },
};

/* ROM BTF type tz_type_map: 24 B, used for the .rodata+0x1a0 table below. */
struct tz_type_map {
	char *title;
	char *alias;
	char *tz_type;
};

/* .rodata+0x1a0 / 240 B: {title, sysfs node, thermal zone} triples */
static const struct tz_type_map map[] = {
	{ "cpuT",  "cpu_temp",  "cpuss-2" },
	{ "gpuT",  "gpu_temp",  "gpuss-2" },
	{ "pcbT",  "pcb_temp",  "skin-msm-therm" },
	{ "wlanT", "wlantemp",  "wlan-therm" },
	{ "paT",   "patemp",    "pa-therm-1" },
	{ "batT",  "battemp",   "battery" },
	{ "xoT",   "xo_temp",   "xo-therm" },
	{ "fronT", "frontemp",  "virt-front-therm" },
	{ "backT", "backtemp",  "virt-back-therm" },
	{ "framT", "framtemp",  "virt-frame-therm" },
};

/* .rodata+0x290 / 128 B: char[8][16] */
static const char freq_type[8][16] = {
	"p0-cur", "p2-cur", "p5-cur", "p7-cur",
	"p0-max", "p2-max", "p5-max", "p7-max",
};

/* .data+0x08 / 248 B */
static struct platform_driver mz_thermal_log_driver = {
	.probe = mz_thermal_log_probe,
	.remove = mz_thermal_log_remove,
	.suspend = mz_thermal_log_suspend,
	.resume = mz_thermal_log_resume,
	.driver = {
		.name = "thermal-log",
		.owner = THIS_MODULE,
		.of_match_table = tm_log_of_match_table,
	},
};

static ssize_t mz_thermal_log_interval_show(struct kobject *kobj,
					    struct kobj_attribute *attr,
					    char *buf)
{
	struct mz_thermal_log *tm_log =
		container_of(attr, struct mz_thermal_log, attr);

	return sprintf(buf, "%d\n", tm_log->interval);
}

static ssize_t mz_thermal_log_interval_store(struct kobject *kobj,
					     struct kobj_attribute *attr,
					     const char *buf, size_t count)
{
	struct mz_thermal_log *tm_log =
		container_of(attr, struct mz_thermal_log, attr);

	if (kstrtouint(buf, 10, &tm_log->interval))
		return -EINVAL;

	return count;
}

static ssize_t mz_thermal_log_scene_show(struct kobject *kobj,
					 struct kobj_attribute *attr, char *buf)
{
	struct mz_thermal_log *tm_log =
		container_of(attr, struct mz_thermal_log, scene_attr);

	return sprintf(buf, "%s\n", tm_log->scene);
}

static ssize_t mz_thermal_log_scene_store(struct kobject *kobj,
					  struct kobj_attribute *attr,
					  const char *buf, size_t count)
{
	struct mz_thermal_log *tm_log =
		container_of(attr, struct mz_thermal_log, scene_attr);

	snprintf(tm_log->scene, count, "%s", buf);
	cancel_delayed_work(&tm_log->tm_work);
	queue_delayed_work(system_wq, &tm_log->tm_work, 0);

	return count;
}

static void tm_print_helper(struct mz_thermal_log *tm_log, char *buf);

static ssize_t mz_thermal_log_helper_show(struct kobject *kobj,
					  struct kobj_attribute *attr,
					  char *buf)
{
	struct mz_thermal_log *tm_log =
		container_of(attr, struct mz_thermal_log, helper_attr);

	tm_print_helper(tm_log, buf);

	strcat(buf, "==Thermal log help==\n");
	strcat(buf, "scene  :  The thermal scene\n");
	strcat(buf, "cpuT  :   cpu temprature.\n");
	strcat(buf, "gpuT  :   gpu temprature.\n");
	strcat(buf, "pcbT  :   pcb temprature.\n");
	strcat(buf, "xoT   :   external oscillator temprature.\n");
	strcat(buf, "fronT :   front shell temprature.\n");
	strcat(buf, "backT :   back shell temprature.\n");
	strcat(buf, "frameT:   frame shell temprature.\n");
	strcat(buf, "p0-cur:   policy 0 cur freqency.\n");
	strcat(buf, "p2-cur:   policy 2 cur freqency.\n");
	strcat(buf, "p5-cur:   policy 5 cur freqency.\n");
	strcat(buf, "p7-cur:   policy 7 curfreqency.\n");
	strcat(buf, "p0-max:   policy 0 max freqency.\n");
	strcat(buf, "p2-max:   policy 2 max freqency.\n");
	strcat(buf, "p5-max:   policy 5 max freqency.\n");
	strcat(buf, "p7-max:   policy 7 max freqency.\n");
	strcat(buf, "gpuF  :   gpu cur frequency.\n");
	strcat(buf, "gpuM  :   gpu max frequencye.\n");
	strcat(buf, "batI  :   battery current.\n");
	strcat(buf, "batV  :   battery voitage.\n");
	strcat(buf, "chg_lmt:  charger current limit.\n");
	strcat(buf, "umax  :   sched uclamp max.\n");

	return strlen(buf);
}

/* Prints the column header of one log line into buf and emits it. */
static void tm_print_helper(struct mz_thermal_log *tm_log, char *buf)
{
	sprintf(buf, "%d-%02d-%02d %02d:%02d:%02d, ",
		tm_log->tm_android.tm_year + 1900,
		tm_log->tm_android.tm_mon + 1,
		tm_log->tm_android.tm_mday,
		tm_log->tm_android.tm_hour,
		tm_log->tm_android.tm_min,
		tm_log->tm_android.tm_sec);
	sprintf(buf + strlen(buf), "%32s,", "scene");
	sprintf(buf + strlen(buf), "%8s,", "cpuT");
	sprintf(buf + strlen(buf), "%8s,", "gpuT");
	sprintf(buf + strlen(buf), "%8s,", "pcbT");
	sprintf(buf + strlen(buf), "%8s,", "wlanT");
	sprintf(buf + strlen(buf), "%8s,", "paT");
	sprintf(buf + strlen(buf), "%8s,", "batT");
	sprintf(buf + strlen(buf), "%8s,", "xoT");
	sprintf(buf + strlen(buf), "%8s,", "fronT");
	sprintf(buf + strlen(buf), "%8s,", "backT");
	sprintf(buf + strlen(buf), "%8s,", "framT");
	sprintf(buf + strlen(buf), "%8s,", freq_type[0]);
	sprintf(buf + strlen(buf), "%8s,", freq_type[1]);
	sprintf(buf + strlen(buf), "%8s,", freq_type[2]);
	sprintf(buf + strlen(buf), "%8s,", freq_type[3]);
	sprintf(buf + strlen(buf), "%8s,", freq_type[4]);
	sprintf(buf + strlen(buf), "%8s,", freq_type[5]);
	sprintf(buf + strlen(buf), "%8s,", freq_type[6]);
	sprintf(buf + strlen(buf), "%8s,", freq_type[7]);
	sprintf(buf + strlen(buf), "%8s,", "gpuF");
	sprintf(buf + strlen(buf), "%8s,", "gpuM");
	sprintf(buf + strlen(buf), "%8s,", "batI");
	sprintf(buf + strlen(buf), "%8s,", "batV");
	sprintf(buf + strlen(buf), "%8s,", "chg_lmt");
	sprintf(buf + strlen(buf), "%8s\n", "umax");

	pr_info("[%s] %s", MZ_TAG, buf);
}

/* .text+0x9e0 / 2548 B */
static void tm_delayed_work_func(struct work_struct *work)
{
	struct mz_thermal_log *tm_log =
		container_of(work, struct mz_thermal_log, tm_work.work);
	static const unsigned int cpus[] = { 0, 2, 5, 7 };
	char buf[512] = { 0 };
	char buf2[512] = { 0 };
	struct thermal_zone_device *tz;
	struct cpufreq_policy *policy;
	struct power_supply *psy;
	int i;

	ktime_get_real_ts64(&tm_log->tv);
	tm_log->tv_android = tm_log->tv;
	rtc_time64_to_tm(tm_log->tv.tv_sec, &tm_log->tm);
	tm_log->tv_android.tv_sec -= sys_tz.tz_minuteswest * 60;
	rtc_time64_to_tm(tm_log->tv_android.tv_sec, &tm_log->tm_android);

	for (i = 0; i < 10; i++) {
		tz = thermal_zone_get_zone_by_name(map[i].tz_type);
		if (IS_ERR(tz)) {
			pr_err("[%s] Unable to get thermal zone %s\n",
			       MZ_TAG, map[i].tz_type);
			tm_log->temp[i] = -1;
			continue;
		}

		if (thermal_zone_get_temp(tz, &tm_log->temp[i]))
			tm_log->temp[i] = -1;
	}

	for (i = 0; i < 4; i++) {
		policy = cpufreq_cpu_get(cpus[i]);
		if (!policy) {
			tm_log->freq[i] = -1;
			tm_log->freq_max[i] = -1;
			continue;
		}

		tm_log->freq[i] = policy->cur;
		tm_log->freq_max[i] = policy->max;
		cpufreq_cpu_put(policy);
	}

	{
		union power_supply_propval val = { 0 };

		psy = power_supply_get_by_name("battery");
		if (!psy) {
			pr_err("[%s] [mz-timestamp] get battery psy err!\n",
			       MZ_TAG);
		} else {
			if (power_supply_get_property(
				    psy, POWER_SUPPLY_PROP_CURRENT_NOW, &val)) {
				pr_err("[%s] [mz-timestamp] get battery current err!\n",
				       MZ_TAG);
				val.intval = -1;
			}
			tm_log->bat_curr = val.intval;

			if (power_supply_get_property(
				    psy, POWER_SUPPLY_PROP_VOLTAGE_NOW, &val)) {
				pr_err("[%s] [mz-timestamp] get battery voltage err!\n",
				       MZ_TAG);
				val.intval = -1;
			}
			tm_log->bat_vol = val.intval;

			if (power_supply_get_property(
				    psy,
				    (enum power_supply_property)MZ_BATT_THERMAL_FCC,
				    &val)) {
				pr_err("[%s] [mz-timestamp] get chg_lmt err!\n", MZ_TAG);
				val.intval = -1;
			}
			tm_log->chg_lmt = val.intval;
		}
	}

	if (g_sched_uclamp_get)
		g_sched_uclamp_get((unsigned int *)&tm_log->uclamp_min,
				   (unsigned int *)&tm_log->uclamp_max);

	sprintf(buf, "%d-%02d-%02d %02d:%02d:%02d, ",
		tm_log->tm_android.tm_year + 1900,
		tm_log->tm_android.tm_mon + 1,
		tm_log->tm_android.tm_mday,
		tm_log->tm_android.tm_hour,
		tm_log->tm_android.tm_min,
		tm_log->tm_android.tm_sec);
	sprintf(buf + strlen(buf), "%32s, ", tm_log->scene);
	for (i = 0; i < 10; i++)
		sprintf(buf + strlen(buf), "%8d,", tm_log->temp[i]);
	sprintf(buf + strlen(buf), "%8d,",
		get_gpu_freq ? get_gpu_freq() : -1);
	sprintf(buf + strlen(buf), "%8d,",
		get_gpu_freq_max ? get_gpu_freq_max() : -1);
	for (i = 0; i < 4; i++)
		sprintf(buf + strlen(buf), "%8d,", tm_log->freq[i] / 1000);
	for (i = 0; i < 4; i++)
		sprintf(buf + strlen(buf), "%8d,", tm_log->freq_max[i] / 1000);
	sprintf(buf + strlen(buf), "%8d,", tm_log->bat_curr / 1000);
	sprintf(buf + strlen(buf), "%8d,", tm_log->bat_vol / 1000);
	sprintf(buf + strlen(buf), "%8d,", tm_log->chg_lmt);
	sprintf(buf + strlen(buf), "%8d\n", tm_log->uclamp_max);

	pr_info("[%s] %s", MZ_TAG, buf);

	tm_log->interval_help += tm_log->interval;
	if (tm_log->interval_help >= 300000) {
		tm_print_helper(tm_log, buf2);
		tm_log->interval_help = 0;
	}

	queue_delayed_work(system_wq, &tm_log->tm_work,
			   msecs_to_jiffies(tm_log->interval));
}

/* .text+0x13d8 / 504 B */
static void tm_init_work_func(struct work_struct *work)
{
	struct mz_thermal_log *tm_log =
		container_of(work, struct mz_thermal_log, init_work.work);
	struct thermal_zone_device *tz;
	int i;

	for (i = 0; i < 10; i++) {
		if (IS_ERR_OR_NULL(thermal_zone_get_zone_by_name(map[i].tz_type)))
			goto requeue;
	}

	for (i = 0; i < 10; i++) {
		tz = thermal_zone_get_zone_by_name(map[i].tz_type);
		if (IS_ERR_OR_NULL(tz))
			continue;

		if (meizu_sysfslink_register_name(&tz->device,
						  map[i].alias))
			pr_err("[%s] create node %s fail\n",
			       MZ_TAG, map[i].alias);
	}

	g_sched_uclamp_get =
		(void (*)(unsigned int *, unsigned int *))
		mzprobe_lookup_function("sysctl_sched_uclamp_get");
	if (!g_sched_uclamp_get)
		pr_err("[%s] %s g_sched_uclamp_get is NULL!",
		       MZ_TAG, __func__);

	queue_delayed_work(system_wq, &tm_log->tm_work, 0);
	return;

requeue:
	queue_delayed_work(system_wq, &tm_log->init_work, HZ);
}

/* .text+0x15d4 / 116 B */
static void cpu_usage_func(struct timer_list *timer)
{
	if (print_cpu_usage())
		pr_err("[%s] Print top5 cpu usage fail!\n", MZ_TAG);

	if (cpu_usage_debug == 1) {
		tps_timer.expires = jiffies + 20 * HZ;
		add_timer(&tps_timer);
	}
}

/* .text+0x004 / 504 B */
static int mz_thermal_log_probe(struct platform_device *pdev)
{
	struct mz_thermal_log *tm_log;
	int ret;

	tm_log = devm_kzalloc(&pdev->dev, sizeof(*tm_log), GFP_KERNEL);
	if (!tm_log) {
		pr_err("[%s] alloc thermal log mem failed\n", MZ_TAG);
		return -ENOMEM;
	}
	dev_set_drvdata(&pdev->dev, tm_log);

	tm_log->kobj = meizu_sysfslink_get_kobj(MZ_TAG);

	tm_log->attr.attr.name = "interval";
	tm_log->attr.attr.mode = 0644;
	tm_log->attr.show = mz_thermal_log_interval_show;
	tm_log->attr.store = mz_thermal_log_interval_store;
	ret = sysfs_create_file_ns(tm_log->kobj, &tm_log->attr.attr, NULL);
	if (ret)
		return ret;

	tm_log->helper_attr.attr.name = "helper";
	tm_log->helper_attr.attr.mode = 0444;
	tm_log->helper_attr.show = mz_thermal_log_helper_show;
	tm_log->helper_attr.store = NULL;
	ret = sysfs_create_file_ns(tm_log->kobj, &tm_log->helper_attr.attr,
				   NULL);
	if (ret)
		return ret;

	tm_log->scene_attr.attr.name = "scene";
	tm_log->scene_attr.attr.mode = 0644;
	tm_log->scene_attr.show = mz_thermal_log_scene_show;
	tm_log->scene_attr.store = mz_thermal_log_scene_store;
	ret = sysfs_create_file_ns(tm_log->kobj, &tm_log->scene_attr.attr,
				   NULL);
	if (ret)
		return ret;

	tm_log->interval = 10000;
	INIT_DELAYED_WORK(&tm_log->tm_work, tm_delayed_work_func);
	INIT_DELAYED_WORK(&tm_log->init_work, tm_init_work_func);
	queue_delayed_work(system_wq, &tm_log->init_work, HZ);

	tps_timer.expires = jiffies + 120 * HZ;
	timer_setup(&tps_timer, cpu_usage_func, 0);
	add_timer(&tps_timer);

	return 0;
}

/* .text+0x200 / 580 B */
static int mz_thermal_log_remove(struct platform_device *pdev)
{
	struct mz_thermal_log *tm_log = dev_get_drvdata(&pdev->dev);

	cancel_delayed_work_sync(&tm_log->tm_work);
	cancel_delayed_work(&tm_log->init_work);
	sysfs_remove_file_ns(tm_log->kobj, &tm_log->attr.attr, NULL);
	sysfs_remove_file_ns(tm_log->kobj, &tm_log->helper_attr.attr, NULL);
	meizu_sysfslink_remove_name(MZ_TAG);

	if (meizu_sysfslink_remove_name("cpu_temp"))
		pr_err("[%s] Remove node %s fail\n", MZ_TAG, "cpu_temp");
	if (meizu_sysfslink_remove_name("gpu_temp"))
		pr_err("[%s] Remove node %s fail\n", MZ_TAG, "gpu_temp");
	if (meizu_sysfslink_remove_name("pcb_temp"))
		pr_err("[%s] Remove node %s fail\n", MZ_TAG, "pcb_temp");
	if (meizu_sysfslink_remove_name("wlantemp"))
		pr_err("[%s] Remove node %s fail\n", MZ_TAG, "wlantemp");
	if (meizu_sysfslink_remove_name("patemp"))
		pr_err("[%s] Remove node %s fail\n", MZ_TAG, "patemp");
	if (meizu_sysfslink_remove_name("battemp"))
		pr_err("[%s] Remove node %s fail\n", MZ_TAG, "battemp");
	if (meizu_sysfslink_remove_name("xo_temp"))
		pr_err("[%s] Remove node %s fail\n", MZ_TAG, "xo_temp");
	if (meizu_sysfslink_remove_name("frontemp"))
		pr_err("[%s] Remove node %s fail\n", MZ_TAG, "frontemp");
	if (meizu_sysfslink_remove_name("backtemp"))
		pr_err("[%s] Remove node %s fail\n", MZ_TAG, "backtemp");
	if (meizu_sysfslink_remove_name("framtemp"))
		pr_err("[%s] Remove node %s fail\n", MZ_TAG, "framtemp");

	return 0;
}

/* .text+0x448 / 40 B */
static int mz_thermal_log_suspend(struct platform_device *pdev,
				  pm_message_t state)
{
	struct mz_thermal_log *tm_log = dev_get_drvdata(&pdev->dev);

	cancel_delayed_work_sync(&tm_log->tm_work);

	return 0;
}

/* .text+0x474 / 72 B */
static int mz_thermal_log_resume(struct platform_device *pdev)
{
	struct mz_thermal_log *tm_log = dev_get_drvdata(&pdev->dev);
	unsigned long delay = msecs_to_jiffies(tm_log->interval);

	queue_delayed_work(system_wq, &tm_log->tm_work, delay);

	return 0;
}

static int __init mz_thermal_log_init(void)
{
	if (get_boot_mode() == BOOT_MODE_RECOVERY) {
		pr_err("[%s] %s: boot mode isn't NORMAL.\n", MZ_TAG, __func__);
		return 0;
	}

	return platform_driver_register(&mz_thermal_log_driver);
}

static void __exit mz_thermal_log_exit(void)
{
	platform_driver_unregister(&mz_thermal_log_driver);
}

module_init(mz_thermal_log_init);
module_exit(mz_thermal_log_exit);

MODULE_DESCRIPTION("Meizu Periodic thermal info print");
MODULE_AUTHOR("bsp@meizu");
MODULE_LICENSE("Dual BSD/GPL");
