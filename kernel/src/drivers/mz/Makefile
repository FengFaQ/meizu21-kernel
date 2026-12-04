# SPDX-License-Identifier: GPL-2.0-only
#
# M2461 (Meizu 21): sched companion modules.
#
# ROM ships these three as modules in vendor_ramdisk and sched-walt.ko imports
# 10 symbols from them (mz_thermal_sched_boost_request, global_sbt_{enabled,param}_{one,two,three},
# test_task_vip, mz_check_preempt_wakeup, mz_replace_next_task_fair).  They must be
# part of the tree, otherwise the in-tree modpost cannot resolve sched-walt.ko.
obj-$(CONFIG_ARCH_PINEAPPLE) += mz_sched_boost/
obj-$(CONFIG_ARCH_PINEAPPLE) += mz_vip_task/
obj-$(CONFIG_ARCH_PINEAPPLE) += mz_thermal_boost/
obj-$(CONFIG_ARCH_PINEAPPLE) += mzprobe/
