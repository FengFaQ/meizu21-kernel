/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _MEIZU_QBT_H_
#define _MEIZU_QBT_H_

#include <linux/types.h>

#include "meizu_qbt_geometry.h"

struct device;
struct input_dev;
struct regulator;

#define MEIZU_FOD_TOUCH_CODE 0x272
#define MEIZU_TOUCH_COORD_SCALE 10

struct meizu_qbt {
	struct device *dev;
	struct regulator *fp_1v8;
	const char *touchscreen_name;
	bool shortcut_enabled;
	bool shortcut_rect;
	struct mz_shortcut_area shortcut_area;
	struct mz_shortcut_area_rect shortcut_area_rect;
};

int meizu_qbt_init(struct device *dev, struct meizu_qbt *meizu);
bool meizu_qbt_is_touchscreen(const struct meizu_qbt *meizu,
			      const struct input_dev *input);
s32 meizu_qbt_scale_coordinate(s32 value);
bool meizu_qbt_shortcut_accepts(const struct meizu_qbt *meizu,
				const struct meizu_touch_point *point);

#endif /* _MEIZU_QBT_H_ */
