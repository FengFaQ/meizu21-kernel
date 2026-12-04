/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _AI11BA_MEIZU_COMPAT_H
#define _AI11BA_MEIZU_COMPAT_H

#include <linux/device.h>
#include <linux/kconfig.h>

#if IS_REACHABLE(CONFIG_MEIZU_SYS)
int meizu_sysfslink_register_name(struct device *dev, char *name);
void meizu_sysfslink_remove_name(char *name);
#endif

#endif /* _AI11BA_MEIZU_COMPAT_H */
