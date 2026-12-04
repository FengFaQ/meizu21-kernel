// SPDX-License-Identifier: GPL-2.0-only

#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/thermal.h>

struct meizu_thermal_constant {
	struct thermal_zone_device *tzd;
	int temperature;
};

static int meizu_thermal_constant_get_temp(struct thermal_zone_device *tzd,
					   int *temperature)
{
	struct meizu_thermal_constant *constant = tzd->devdata;

	if (!constant || !temperature)
		return -EINVAL;

	*temperature = constant->temperature;
	return 0;
}

static const struct thermal_zone_device_ops constant_ops = {
	.get_temp = meizu_thermal_constant_get_temp,
};

static int meizu_thermal_constant_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct meizu_thermal_constant *data;
	u32 value = 1;

	data = devm_kzalloc(dev, sizeof(*data), GFP_KERNEL);
	if (!data)
		return -ENOMEM;

	/* Default to one when the property is absent. */
	of_property_read_u32(dev->of_node, "constant", &value);
	data->temperature = value;

	data->tzd = devm_thermal_of_zone_register(dev, 0, data, &constant_ops);
	if (IS_ERR(data->tzd))
		return dev_err_probe(dev, PTR_ERR(data->tzd),
				     "failed to register thermal sensor\n");

	platform_set_drvdata(pdev, data);
	thermal_zone_device_update(data->tzd, THERMAL_DEVICE_UP);
	return 0;
}

static const struct of_device_id meizu_thermal_constant_of_match[] = {
	{ .compatible = "meizu,thermal-const" },
	{}
};
MODULE_DEVICE_TABLE(of, meizu_thermal_constant_of_match);

static struct platform_driver meizu_thermal_constant_driver = {
	.probe = meizu_thermal_constant_probe,
	.driver = {
		.name = "mz-thermal-constant",
		.of_match_table = meizu_thermal_constant_of_match,
	},
};
module_platform_driver(meizu_thermal_constant_driver);

MODULE_LICENSE("GPL v2");
