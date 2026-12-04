// SPDX-License-Identifier: GPL-2.0-only
/*
 * Meizu 21 Pro QBT geometry, private ioctl and regulator support.
 */

#include <linux/device.h>
#include <linux/err.h>
#include <linux/input.h>
#include <linux/kernel.h>
#include <linux/of.h>
#include <linux/regulator/consumer.h>
#include <linux/string.h>

#include "meizu_qbt.h"

#define FP_1V8_UV 1800000
#define DEFAULT_TOUCHSCREEN_NAME "main_touch"

static void meizu_qbt_power_off(void *data)
{
	struct meizu_qbt *meizu = data;
	int enabled;
	int ret;

	enabled = regulator_is_enabled(meizu->fp_1v8);
	dev_dbg(meizu->dev, "fp_1v8 power off, enabled=%d\n", enabled);
	if (enabled <= 0)
		return;

	ret = regulator_disable(meizu->fp_1v8);
	if (ret)
		dev_err(meizu->dev, "failed to disable fp_1v8: %d\n", ret);
}

static int meizu_qbt_power_on(struct device *dev, struct regulator *fp_1v8)
{
	int enabled;
	int ret;

	enabled = regulator_is_enabled(fp_1v8);
	dev_dbg(dev, "fp_1v8 power on, enabled=%d\n", enabled);
	if (enabled < 0)
		return enabled;
	if (enabled)
		return 0;

	ret = regulator_enable(fp_1v8);
	if (ret)
		dev_err(dev, "failed to enable fp_1v8: %d\n", ret);
	return ret;
}

int meizu_qbt_init(struct device *dev, struct meizu_qbt *meizu)
{
	const char *name;
	int ret;

	if (!dev || !meizu)
		return -EINVAL;

	meizu->dev = dev;
	meizu->touchscreen_name = DEFAULT_TOUCHSCREEN_NAME;
	if (!of_property_read_string(dev->of_node, "meizu,touchscreen-name",
				     &name))
		meizu->touchscreen_name = name;

	meizu->fp_1v8 = devm_regulator_get(dev, "fp_1v8");
	if (IS_ERR(meizu->fp_1v8)) {
		ret = PTR_ERR(meizu->fp_1v8);
		if (ret == -EPROBE_DEFER)
			return ret;
		dev_warn(dev, "fp_1v8 is not available: %d\n", ret);
		meizu->fp_1v8 = NULL;
		return 0;
	}

	ret = regulator_set_voltage(meizu->fp_1v8, FP_1V8_UV, FP_1V8_UV);
	if (ret) {
		dev_err(dev, "failed to set fp_1v8 to 1.8V: %d\n", ret);
		return ret;
	}

	ret = meizu_qbt_power_on(dev, meizu->fp_1v8);
	if (ret)
		return ret;

	return devm_add_action_or_reset(dev, meizu_qbt_power_off, meizu);
}

bool meizu_qbt_is_touchscreen(const struct meizu_qbt *meizu,
			      const struct input_dev *input)
{
	return meizu && input && input->name &&
	       !strcmp(input->name, meizu->touchscreen_name);
}

s32 meizu_qbt_scale_coordinate(s32 value)
{
	/* main_touch reports 13680x31920 for a 1368x3192 panel. */
	return abs(value / MEIZU_TOUCH_COORD_SCALE);
}

bool meizu_qbt_shortcut_accepts(const struct meizu_qbt *meizu,
				const struct meizu_touch_point *point)
{
	if (!meizu || !point || !meizu->shortcut_enabled)
		return true;

	if (meizu->shortcut_rect)
		return mz_touch_filter_rect(point,
					    &meizu->shortcut_area_rect) >= 0;

	return mz_touch_circle_choice(point, &meizu->shortcut_area) >= 0;
}
