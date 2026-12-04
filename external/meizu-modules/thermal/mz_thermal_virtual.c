// SPDX-License-Identifier: GPL-2.0-only
/*
 * Meizu virtual thermal zone.
 *
 * This is a source reconstruction of the Flyme 6.1.25 mz_thermal_virtual.ko
 * behaviour.  The original module aggregates several named thermal zones with
 * signed weights, applies a millidegree compensation and publishes the result
 * through a virtual thermal zone sampled by a high priority workqueue.
 */

#include <linux/delay.h>
#include <linux/device.h>
#include <linux/idr.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/pm.h>
#include <linux/slab.h>
#include <linux/thermal.h>
#include <linux/workqueue.h>

struct mz_virt_temp {
	int id;
	struct thermal_zone_device *tzd;
	struct thermal_zone_device **tzd_list;
	struct delayed_work virt_work;
	const char **sensors;
	s32 *weights;
	u32 *signs;
	s32 temp;
	u32 sensor_count;
	s32 compensate;
	u32 denominator;
	u32 sampling;
	bool sensors_ready;
};

static DEFINE_MUTEX(get_temp_mutex);
static DEFINE_IDA(virt_temp_ida);
static struct workqueue_struct *cb_wq;

static int mz_get_virt_temp(struct thermal_zone_device *tzd, int *temperature)
{
	struct mz_virt_temp *virt;

	if (!tzd || !temperature)
		return -EINVAL;

	virt = tzd->devdata;
	if (!virt)
		return -EINVAL;

	*temperature = virt->temp;
	return 0;
}

static const struct thermal_zone_device_ops virt_thermal_zone_ops = {
	.get_temp = mz_get_virt_temp,
};

static void cb_virtual_temp(struct work_struct *work)
{
	struct mz_virt_temp *virt = container_of(to_delayed_work(work),
						 struct mz_virt_temp,
						 virt_work);
	struct thermal_zone_device *tzd;
	s32 weighted = 0;
	u32 i;

	if (!virt->sensors_ready) {
		for (i = 0; i < virt->sensor_count; i++) {
			tzd = thermal_zone_get_zone_by_name(virt->sensors[i]);
			if (IS_ERR(tzd)) {
				virt->sensors_ready = false;
				goto update;
			}
			virt->tzd_list[i] = tzd;
		}
		virt->sensors_ready = true;
	}

	for (i = 0; i < virt->sensor_count; i++) {
		int temperature = 0;
		int ret;

		mutex_lock(&get_temp_mutex);
		ret = thermal_zone_get_temp(virt->tzd_list[i], &temperature);
		if (ret) {
			pr_err("3%s:%s get thermal zone(%s) temp err!\n",
			       "mz_thermal_virtual", "cb_virtual_temp",
			       virt->sensors[i]);
			mutex_unlock(&get_temp_mutex);
			continue;
		}
		mutex_unlock(&get_temp_mutex);

		weighted += virt->weights[i] * temperature;
	}

	virt->temp = (virt->compensate * 1000 + weighted) /
		     (s32)virt->denominator;

update:
	thermal_zone_device_update(virt->tzd, THERMAL_EVENT_TEMP_SAMPLE);
	queue_delayed_work_on(WORK_CPU_UNBOUND, cb_wq, &virt->virt_work,
			      msecs_to_jiffies(virt->sampling));
}

