// SPDX-License-Identifier: GPL-2.0-only
#include "meizu_qbt_geometry.h"

static int point_in_box(const struct meizu_touch_point *point, s32 center_x,
			s32 center_y, s32 half_x, s32 half_y)
{
	s64 x = point->x;
	s64 y = point->y;

	return x >= (s64)center_x - half_x && x <= (s64)center_x + half_x &&
	       y >= (s64)center_y - half_y && y <= (s64)center_y + half_y;
}

int mz_touch_circle_choice(const struct meizu_touch_point *point,
			   const struct mz_shortcut_area *areas)
{
	int i;

	if (!point || !areas)
		return -1;

	for (i = 0; i < MEIZU_SHORTCUT_AREA_COUNT; i++) {
		const struct mz_shortcut_circle *area = &areas->area[i];

		/* Circle mode uses the configured square boundary. */
		if (area->radius >= 0 &&
		    point_in_box(point, area->center_x, area->center_y,
				 area->radius, area->radius))
			return i;
	}

	return -1;
}

int mz_touch_filter_rect(const struct meizu_touch_point *point,
			 const struct mz_shortcut_area_rect *areas)
{
	int i;

	if (!point || !areas)
		return -1;

	for (i = 0; i < MEIZU_SHORTCUT_AREA_COUNT; i++) {
		const struct mz_shortcut_rect *area = &areas->area[i];

		if (area->size_x >= 0 && area->size_y >= 0 &&
		    point_in_box(point, area->center_x, area->center_y,
				 area->size_x / 2, area->size_y / 2))
			return i;
	}

	return -1;
}
