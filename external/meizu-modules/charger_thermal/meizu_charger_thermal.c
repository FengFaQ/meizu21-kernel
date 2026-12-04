// SPDX-License-Identifier: GPL-2.0-only

#include <linux/device.h>
#include <linux/module.h>
#include <linux/notifier.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/power_supply.h>
#include <linux/string.h>
#include <linux/thermal.h>

enum meizu_charger_sensor_id {
	MEIZU_CHARGER_SENSOR_USB,
	MEIZU_CHARGER_SENSOR_BATTERY_HIGH,
	MEIZU_CHARGER_SENSOR_BATTERY_LOW,
	MEIZU_CHARGER_SENSOR_MAX,
};

struct meizu_charger_thermal {
	struct notifier_block psy_nb;
	struct thermal_zone_device *zones[MEIZU_CHARGER_SENSOR_MAX];
};

struct meizu_charger_sensor {
	const char *psy_name;
};

static struct meizu_charger_sensor meizu_charger_sensors[] = {
	[MEIZU_CHARGER_SENSOR_USB] = { .psy_name = "usb" },
	[MEIZU_CHARGER_SENSOR_BATTERY_HIGH] = { .psy_name = "battery" },
	[MEIZU_CHARGER_SENSOR_BATTERY_LOW] = { .psy_name = "battery" },
};

static int meizu_charger_get_temp(struct thermal_zone_device *tzd, int *temp)
{
	struct meizu_charger_sensor *sensor = tzd->devdata;
	union power_supply_propval value;
	struct power_supply *psy;
	int rc;

	psy = power_supply_get_by_name(sensor->psy_name);
	if (!psy)
		return -ENODEV;

	rc = power_supply_get_property(psy, POWER_SUPPLY_PROP_TEMP, &value);
	power_supply_put(psy);
	if (rc)
		return rc;

	/* Power-supply temperatures use tenths of a degree Celsius. */
	*temp = value.intval * 100;
	return 0;
}

static const struct thermal_zone_device_ops meizu_charger_thermal_ops = {
	.get_temp = meizu_charger_get_temp,
};

static void meizu_charger_update_zone(struct meizu_charger_thermal *thermal,
				      enum meizu_charger_sensor_id id)
{
	thermal_zone_device_update(thermal->zones[id],
				   THERMAL_EVENT_UNSPECIFIED);
}

static int meizu_charger_psy_notifier(struct notifier_block *nb,
				      unsigned long event, void *data)
{
	struct meizu_charger_thermal *thermal = container_of(nb,
			struct meizu_charger_thermal, psy_nb);
	struct power_supply *psy = data;
	const char *name;

	if (event != PSY_EVENT_PROP_CHANGED || !psy || !psy->desc)
		return NOTIFY_DONE;

	name = psy->desc->name;
	if (!strcmp(name, "usb")) {
		meizu_charger_update_zone(thermal, MEIZU_CHARGER_SENSOR_USB);
	} else if (!strcmp(name, "battery")) {
		meizu_charger_update_zone(thermal,
					  MEIZU_CHARGER_SENSOR_BATTERY_HIGH);
		meizu_charger_update_zone(thermal,
					  MEIZU_CHARGER_SENSOR_BATTERY_LOW);
	}

	return NOTIFY_OK;
}

static void meizu_charger_unregister_psy_notifier(void *data)
{
	struct meizu_charger_thermal *thermal = data;

	power_supply_unreg_notifier(&thermal->psy_nb);
}

static int meizu_charger_thermal_probe(struct platform_device *pdev)
{
	struct meizu_charger_thermal *thermal;
	struct meizu_charger_sensor *sensor;
	struct device *dev = &pdev->dev;
	int rc;
	int i;

	thermal = devm_kzalloc(dev, sizeof(*thermal), GFP_KERNEL);
	if (!thermal)
		return -ENOMEM;

	for (i = 0; i < MEIZU_CHARGER_SENSOR_MAX; i++) {
		sensor = &meizu_charger_sensors[i];
		thermal->zones[i] = devm_thermal_of_zone_register(dev, i, sensor,
								  &meizu_charger_thermal_ops);
		if (IS_ERR(thermal->zones[i]))
			return dev_err_probe(dev, PTR_ERR(thermal->zones[i]),
				"failed to register thermal sensor %d\n", i);
	}

	thermal->psy_nb.notifier_call = meizu_charger_psy_notifier;
	rc = power_supply_reg_notifier(&thermal->psy_nb);
	if (rc)
		return dev_err_probe(dev, rc,
			"failed to register power-supply notifier\n");

	rc = devm_add_action_or_reset(dev,
				      meizu_charger_unregister_psy_notifier, thermal);
	if (rc)
		return rc;

	platform_set_drvdata(pdev, thermal);
	return 0;
}

static const struct of_device_id meizu_charger_thermal_of_match[] = {
	{ .compatible = "meizu,charger_thermal" },
	{ }
};
MODULE_DEVICE_TABLE(of, meizu_charger_thermal_of_match);

static struct platform_driver meizu_charger_thermal_driver = {
	.probe = meizu_charger_thermal_probe,
	.driver = {
		.name = "meizu-charger-thermal",
		.of_match_table = meizu_charger_thermal_of_match,
	},
};
module_platform_driver(meizu_charger_thermal_driver);

MODULE_DESCRIPTION("Meizu charger thermal-zone provider");
MODULE_LICENSE("GPL");