static int mz_virt_probe(struct platform_device *pdev)
{
	struct device_node *np = pdev->dev.of_node;
	struct mz_virt_temp *virt;
	int weight_count;
	int sign_count;
	int ret;
	int i;

	if (!of_device_is_available(np)) {
		pr_err("3%s:%s virt-temp dev not found\n",
		       "mz_thermal_virtual", "mz_virt_probe");
		return -ENODEV;
	}

	virt = devm_kzalloc(&pdev->dev, sizeof(*virt), GFP_KERNEL);
	if (!virt) {
		pr_err("3%s:%s alloc mz virt temp  mem failed\n",
		       "mz_thermal_virtual", "mz_virt_probe");
		return -ENOMEM;
	}

	if (!cb_wq) {
		cb_wq = alloc_workqueue("virt_temp_wq", WQ_HIGHPRI, 0);
		if (!cb_wq)
			return -ENOMEM;
	}

	virt->sensor_count = of_property_count_strings(np, "sensors");
	if ((s32)virt->sensor_count < 0) {
		virt->sensors = NULL;
		pr_err("3%s:%s alloc sensors mem failed\n",
		       "mz_thermal_virtual", "mz_virt_probe");
		return -ENOMEM;
	}

	virt->sensors = devm_kcalloc(&pdev->dev, virt->sensor_count,
				     sizeof(*virt->sensors), GFP_KERNEL);
	if (!virt->sensors) {
		pr_err("3%s:%s alloc sensors mem failed\n",
		       "mz_thermal_virtual", "mz_virt_probe");
		return -ENOMEM;
	}

	for (i = 0; i < (int)virt->sensor_count; i++) {
		ret = of_property_read_string_index(np, "sensors", i,
						    &virt->sensors[i]);
		if (ret)
			pr_err("4%s:%s failed to get sensor name at idx %d\n",
			       "mz_thermal_virtual", "mz_virt_probe", i);
	}

	sign_count = of_property_count_elems_of_size(np, "signs",
						     sizeof(u32));
	if (sign_count != (int)virt->sensor_count) {
		pr_err("3%s:%s signs num(%d), sensors num(%d)\n",
		       "mz_thermal_virtual", "mz_virt_probe",
		       sign_count, virt->sensor_count);
		return -EINVAL;
	}

	virt->signs = devm_kcalloc(&pdev->dev, virt->sensor_count,
				   sizeof(*virt->signs), GFP_KERNEL);
	if (!virt->signs) {
		pr_err("3%s:%s alloc signs mem failed\n",
		       "mz_thermal_virtual", "mz_virt_probe");
		return -ENOMEM;
	}

	for (i = 0; i < (int)virt->sensor_count; i++) {
		ret = of_property_read_u32_index(np, "signs", i,
						 &virt->signs[i]);
		if (ret)
			pr_err("4%s:%s failed to get weight sign at idx %d\n",
			       "mz_thermal_virtual", "mz_virt_probe", i);
	}

	weight_count = of_property_count_elems_of_size(np, "weights",
						       sizeof(u32));
	if (weight_count != (int)virt->sensor_count) {
		pr_err("3%s:%s sensors num(%d), weights num(%d)\n",
		       "mz_thermal_virtual", "mz_virt_probe",
		       virt->sensor_count, weight_count);
		return -EINVAL;
	}

	virt->weights = devm_kcalloc(&pdev->dev, virt->sensor_count,
				     sizeof(*virt->weights), GFP_KERNEL);
	if (!virt->weights) {
		pr_err("3%s:%s alloc weights mem failed\n",
		       "mz_thermal_virtual", "mz_virt_probe");
		return -ENOMEM;
	}

	for (i = 0; i < (int)virt->sensor_count; i++) {
		ret = of_property_read_u32_index(np, "weights", i,
						 (u32 *)&virt->weights[i]);
		if (ret) {
			pr_err("4%s:%s failed to get sensor weight at idx %d\n",
			       "mz_thermal_virtual", "mz_virt_probe", i);
			continue;
		}
		if (virt->signs[i] == 1)
			virt->weights[i] = -virt->weights[i];
	}

	ret = of_property_read_u32(np, "compensate",
				   (u32 *)&virt->compensate);
	if (ret) {
		pr_err("3%s:%s fail to get compensate \n",
		       "mz_thermal_virtual", "mz_virt_probe");
		return -EINVAL;
	}

	ret = of_property_read_u32(np, "denominator", &virt->denominator);
	if (ret) {
		pr_err("3%s:%s fail to get denominator\n",
		       "mz_thermal_virtual", "mz_virt_probe");
		return -EINVAL;
	}

	ret = of_property_read_u32(np, "sampling", &virt->sampling);
	if (ret) {
		pr_err("3%s:%s fail to get sampling !\n",
		       "mz_thermal_virtual", "mz_virt_probe");
		virt->sampling = 1000;
	}

	virt->tzd_list = devm_kcalloc(&pdev->dev, virt->sensor_count,
				      sizeof(*virt->tzd_list), GFP_KERNEL);
	if (!virt->tzd_list) {
		pr_err("3%s:%s alloc tzd_list mem failed\n",
		       "mz_thermal_virtual", "mz_virt_probe");
		return -ENOMEM;
	}

	virt->id = ida_alloc_range(&virt_temp_ida, 0, -1, GFP_KERNEL);
	if (virt->id < 0) {
		pr_err("3%s:%s genernal mz id failed\n",
		       "mz_thermal_virtual", "mz_virt_probe");
		return -EINVAL;
	}

	virt->tzd = devm_thermal_of_zone_register(&pdev->dev, 0, virt,
						  &virt_thermal_zone_ops);
	if (IS_ERR_OR_NULL(virt->tzd)) {
		pr_err("3%s:%s register thermal zone for virt failed\n",
		       "mz_thermal_virtual", "mz_virt_probe");
		ida_free(&virt_temp_ida, virt->id);
		return -ENODEV;
	}

	virt->sensors_ready = false;
	INIT_DELAYED_WORK(&virt->virt_work, cb_virtual_temp);
	queue_delayed_work_on(WORK_CPU_UNBOUND, cb_wq, &virt->virt_work, 0);
	platform_set_drvdata(pdev, virt);

	return 0;
}

static int mz_virt_remove(struct platform_device *pdev)
{
	struct mz_virt_temp *virt = platform_get_drvdata(pdev);

	if (!virt)
		return 0;

	cancel_delayed_work(&virt->virt_work);
	platform_set_drvdata(pdev, NULL);
	thermal_zone_device_unregister(virt->tzd);
	ida_free(&virt_temp_ida, virt->id);
	return 0;
}

static int __maybe_unused mz_virt_suspend(struct device *dev)
{
	struct mz_virt_temp *virt = dev_get_drvdata(dev);

	if (virt)
		cancel_delayed_work_sync(&virt->virt_work);
	return 0;
}

static int __maybe_unused mz_virt_resume(struct device *dev)
{
	struct mz_virt_temp *virt = dev_get_drvdata(dev);

	if (!virt)
		return 0;

	virt->sensors_ready = false;
	queue_delayed_work_on(WORK_CPU_UNBOUND, cb_wq, &virt->virt_work, 0);
	return 0;
}

static const struct dev_pm_ops mz_virt_pm_ops = {
	.suspend = mz_virt_suspend,
	.resume = mz_virt_resume,
};

static const struct of_device_id mz_virt_of_match[] = {
	{ .compatible = "meizu,thermal-virtual" },
	{ }
};
MODULE_DEVICE_TABLE(of, mz_virt_of_match);

static struct platform_driver mz_virt_platdrv = {
	.probe = mz_virt_probe,
	.remove = mz_virt_remove,
	.driver = {
		.name = "mz-virt-temp",
		.of_match_table = mz_virt_of_match,
		.pm = &mz_virt_pm_ops,
	},
};
module_platform_driver(mz_virt_platdrv);

MODULE_LICENSE("GPL v2");
MODULE_DESCRIPTION("Meizu virtual thermal zone");
