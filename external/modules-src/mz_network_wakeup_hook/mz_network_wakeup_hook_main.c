// SPDX-License-Identifier: GPL-2.0-only
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/sched.h>
#include <linux/rtc.h>
#include <linux/time.h>
#include <linux/timekeeping.h>
#include <asm/arch_timer.h>

#include "mz_network_wakeup_hook.h"

static int __init mz_network_wakeup_hook_init(void)
{
	int ret;

	ret = data_wakeup_hook_init();
	if (ret < 0)
		printk("Net VendorHooks: data wakeup hook init failed!\n");

	ret = get_sk_pid_hook_init();
	if (ret < 0)
		printk("Net VendorHooks: get sk pid hook init failed!\n");

	ret = proc_mz_net_init();
	if (ret < 0)
		printk("Net VendorHooks: mz net data set init failed!\n");

	return 0;
}

static void __exit mz_network_wakeup_hook_exit(void)
{
	data_wakeup_hook_fini();
	get_sk_pid_hook_fini();
}

module_init(mz_network_wakeup_hook_init);
module_exit(mz_network_wakeup_hook_exit);

MODULE_LICENSE("GPL v2");
MODULE_AUTHOR("zhihao.chen@dreamsmart.com");

const char *current_process_name(void)
{
	if (in_hardirq())
		return "hirq";

	if (in_softirq()) {
		if (in_serving_softirq())
			return "sirq";
	}

	return current->comm;
}

uint64_t mdf_get_log_timestamp(void)
{
	return __arch_counter_get_cntvct();
}

void mdf_get_localtime_with_usec(char *tbuf, int len)
{
	struct timespec64 ts;
	struct rtc_time tm;
	u32 sec;
	s64 usec;

	ktime_get_real_ts64(&ts);
	sec = ts.tv_sec;
	rtc_time64_to_tm(sec - sys_tz.tz_minuteswest * 60, &tm);
	usec = ts.tv_nsec / 1000;
	scnprintf(tbuf, len, "[%04d-%02d-%02d %02d:%02d:%02d.%06lu]",
		  tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
		  tm.tm_hour, tm.tm_min, tm.tm_sec, usec);
}

