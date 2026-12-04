/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _MZ_THERMAL_CONSTANT_H
#define _MZ_THERMAL_CONSTANT_H

#include <linux/device.h>
#include <linux/thermal.h>

/*
 * struct thermal_const_device — BTF STRUCT type_id 4, size 152.
 *
 * Recovered bit offsets from the module's split BTF (base = vmlinux.btf):
 *   +0    8  dev        struct device *
 *   +8    4  constant   int
 *   +16   8  tz_dev     struct thermal_zone_device *
 *   +24 128  ops        struct thermal_zone_device_ops
 *
 * sizeof check: 8 + 4 + (4 pad) + 8 + 128 = 152. Matches BTF size and the
 * literal w1=#0x98 passed to devm_kmalloc at .text:0x28.
 */
struct thermal_const_device {
	struct device *dev;
	int constant;
	struct thermal_zone_device *tz_dev;
	struct thermal_zone_device_ops ops;
};

#endif /* _MZ_THERMAL_CONSTANT_H */