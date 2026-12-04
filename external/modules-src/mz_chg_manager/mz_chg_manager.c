// SPDX-License-Identifier: GPL-2.0
/* mz_chg_manager - Meizu charger manager (reconstructed from ROM). */
#include <linux/device.h>
#include <linux/errno.h>
#include <linux/jiffies.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/notifier.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/types.h>
#include <linux/workqueue.h>

#define mz_chg_log(level, fmt, args...) printk(level "BATTERY_CHG [" __FILE__ " %5d] %s: " fmt, __LINE__, __func__, ##args)
#define mz_chg_err(fmt, args...) mz_chg_log(KERN_ERR, fmt, ##args)
#define mz_chg_warn(fmt, args...) mz_chg_log(KERN_WARNING, fmt, ##args)
#define mz_chg_info(fmt, args...) mz_chg_log(KERN_INFO, fmt, ##args)

#include "mz_chg_manager.h"

static BLOCKING_NOTIFIER_HEAD(mpower_notifier_head);

int register_mpower_notifier(struct notifier_block *nb)
{
	return blocking_notifier_chain_register(&mpower_notifier_head, nb);
}
EXPORT_SYMBOL(register_mpower_notifier);

int unregister_mpower_notifier(struct notifier_block *nb)
{
	return blocking_notifier_chain_unregister(&mpower_notifier_head, nb);
}
EXPORT_SYMBOL(unregister_mpower_notifier);

int mz_chg_manager_blocking_notify_plug_sta(enum chg_sta chg_status, void *v)
{
	pr_info("%s\n", __func__);
	return blocking_notifier_call_chain(&mpower_notifier_head, chg_status, v);
}

static struct workqueue_struct *chg_manager_wq;
static bool usb_plug_in __aligned(4);
static bool wls_plug_in __aligned(4);
static struct delayed_work plug_in_status_delayed_work;

void mz_chg_manager_update_plug_in_status(enum chg_manager_plug_in_type type,
					  int plug_in)
{
	static bool plug_in_sta[PLUG_IN_TYPE_MAX];
	bool plugged = !!plug_in;

	if (!chg_manager_wq)
		return;

	if (plug_in_sta[type] == plugged)
		return;

	plug_in_sta[type] = plugged;
#line 101 "mz_chg_manager.c"	/* ROM embeds __LINE__ = 101 here */
	mz_chg_info("usb_plug_in = %d, wls_plug_in = %d\n", plug_in_sta[USB_PLUG_IN], plug_in_sta[WLS_PLUG_IN]);

	if (plug_in_sta[USB_PLUG_IN])
		usb_plug_in = true;
	else if (plug_in_sta[WLS_PLUG_IN])
		wls_plug_in = true;
	else {
		usb_plug_in = false;
		wls_plug_in = false;
	}

	cancel_delayed_work(&plug_in_status_delayed_work);
	queue_delayed_work(chg_manager_wq, &plug_in_status_delayed_work, 0);
}
EXPORT_SYMBOL(mz_chg_manager_update_plug_in_status);

static void plug_in_status_delayed_work_cb(struct work_struct *work)
{
	static int plug_in_sta_record;

	if (wls_plug_in) {
		if (plug_in_sta_record == WLS_CHARGING)
			return;

#line 76 "mz_chg_manager.c"	/* ROM embeds __LINE__ = 76 here */
		mz_chg_warn("notify plug in status = %d\n", WLS_CHARGING);
		mz_chg_manager_blocking_notify_plug_sta(WLS_CHARGING, NULL);
		plug_in_sta_record = WLS_CHARGING;
	} else {
		int plugged = usb_plug_in;

		if (plug_in_sta_record == plugged)
			return;

#line 76 "mz_chg_manager.c"	/* ditto: both warn sites carry __LINE__ = 76 */
		mz_chg_warn("notify plug in status = %d\n", plugged);
		if (plugged) {
			mz_chg_manager_blocking_notify_plug_sta(WIRE_CHARGING, NULL);
			plug_in_sta_record = WIRE_NCHARGING;
		} else {
			if (plug_in_sta_record == WLS_CHARGING)
				mz_chg_manager_blocking_notify_plug_sta(WLS_NCHARGING, NULL);
			else if (plug_in_sta_record == WIRE_NCHARGING)
				mz_chg_manager_blocking_notify_plug_sta(WIRE_NCHARGING, NULL);
			else
#line 87 "mz_chg_manager.c"	/* ROM embeds __LINE__ = 87 here */
				mz_chg_err("plug in status notify error\n");
			plug_in_sta_record = WIRE_CHARGING;
		}
	}
}

static int mz_chg_manager_probe(struct platform_device *pdev)
{
	chg_manager_wq = create_singlethread_workqueue("mz_chg_manager_wq");
	if (!chg_manager_wq) {
#line 289 "mz_chg_manager.c"	/* ROM embeds __LINE__ = 289 here */
		mz_chg_err("Failed to create mbattery_logger_wq\n");
		goto err;
	}

	INIT_DELAYED_WORK(&plug_in_status_delayed_work,
			  plug_in_status_delayed_work_cb);

#line 307 "mz_chg_manager.c"	/* ROM embeds __LINE__ = 307 here */
	mz_chg_err("probe done\n");
	return 0;

err:
#line 311 "mz_chg_manager.c"	/* ROM embeds __LINE__ = 311 here */
	mz_chg_err("probe failed\n");
	return -ENOMEM;
}

static int mz_chg_manager_remove(struct platform_device *pdev)
{
	if (chg_manager_wq)
		destroy_workqueue(chg_manager_wq);
	return 0;
}

static const struct of_device_id mz_chg_manager_match_table[] = {
	{ .compatible = "meizu,chg_manager" },
	{ }
};

static struct platform_driver mz_chg_manager_driver = {
	.probe = mz_chg_manager_probe,
	.remove = mz_chg_manager_remove,
	.driver = {
		.name = "mz_chg_manager",
		.of_match_table = mz_chg_manager_match_table,
	},
};

int __init init_module(void)
{
	return platform_driver_register(&mz_chg_manager_driver);
}

void __exit cleanup_module(void)
{
	platform_driver_unregister(&mz_chg_manager_driver);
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

MODULE_DESCRIPTION("MEIZU charger manager driver");
MODULE_LICENSE("GPL v2");
