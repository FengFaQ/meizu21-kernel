/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _MEIZU_QBT_GEOMETRY_H_
#define _MEIZU_QBT_GEOMETRY_H_

#ifdef __KERNEL__
#include <linux/types.h>
#else
typedef __INT32_TYPE__ s32;
typedef __INT64_TYPE__ s64;
#endif

#include "qbt_handler.h"

struct meizu_touch_point {
	s32 x;
	s32 y;
};

int mz_touch_circle_choice(const struct meizu_touch_point *point,
			   const struct mz_shortcut_area *areas);
int mz_touch_filter_rect(const struct meizu_touch_point *point,
			 const struct mz_shortcut_area_rect *areas);

#endif /* _MEIZU_QBT_GEOMETRY_H_ */
