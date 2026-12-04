// SPDX-License-Identifier: GPL-2.0-only
/* Meizu 21 Pro thermal cooling devices and userspace interfaces. */

#include <linux/device.h>
#include <linux/err.h>
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/string.h>
#include <linux/thermal.h>

#define MEIZU_SCENE_SIZE 64
#define MEIZU_CPU_TEMP_ZONE "cpuss-2"
#define MEIZU_THERMAL_BOOST_MAX_STATE 16
#define MEIZU_THERMAL_DCVS_MAX_STATE 20

struct meizu_cooling_state {
	unsigned long state;
	unsigned long maximum;
};

static struct meizu_cooling_state boost_state = {
	.state = 1,
	.maximum = MEIZU_THERMAL_BOOST_MAX_STATE,
};

static struct meizu_cooling_state dcvs_state = {
	.state = 0,
	.maximum = MEIZU_THERMAL_DCVS_MAX_STATE,
};

static struct thermal_cooling_device *boost_cdev;
static struct thermal_cooling_device *dcvs_cdev;
static struct class *meizu_class;
static struct device *thermal_log_device;
static struct device *cpu_temp_device;
static DEFINE_MUTEX(scene_lock);
static char thermal_scene[MEIZU_SCENE_SIZE];

static int meizu_cooling_get_max_state(struct thermal_cooling_device *cdev, unsigned long *state)
{
	struct meizu_cooling_state *cooling = cdev->devdata;

	*state = cooling->maximum;

	return 0;
}

static int meizu_cooling_get_cur_state(struct thermal_cooling_device *cdev, unsigned long *state)
{
	struct meizu_cooling_state *cooling = cdev->devdata;

	*state = READ_ONCE(cooling->state);

	return 0;
}

static int meizu_cooling_set_cur_state(struct thermal_cooling_device *cdev, unsigned long state)
{
	struct meizu_cooling_state *cooling = cdev->devdata;

	if (state > cooling->maximum)
		return -EINVAL;

	WRITE_ONCE(cooling->state, state);

	return 0;
}

static const struct thermal_cooling_device_ops meizu_cooling_ops = {
	.get_max_state = meizu_cooling_get_max_state,
	.get_cur_state = meizu_cooling_get_cur_state,
	.set_cur_state = meizu_cooling_set_cur_state,
};

static ssize_t temp_show(struct device *dev, struct device_attribute *attr,
			 char *buf)
{
	struct thermal_zone_device *zone;
	int temperature;
	int ret;

	zone = thermal_zone_get_zone_by_name(MEIZU_CPU_TEMP_ZONE);
	if (IS_ERR(zone))
		return PTR_ERR(zone);

	ret = thermal_zone_get_temp(zone, &temperature);
	if (ret)
		return ret;

	return sysfs_emit(buf, "%d\n", temperature);
}
static DEVICE_ATTR_RO(temp);

static ssize_t scene_show(struct device *dev, struct device_attribute *attr,
			  char *buf)
{
	ssize_t count;

	mutex_lock(&scene_lock);
	count = sysfs_emit(buf, "%s\n", thermal_scene);
	mutex_unlock(&scene_lock);

	return count;
}

static ssize_t scene_store(struct device *dev, struct device_attribute *attr,
			   const char *buf, size_t count)
{
	size_t length = min(count, sizeof(thermal_scene) - 1);

	mutex_lock(&scene_lock);
	memcpy(thermal_scene, buf, length);
	thermal_scene[length] = '\0';
	strim(thermal_scene);
	mutex_unlock(&scene_lock);

	return count;
}
static DEVICE_ATTR_RW(scene);

static int meizu_thermal_sysfs_register(void)
{
	int ret;

	meizu_class = class_create(THIS_MODULE, "meizu");
	if (IS_ERR(meizu_class))
		return PTR_ERR(meizu_class);

	thermal_log_device = device_create(meizu_class, NULL, 0, NULL,
					   "mz_thermal_log");
	if (IS_ERR(thermal_log_device)) {
		ret = PTR_ERR(thermal_log_device);
		thermal_log_device = NULL;
		class_destroy(meizu_class);
		meizu_class = NULL;
		return ret;
	}

	ret = device_create_file(thermal_log_device, &dev_attr_scene);
	if (ret)
		goto unregister_thermal_log_device;

	cpu_temp_device = device_create(meizu_class, NULL, 0, NULL, "cpu_temp");
	if (IS_ERR(cpu_temp_device)) {
		ret = PTR_ERR(cpu_temp_device);
		cpu_temp_device = NULL;
		goto remove_scene;
	}

	ret = device_create_file(cpu_temp_device, &dev_attr_temp);
	if (ret)
		goto unregister_cpu_temp;

	return 0;

unregister_cpu_temp:
	device_unregister(cpu_temp_device);
	cpu_temp_device = NULL;
remove_scene:
	device_remove_file(thermal_log_device, &dev_attr_scene);
unregister_thermal_log_device:
	device_unregister(thermal_log_device);
	thermal_log_device = NULL;
	class_destroy(meizu_class);
	meizu_class = NULL;

	return ret;
}

static void meizu_thermal_sysfs_unregister(void)
{
	if (cpu_temp_device) {
		device_remove_file(cpu_temp_device, &dev_attr_temp);
		device_unregister(cpu_temp_device);
		cpu_temp_device = NULL;
	}
	if (thermal_log_device) {
		device_remove_file(thermal_log_device, &dev_attr_scene);
		device_unregister(thermal_log_device);
		thermal_log_device = NULL;
	}
	if (meizu_class) {
		class_destroy(meizu_class);
		meizu_class = NULL;
	}
}

static int __init meizu_thermal_compat_init(void)
{
	int ret;

	boost_cdev = thermal_cooling_device_register("thermal-boost",
						     &boost_state,
						     &meizu_cooling_ops);
	if (IS_ERR(boost_cdev))
		return PTR_ERR(boost_cdev);

	dcvs_cdev = thermal_cooling_device_register("thermal-dcvs", &dcvs_state,
						    &meizu_cooling_ops);
	if (IS_ERR(dcvs_cdev)) {
		ret = PTR_ERR(dcvs_cdev);
		dcvs_cdev = NULL;
		goto unregister_boost;
	}

	ret = meizu_thermal_sysfs_register();
	if (ret)
		goto unregister_dcvs;

	return 0;

unregister_dcvs:
	thermal_cooling_device_unregister(dcvs_cdev);
	dcvs_cdev = NULL;
unregister_boost:
	thermal_cooling_device_unregister(boost_cdev);
	boost_cdev = NULL;

	return ret;
}
module_init(meizu_thermal_compat_init);

static void __exit meizu_thermal_compat_exit(void)
{
	meizu_thermal_sysfs_unregister();
	thermal_cooling_device_unregister(dcvs_cdev);
	thermal_cooling_device_unregister(boost_cdev);
	dcvs_cdev = NULL;
	boost_cdev = NULL;
}
module_exit(meizu_thermal_compat_exit);

MODULE_DESCRIPTION("Meizu 21 Pro thermal userspace compatibility contracts");
MODULE_LICENSE("GPL");
