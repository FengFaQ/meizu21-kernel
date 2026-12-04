// SPDX-License-Identifier: GPL-2.0-only
/*
 * Meizu 21 (M2461) camera private extensions.
 *
 * The ROM camera.ko contains a set of Meizu additions on top of the stock
 * Qualcomm camera driver.  Every function in this file is reconstructed from
 * the ROM disassembly; the ROM address of the corresponding code is quoted at
 * each site.  See 07-verify/REBUILD-camera-MEIZU-DELTAS.md.
 *
 * ROM camera.ko sha256:
 *   bf00cb6a38385c51ead95bf857198c12379b4ea06d24de6eb7894ba273ea70b5
 */

#include <linux/delay.h>
#include <linux/device.h>
#include <linux/err.h>
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/leds.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/sysfs.h>
#include <linux/thermal.h>
#include <linux/types.h>

#include "cam_sensor_cmn_header.h"
#include "cam_sensor_io.h"
#include "cam_flash_dev.h"
#include "cam_eeprom_dev.h"
#include "cam_res_mgr_api.h"
#include "meizu_cam.h"

/* ------------------------------------------------------------------------- */
/* Providers                                                                  */
/* ------------------------------------------------------------------------- */

/* meizu-sys.ko: int meizu_sysfslink_register_name(struct device *dev, char *name) */
extern int meizu_sysfslink_register_name(struct device *dev, char *name);
/* meizu-sys.ko: void meizu_sysfslink_remove_name(char *name) */
extern void meizu_sysfslink_remove_name(char *name);
/* boot_mode.ko: int get_boot_mode(void) */
extern int get_boot_mode(void);
/*
 * meizu_private.ko:
 *   int sd_partition_rw(const char *name, int write, loff_t offset,
 *                       void *buf, size_t len)
 * Argument order taken from ROM read_data_form_partition() 0x18b040
 * (x0=name, w1=rw, x2=offset, x3=buf, x4=len).
 */
extern int sd_partition_rw(const char *name, int write, loff_t offset,
			   void *buf, size_t len);
/*
 * lib/string.c exports stpcpy() but the stock 6.1.25 kernel only declares it
 * inside lib/string.c (it exists as a compiler libcall), so declare it here.
 */
extern char *stpcpy(char *dest, const char *src);

/* ------------------------------------------------------------------------- */
/* Calibration partition layout                                               */
/*                                                                            */
/* ROM read_data_form_partition() 0x18b040 and set_data_to_partition()        */
/* 0x18b484 use partition "camera" (.rodata.str1.1+0x18223), 0x6400-byte      */
/* slots: metadata in slot <index>, data in slot <index + 10>, and reject     */
/* index + 10 >= 0x41.  Same constants as meizu_eeprom_compat.c.              */
/* ------------------------------------------------------------------------- */

#define MEIZU_CAM_PART_NAME		"camera"
#define MEIZU_CAM_SLOT_SIZE		0x6400
#define MEIZU_CAM_META_SIZE		0x83
#define MEIZU_CAM_DATA_SLOT_BASE	10
#define MEIZU_CAM_SLOT_LIMIT		0x41
#define MEIZU_CAM_MAX_DEV		8

#define MEIZU_CAM_META_RELOAD_OFFSET	128
#define MEIZU_CAM_META_LENGTH_OFFSET	129
#define MEIZU_CAM_ID_OFFSET		29
#define MEIZU_CAM_ID_SIZE		10

static int meizu_cam_slot_valid(u32 index)
{
	return index + MEIZU_CAM_DATA_SLOT_BASE < MEIZU_CAM_SLOT_LIMIT;
}

int meizu_cam_partition_read(u32 index, void *buf, size_t len)
{
	if (!buf || !len || !meizu_cam_slot_valid(index))
		return -EINVAL;

	return sd_partition_rw(MEIZU_CAM_PART_NAME, 0,
			       (loff_t)index * MEIZU_CAM_SLOT_SIZE, buf, len);
}

int meizu_cam_partition_write(u32 index, const void *buf, size_t len)
{
	if (!buf || !len || !meizu_cam_slot_valid(index))
		return -EINVAL;

	return sd_partition_rw(MEIZU_CAM_PART_NAME, 1,
			       (loff_t)index * MEIZU_CAM_SLOT_SIZE, (void *)buf,
			       len);
}

/* ------------------------------------------------------------------------- */
/* i2c helpers (ROM meizu_get_af_pos 0x13b2b0, meizu_get_auxaf_pos 0x13b450)  */
/* ------------------------------------------------------------------------- */

/* ROM: camera_io_dev_read(io, reg, &val, BYTE, WORD, true) */
static int meizu_cam_read_word(struct camera_io_master *io, u32 reg, u16 *out)
{
	u32 val = 0;
	int rc;

	if (!io)
		return -ENODEV;

	rc = camera_io_dev_read(io, reg, &val, CAMERA_SENSOR_I2C_TYPE_BYTE,
				CAMERA_SENSOR_I2C_TYPE_WORD, true);
	if (rc)
		return -EINVAL;	/* ROM returns -EINVAL (-0x16) */
	*out = (u16)val;
	return 0;
}

static int meizu_cam_write_word(struct camera_io_master *io, u32 reg, u16 val)
{
	struct cam_sensor_i2c_reg_array reg_setting;
	struct cam_sensor_i2c_reg_setting write_setting;

	if (!io)
		return -ENODEV;

	memset(&reg_setting, 0, sizeof(reg_setting));
	reg_setting.reg_addr = reg;
	reg_setting.reg_data = val;

	memset(&write_setting, 0, sizeof(write_setting));
	write_setting.reg_setting = &reg_setting;
	write_setting.size = 1;
	write_setting.addr_type = CAMERA_SENSOR_I2C_TYPE_BYTE;
	write_setting.data_type = CAMERA_SENSOR_I2C_TYPE_WORD;
	write_setting.delay = 0;

	return camera_io_dev_write(io, &write_setting);
}

/* ------------------------------------------------------------------------- */
/* Actuator: boot mode gate, af_pos/af_enable/auxaf_pos/aux2af_pos           */
/* ------------------------------------------------------------------------- */

#define MEIZU_ACT_SLOT_AF	0
#define MEIZU_ACT_SLOT_AUXAF	1
#define MEIZU_ACT_SLOT_AUX2AF	2
#define MEIZU_ACT_MAX_POS	0x400
#define MEIZU_ACT_REG_POS	3

struct meizu_actuator {
	struct camera_io_master *io;
	u32 index;
	bool valid;
	bool enabled;
};

static struct meizu_actuator meizu_actuators[3];
static DEFINE_MUTEX(meizu_actuator_lock);

/*
 * ROM 0x1379bc: if (get_boot_mode() == 3 || get_boot_mode() == 2) return 0;
 * The call is emitted twice (0x1379bc, 0x1379c8) before the i3c-i2c-target
 * check that the stock source already performs.
 */
bool meizu_cam_boot_mode_blocks_actuator(void)
{
	if (get_boot_mode() == 3)
		return true;
	if (get_boot_mode() == 2)
		return true;
	return false;
}

/* ROM get_actuator_pos() 0x13683c */
static ssize_t meizu_actuator_pos_show(u32 slot, char *buf)
{
	static const char * const fmt[3] = {
		"Maim-af  :%d\n", "Aux-af   :%d\n", "Aux2-af  :%d\n"
	};
	u16 pos = 0;
	int rc;

	if (slot >= ARRAY_SIZE(meizu_actuators) ||
	    !meizu_actuators[slot].valid)
		return 12;	/* ROM: copies "result=fail\n", 12 bytes */

	mutex_lock(&meizu_actuator_lock);
	rc = meizu_cam_read_word(meizu_actuators[slot].io,
				 MEIZU_ACT_REG_POS, &pos);
	mutex_unlock(&meizu_actuator_lock);
	if (rc)
		return -EINVAL;

	return sprintf(buf, fmt[slot], (s16)pos);
}

/* ROM meizu_set_ops_store() 0x138294 */
static ssize_t meizu_actuator_pos_store(u32 slot, const char *buf,
					size_t count)
{
	u16 pos = 0;
	int value;
	int rc;

	if (slot >= ARRAY_SIZE(meizu_actuators) ||
	    !meizu_actuators[slot].valid)
		return -EINVAL;
	if (sscanf(buf, "%d", &value) != 1)
		return -EINVAL;
	if (value >= MEIZU_ACT_MAX_POS)
		return -EINVAL;	/* ROM: cmp #0x400, returns -EINVAL */

	pos = (u16)value;
	mutex_lock(&meizu_actuator_lock);
	rc = meizu_cam_write_word(meizu_actuators[slot].io,
				  MEIZU_ACT_REG_POS, pos);
	mutex_unlock(&meizu_actuator_lock);
	if (rc)
		return rc;

	return count;
}

static ssize_t cam_af_pos_show(struct device *dev,
			       struct device_attribute *attr, char *buf)
{
	return meizu_actuator_pos_show(MEIZU_ACT_SLOT_AF, buf);
}

static ssize_t cam_af_pos_store(struct device *dev,
				struct device_attribute *attr, const char *buf,
				size_t count)
{
	return meizu_actuator_pos_store(MEIZU_ACT_SLOT_AF, buf, count);
}

static ssize_t cam_auxaf_pos_show(struct device *dev,
				  struct device_attribute *attr, char *buf)
{
	return meizu_actuator_pos_show(MEIZU_ACT_SLOT_AUXAF, buf);
}

static ssize_t cam_auxaf_pos_store(struct device *dev,
				   struct device_attribute *attr,
				   const char *buf, size_t count)
{
	return meizu_actuator_pos_store(MEIZU_ACT_SLOT_AUXAF, buf, count);
}

static ssize_t cam_aux2af_pos_show(struct device *dev,
				   struct device_attribute *attr, char *buf)
{
	return meizu_actuator_pos_show(MEIZU_ACT_SLOT_AUX2AF, buf);
}

static ssize_t cam_aux2af_pos_store(struct device *dev,
				    struct device_attribute *attr,
				    const char *buf, size_t count)
{
	return meizu_actuator_pos_store(MEIZU_ACT_SLOT_AUX2AF, buf, count);
}

/* ROM meizu_set_ops_show() 0x1380bc / meizu_af_enable_store 0x? */
static ssize_t cam_af_enable_show(struct device *dev,
				  struct device_attribute *attr, char *buf)
{
	bool enabled;

	if (!meizu_actuators[MEIZU_ACT_SLOT_AF].valid)
		return 12;

	mutex_lock(&meizu_actuator_lock);
	enabled = meizu_actuators[MEIZU_ACT_SLOT_AF].enabled;
	mutex_unlock(&meizu_actuator_lock);

	return sprintf(buf, "result=%s\n", enabled ? "pass" : "fail");
}

static ssize_t cam_af_enable_store(struct device *dev,
				   struct device_attribute *attr,
				   const char *buf, size_t count)
{
	int value;

	if (!meizu_actuators[MEIZU_ACT_SLOT_AF].valid)
		return -EINVAL;
	if (sscanf(buf, "%d", &value) != 1)
		return -EINVAL;

	mutex_lock(&meizu_actuator_lock);
	meizu_actuators[MEIZU_ACT_SLOT_AF].enabled = !!value;
	mutex_unlock(&meizu_actuator_lock);

	return count;
}

/* ROM .data+0x5c890/0x5c8b0/0x5c8d0/0x5c8f0, mode 0664 */
static DEVICE_ATTR(af_pos, 0664, cam_af_pos_show, cam_af_pos_store);
static DEVICE_ATTR(af_enable, 0664, cam_af_enable_show, cam_af_enable_store);
static DEVICE_ATTR(auxaf_pos, 0664, cam_auxaf_pos_show, cam_auxaf_pos_store);
static DEVICE_ATTR(aux2af_pos, 0664, cam_aux2af_pos_show,
		   cam_aux2af_pos_store);

/*
 * ROM 0x137e40..0x137f88.  Names from .rodata.str1.1+0x5a246 ("cam_af"),
 * +0xfee3 ("cam_auxaf"), +0x1e2c9 ("cam_aux2af").
 */
int meizu_cam_actuator_bind(struct device *dev, struct camera_io_master *io,
			    u32 index)
{
	static char af_name[] = "cam_af";
	static char auxaf_name[] = "cam_auxaf";
	static char aux2af_name[] = "cam_aux2af";
	int rc = 0;

	switch (index) {
	case 0:
		rc = device_create_file(dev, &dev_attr_af_pos);
		if (rc)
			CAM_ERR(CAM_UTIL, "af_pos create file fail! rc=%d", rc);
		rc = device_create_file(dev, &dev_attr_af_enable);
		if (rc)
			CAM_ERR(CAM_UTIL, "af_enable create file fail! rc=%d", rc);
		meizu_sysfslink_register_name(dev, af_name);
		break;
	case 1:
		rc = device_create_file(dev, &dev_attr_auxaf_pos);
		if (rc)
			CAM_ERR(CAM_UTIL, "auxaf_pos create file fail! rc=%d", rc);
		meizu_sysfslink_register_name(dev, auxaf_name);
		break;
	case 3:
		rc = device_create_file(dev, &dev_attr_aux2af_pos);
		if (rc)
			CAM_ERR(CAM_UTIL, "aux2af_pos create file fail! rc=%d", rc);
		meizu_sysfslink_register_name(dev, aux2af_name);
		break;
	default:
		return 0;
	}

	mutex_lock(&meizu_actuator_lock);
	switch (index) {
	case 0:
		meizu_actuators[MEIZU_ACT_SLOT_AF].io = io;
		meizu_actuators[MEIZU_ACT_SLOT_AF].index = index;
		meizu_actuators[MEIZU_ACT_SLOT_AF].valid = true;
		break;
	case 1:
		meizu_actuators[MEIZU_ACT_SLOT_AUXAF].io = io;
		meizu_actuators[MEIZU_ACT_SLOT_AUXAF].index = index;
		meizu_actuators[MEIZU_ACT_SLOT_AUXAF].valid = true;
		break;
	default:
		meizu_actuators[MEIZU_ACT_SLOT_AUX2AF].io = io;
		meizu_actuators[MEIZU_ACT_SLOT_AUX2AF].index = index;
		meizu_actuators[MEIZU_ACT_SLOT_AUX2AF].valid = true;
		break;
	}
	mutex_unlock(&meizu_actuator_lock);

	return rc;
}

/* ------------------------------------------------------------------------- */
/* Flash: thermal cooling device + flash/flash_all attributes                 */
/* ------------------------------------------------------------------------- */

#define MEIZU_FLASH_MAX_DEV		4
#define MEIZU_FLASH_MAX_LEVEL		300	/* ROM 0x12c */

struct meizu_flash {
	struct cam_flash_ctrl *fctrl;
	struct thermal_cooling_device *cdev;
	unsigned long cur_state;
	unsigned long max_state;
	bool valid;
};

static struct meizu_flash meizu_flashes[MEIZU_FLASH_MAX_DEV];

static struct meizu_flash *meizu_flash_from_cdev(
	struct thermal_cooling_device *cdev)
{
	int i;

	for (i = 0; i < MEIZU_FLASH_MAX_DEV; i++)
		if (meizu_flashes[i].cdev == cdev)
			return &meizu_flashes[i];
	return NULL;
}

/* ROM flash_cdev_get_max_cur() 0x1871c0, flash_cdev_get_cur() 0x187148 */
static int meizu_flash_get_max_state(struct thermal_cooling_device *cdev,
				     unsigned long *state)
{
	struct meizu_flash *flash = meizu_flash_from_cdev(cdev);

	if (!flash || !flash->fctrl)
		return -EINVAL;
	*state = flash->max_state;
	return 0;
}

static int meizu_flash_get_cur_state(struct thermal_cooling_device *cdev,
				     unsigned long *state)
{
	struct meizu_flash *flash = meizu_flash_from_cdev(cdev);

	if (!flash || !flash->fctrl)
		return -EINVAL;
	*state = flash->cur_state;
	return 0;
}

/* ROM flash_cdev_set_cur() 0x186ff8 */
static int meizu_flash_set_cur_state(struct thermal_cooling_device *cdev,
				     unsigned long state)
{
	struct meizu_flash *flash = meizu_flash_from_cdev(cdev);
	struct cam_flash_ctrl *fctrl;

	if (!flash || !flash->fctrl)
		return -EINVAL;
	if (state > flash->max_state)
		return -EINVAL;

	fctrl = flash->fctrl;
	flash->cur_state = state;

	if (fctrl->switch_trigger && !state)
		cam_res_mgr_led_trigger_event(fctrl->switch_trigger, LED_OFF);
	else if (fctrl->flash_trigger[0])
		cam_res_mgr_led_trigger_event(fctrl->flash_trigger[0],
					      (enum led_brightness)state);

	return 0;
}

static const struct thermal_cooling_device_ops meizu_flash_cdev_ops = {
	.get_max_state = meizu_flash_get_max_state,
	.get_cur_state = meizu_flash_get_cur_state,
	.set_cur_state = meizu_flash_set_cur_state,
};

static struct meizu_flash *meizu_flash_from_dev(struct device *dev)
{
	int i;

	for (i = 0; i < MEIZU_FLASH_MAX_DEV; i++)
		if (meizu_flashes[i].fctrl &&
		    meizu_flashes[i].fctrl->soc_info.dev == dev)
			return &meizu_flashes[i];
	return NULL;
}

/*
 * ROM 0x1830ac: the show callback of both flash attributes is an empty
 * function returning 0 (`mov x0, xzr; ret`) -> LEGIT-STUB.
 */
static ssize_t meizu_flash_show(struct device *dev,
				struct device_attribute *attr, char *buf)
{
	return 0;
}

/* ROM store_meizu_flash() 0x1830b8: sscanf(buf, "%d %d %d", ...) + LED events */
static ssize_t meizu_flash_store(struct device *dev,
				 struct device_attribute *attr,
				 const char *buf, size_t count)
{
	struct meizu_flash *flash = meizu_flash_from_dev(dev);
	struct cam_flash_ctrl *fctrl;
	int enable = 0, index = 0, value = 0;

	if (!flash || !flash->fctrl)
		return -EINVAL;
	if (sscanf(buf, "%d %d %d", &enable, &index, &value) != 3)
		return -EINVAL;

	fctrl = flash->fctrl;
	if (fctrl->switch_trigger)
		cam_res_mgr_led_trigger_event(fctrl->switch_trigger, LED_OFF);

	if (index < 0 || index >= CAM_FLASH_MAX_LED_TRIGGERS)
		return -EINVAL;

	if (enable) {
		if (fctrl->flash_trigger[index])
			cam_res_mgr_led_trigger_event(fctrl->flash_trigger[index],
						      (enum led_brightness)value);
	} else if (fctrl->torch_trigger[index]) {
		cam_res_mgr_led_trigger_event(fctrl->torch_trigger[index],
					      (enum led_brightness)value);
	}

	if (fctrl->switch_trigger)
		cam_res_mgr_led_trigger_event(fctrl->switch_trigger,
					      enable ? LED_ON : LED_OFF);

	return count;
}

static DEVICE_ATTR(flash, 0664, meizu_flash_show, meizu_flash_store);
static DEVICE_ATTR(flash_all, 0664, meizu_flash_show, meizu_flash_store);

/*
 * ROM 0x182d88..0x182e64: thermal_of_cooling_device_register(of_node,
 * "flash-thermal", fctrl, &flash_cdev_ops) + two device files + sysfslink
 * "flash" (.rodata.str1.1+0x2f33e), only for soc_info.index == 0.
 */
int meizu_cam_flash_bind(struct device *dev, struct cam_flash_ctrl *fctrl,
			 u32 index)
{
	static char flash_link_name[] = "flash";
	struct meizu_flash *flash = NULL;
	int rc;
	int i;

	if (index != 0 || !fctrl)
		return 0;

	for (i = 0; i < MEIZU_FLASH_MAX_DEV; i++) {
		if (!meizu_flashes[i].valid) {
			flash = &meizu_flashes[i];
			break;
		}
	}
	if (!flash)
		return -ENOSPC;

	flash->fctrl = fctrl;
	flash->max_state = MEIZU_FLASH_MAX_LEVEL;

	flash->cdev = thermal_of_cooling_device_register(
		fctrl->of_node, "flash-thermal", flash,
		&meizu_flash_cdev_ops);
	if (IS_ERR_OR_NULL(flash->cdev)) {
		rc = IS_ERR(flash->cdev) ? PTR_ERR(flash->cdev) : -ENODEV;
		CAM_ERR(CAM_UTIL, "flash cooling device register failed rc=%d", rc);
		flash->cdev = NULL;
	}

	rc = device_create_file(dev, &dev_attr_flash);
	if (rc)
		CAM_ERR(CAM_UTIL, "flash device_create_file fail rc=%d", rc);
	rc = device_create_file(dev, &dev_attr_flash_all);
	if (rc)
		CAM_ERR(CAM_UTIL, "flash_all device_create_file fail rc=%d", rc);

	meizu_sysfslink_register_name(dev, flash_link_name);
	flash->valid = true;

	return rc;
}

/* ------------------------------------------------------------------------- */
/* Sensor: camera0_otp_read attribute (udelay + i2c + partition)             */
/* ------------------------------------------------------------------------- */

#define MEIZU_SENSOR_MAX_DEV	8

struct meizu_sensor {
	struct camera_io_master *io;
	u32 index;
	bool valid;
};

static struct meizu_sensor meizu_sensors[MEIZU_SENSOR_MAX_DEV];
static DEFINE_MUTEX(meizu_sensor_lock);

static struct meizu_sensor *meizu_sensor_from_dev(struct device *dev,
						  u32 index)
{
	int i;

	for (i = 0; i < MEIZU_SENSOR_MAX_DEV; i++)
		if (meizu_sensors[i].valid && meizu_sensors[i].index == index &&
		    meizu_sensors[i].io)
			return &meizu_sensors[i];
	(void)dev;
	return NULL;
}

/*
 * ROM sensor_i2c_read_show() 0x16b978.  Same sequence of external effects:
 * vzalloc, udelay(2000), i2c read of register 4, udelay(1000), calibration
 * partition read, formatted output.  The exact printk text is not reproduced.
 */
static ssize_t meizu_sensor_otp_show(struct device *dev,
				     struct device_attribute *attr, char *buf)
{
	struct meizu_sensor *sensor = meizu_sensor_from_dev(dev, 0);
	u8 *cache;
	u32 id = 0;
	int n = 0;
	int rc;

	if (!sensor)
		return -ENODEV;

	cache = vzalloc(4096);
	if (!cache)
		return -ENOMEM;

	/* ROM 0x16ba28: __const_udelay(0x8312b0) == udelay(2000) */
	udelay(2000);
	rc = camera_io_dev_read(sensor->io, 4, &id,
				CAMERA_SENSOR_I2C_TYPE_WORD,
				CAMERA_SENSOR_I2C_TYPE_WORD, true);
	/* ROM 0x16ba84: __const_udelay(0x418958) == udelay(1000) */
	udelay(1000);

	if (rc) {
		n = sprintf(buf, "sensor i2c read fail %d", rc);
		goto out;
	}

	n += sprintf(buf + n, "sensor id 0x%x\n", id);

	rc = meizu_cam_partition_read(sensor->index, cache,
				      MEIZU_CAM_META_SIZE);
	if (!rc)
		n += sprintf(buf + n, "otp %*ph\n", 16, cache);

out:
	vfree(cache);
	return n;
}

/* ROM sensor_i2c_write_store() 0x16bdd0 */
static ssize_t meizu_sensor_otp_store(struct device *dev,
				      struct device_attribute *attr,
				      const char *buf, size_t count)
{
	struct meizu_sensor *sensor = meizu_sensor_from_dev(dev, 0);
	unsigned int reg, value;
	int rc;

	if (!sensor)
		return -ENODEV;
	if (sscanf(buf, "%x %x", &reg, &value) != 2)
		return -EINVAL;

	rc = meizu_cam_write_word(sensor->io, reg, (u16)value);
	if (rc)
		return rc;

	return count;
}

static DEVICE_ATTR(camera0_otp_read, 0664, meizu_sensor_otp_show,
		   meizu_sensor_otp_store);

/* ROM 0x16b6f0..0x16b744, sysfslink "cam0_read" (.rodata.str1.1+0x4322d) */
int meizu_cam_sensor_bind(struct device *dev, struct camera_io_master *io,
			  u32 index)
{
	static char sensor_link_name[] = "cam0_read";
	struct meizu_sensor *sensor = NULL;
	int rc = 0;
	int i;

	if (index != 0)
		return 0;

	for (i = 0; i < MEIZU_SENSOR_MAX_DEV; i++) {
		if (!meizu_sensors[i].valid) {
			sensor = &meizu_sensors[i];
			break;
		}
	}
	if (!sensor)
		return -ENOSPC;

	rc = device_create_file(dev, &dev_attr_camera0_otp_read);
	if (rc)
		CAM_ERR(CAM_UTIL, "camera0_otp_read create file fail rc=%d", rc);

	sensor->io = io;
	sensor->index = index;
	sensor->valid = true;

	meizu_sysfslink_register_name(dev, sensor_link_name);
	return rc;
}

/* ------------------------------------------------------------------------- */
/* EEPROM: per-camera calibration device attributes + sysfslink               */
/* ------------------------------------------------------------------------- */

#define MEIZU_EEPROM_ATTRS	6

struct meizu_eeprom {
	struct device *dev;
	struct camera_io_master *io;
	u32 index;
	bool update_enable;
	bool valid;
};

static struct meizu_eeprom meizu_eeproms[MEIZU_CAM_MAX_DEV];
static DEFINE_MUTEX(meizu_eeprom_lock);

static struct meizu_eeprom *meizu_eeprom_from_dev(struct device *dev)
{
	int i;

	for (i = 0; i < MEIZU_CAM_MAX_DEV; i++)
		if (meizu_eeproms[i].valid && meizu_eeproms[i].dev == dev)
			return &meizu_eeproms[i];
	return NULL;
}

static int meizu_eeprom_read_meta(u32 index, u8 *meta)
{
	return meizu_cam_partition_read(index, meta, MEIZU_CAM_META_SIZE);
}

/* ROM show_cam_otp() 0x189b8c */
static ssize_t meizu_cam_otp_show(struct device *dev,
				  struct device_attribute *attr, char *buf)
{
	struct meizu_eeprom *eeprom = meizu_eeprom_from_dev(dev);
	u8 meta[MEIZU_CAM_META_SIZE];
	int rc;

	if (!eeprom)
		return -ENODEV;

	rc = meizu_eeprom_read_meta(eeprom->index, meta);
	if (rc)
		return rc;

	if (meta[MEIZU_CAM_META_RELOAD_OFFSET])
		return sprintf(buf, "result=fail\n");

	return sprintf(buf, "otp length %u id %*ph\n",
		       meta[MEIZU_CAM_META_LENGTH_OFFSET] |
		       (meta[MEIZU_CAM_META_LENGTH_OFFSET + 1] << 8),
		       MEIZU_CAM_ID_SIZE,
		       meta + MEIZU_CAM_ID_OFFSET);
}

/* ROM show_actuator_info() @0x189c94 (0x150 B):
 *  private = dev->driver_data (e_ctrl); private+0x6c = soc_info.index
 *  (DT cell-index); private+0xf10 = vzalloc'ed OTP buffer
 *  (e_ctrl->cal_data.mapdata), NULL until cam_eeprom_driver_cmd allocates it
 *  under e_ctrl->eeprom_mutex, and vfree'd on error/shutdown.  The show path
 *  holds no mutex, so use READ_ONCE (kernel lockless-read convention) for the
 *  buffer-state read.  No I2C access; gate on real OTP state, not the
 *  "eeprom-name" DT property (necessary, but not equivalent).
 *  ROM show_focus_info() @0x189df4 is separate and left unchanged.
 */
static const struct {
	u8 code;
	const char *name;
} meizu_actuator_names[] = {
	{ 0x00, "AF-AK7375C" },
	{ 0x01, "AF-DW9800W" },
	{ 0x02, "FF" },
	{ 0x03, "AF-BU64297GWZ" },
	{ 0x04, "FF" },
};

static ssize_t meizu_actuator_info_show(struct device *dev,
					struct device_attribute *attr,
					char *buf)
{
	struct meizu_eeprom *eeprom = meizu_eeprom_from_dev(dev);
	struct cam_eeprom_ctrl_t *e_ctrl;
	const char *name = NULL;
	int i;

	if (!eeprom || !eeprom->io)
		return sysfs_emit(buf, "null\n");

	/* eeprom->io == &e_ctrl->io_master_info (set by meizu_cam_eeprom_bind). */
	e_ctrl = container_of(eeprom->io, struct cam_eeprom_ctrl_t,
			      io_master_info);
	if (!READ_ONCE(e_ctrl->cal_data.mapdata))
		return sysfs_emit(buf, "null\n");

	for (i = 0; i < ARRAY_SIZE(meizu_actuator_names); i++) {
		if (eeprom->index == meizu_actuator_names[i].code) {
			name = meizu_actuator_names[i].name;
			break;
		}
	}
	if (!name)
		return sysfs_emit(buf, "\n");

	return sysfs_emit(buf, "%s\n", name);
}

static ssize_t meizu_focus_info_show(struct device *dev,
				     struct device_attribute *attr, char *buf)
{
	struct meizu_eeprom *eeprom = meizu_eeprom_from_dev(dev);
	u16 pos = 0;
	int rc;

	if (!eeprom || !eeprom->io)
		return -ENODEV;

	rc = meizu_cam_read_word(eeprom->io, MEIZU_ACT_REG_POS, &pos);
	if (rc)
		return rc;

	return sprintf(buf, "focus_info: %d\n", (s16)pos);
}

/* ROM is_need_reload_eeprom() 0x18b0a0: partition metadata vs i2c identity */
static ssize_t meizu_cam_cal_check_show(struct device *dev,
					struct device_attribute *attr,
					char *buf)
{
	struct meizu_eeprom *eeprom = meizu_eeprom_from_dev(dev);
	u8 meta[MEIZU_CAM_META_SIZE];
	u8 identity[40];
	int rc;

	if (!eeprom || !eeprom->io)
		return -ENODEV;

	rc = meizu_eeprom_read_meta(eeprom->index, meta);
	if (rc)
		return rc;

	rc = camera_io_dev_read_seq(eeprom->io, 0, identity,
				    CAMERA_SENSOR_I2C_TYPE_BYTE,
				    CAMERA_SENSOR_I2C_TYPE_BYTE,
				    sizeof(identity));
	if (rc)
		return rc;

	if (!memcmp(meta + MEIZU_CAM_ID_OFFSET,
		    identity + MEIZU_CAM_ID_OFFSET, MEIZU_CAM_ID_SIZE))
		return sprintf(buf, "result=pass\n");

	return sprintf(buf, "result=fail\n");
}

/* ROM show_module_info() 0x18a3bc: stpcpy() based string assembly */
static ssize_t meizu_module_info_show(struct device *dev,
				      struct device_attribute *attr, char *buf)
{
	struct meizu_eeprom *eeprom = meizu_eeprom_from_dev(dev);
	u8 meta[MEIZU_CAM_META_SIZE];
	char id[MEIZU_CAM_ID_SIZE + 1];
	char *p = buf;
	int rc;
	int i;

	if (!eeprom)
		return -ENODEV;

	rc = meizu_eeprom_read_meta(eeprom->index, meta);
	if (rc)
		return rc;

	for (i = 0; i < MEIZU_CAM_ID_SIZE; i++) {
		u8 c = meta[MEIZU_CAM_ID_OFFSET + i];

		id[i] = (c >= 0x20 && c < 0x7f) ? c : '.';
	}
	id[MEIZU_CAM_ID_SIZE] = '\0';

	p = stpcpy(p, "module_info: ");
	p = stpcpy(p, id);
	p = stpcpy(p, "\n");

	return p - buf;
}

/* ROM show_update_enable() 0x18a59c */
static ssize_t meizu_update_enable_show(struct device *dev,
					struct device_attribute *attr,
					char *buf)
{
	struct meizu_eeprom *eeprom = meizu_eeprom_from_dev(dev);

	if (!eeprom)
		return -ENODEV;

	return sprintf(buf, "update_enable=%d\n", eeprom->update_enable);
}

static ssize_t meizu_update_enable_store(struct device *dev,
					 struct device_attribute *attr,
					 const char *buf, size_t count)
{
	struct meizu_eeprom *eeprom = meizu_eeprom_from_dev(dev);
	int value;

	if (!eeprom)
		return -ENODEV;
	if (sscanf(buf, "%d", &value) != 1)
		return -EINVAL;

	mutex_lock(&meizu_eeprom_lock);
	eeprom->update_enable = !!value;
	mutex_unlock(&meizu_eeprom_lock);

	return count;
}

/* ROM .data+0x859a0..0x85be0 (names: cam_otp, actuator_info, focus_info,
 * cam_cal_check, module_info, update_enable), all mode 0664.
 */
static DEVICE_ATTR(cam_otp, 0664, meizu_cam_otp_show, NULL);
static DEVICE_ATTR(actuator_info, 0664, meizu_actuator_info_show, NULL);
static DEVICE_ATTR(focus_info, 0664, meizu_focus_info_show, NULL);
static DEVICE_ATTR(cam_cal_check, 0664, meizu_cam_cal_check_show, NULL);
static DEVICE_ATTR(module_info, 0664, meizu_module_info_show, NULL);
static DEVICE_ATTR(update_enable, 0664, meizu_update_enable_show,
		   meizu_update_enable_store);

static struct device_attribute * const meizu_eeprom_attrs[MEIZU_EEPROM_ATTRS] = {
	&dev_attr_cam_otp,
	&dev_attr_actuator_info,
	&dev_attr_focus_info,
	&dev_attr_cam_cal_check,
	&dev_attr_module_info,
	&dev_attr_update_enable,
};

/*
 * ROM meizu_create_eeprom_dev() 0x1891b8 (18 device files across the three
 * camera slots; the six above are the ones whose data source is recoverable).
 */
int meizu_cam_eeprom_bind(struct device *dev, struct camera_io_master *io,
			  u32 index)
{
	static char * const link_names[] = {
		"rcam_otp", "fcam_otp", "rcam2_otp", "rcam3_otp", "tof_otp"
	};
	struct meizu_eeprom *eeprom = NULL;
	int rc = 0;
	int i;

	if (index >= ARRAY_SIZE(link_names))
		return -EINVAL;

	for (i = 0; i < MEIZU_CAM_MAX_DEV; i++) {
		if (!meizu_eeproms[i].valid) {
			eeprom = &meizu_eeproms[i];
			break;
		}
	}
	if (!eeprom)
		return -ENOSPC;

	eeprom->dev = dev;
	eeprom->io = io;
	eeprom->index = index;

	for (i = 0; i < MEIZU_EEPROM_ATTRS; i++) {
		rc = device_create_file(dev, meizu_eeprom_attrs[i]);
		if (rc)
			CAM_ERR(CAM_UTIL, "eeprom attr %s create fail rc=%d\n",
				meizu_eeprom_attrs[i]->attr.name, rc);
	}

	eeprom->valid = true;
	meizu_sysfslink_register_name(dev, link_names[index]);

	return rc;
}

/* ROM cam_eeprom_component_unbind() 0x15ab94 + meizu_delete_eeprom_dev() */
void meizu_cam_eeprom_unbind(struct device *dev, u32 index)
{
	static char * const link_names[] = {
		"rcam_otp", "fcam_otp", "rcam2_otp", "rcam3_otp", "tof_otp"
	};
	int i;

	if (index < ARRAY_SIZE(link_names))
		meizu_sysfslink_remove_name(link_names[index]);

	mutex_lock(&meizu_eeprom_lock);
	for (i = 0; i < MEIZU_CAM_MAX_DEV; i++) {
		if (meizu_eeproms[i].valid && meizu_eeproms[i].dev == dev) {
			meizu_eeproms[i].valid = false;
			meizu_eeproms[i].dev = NULL;
			meizu_eeproms[i].io = NULL;
			break;
		}
	}
	mutex_unlock(&meizu_eeprom_lock);

	for (i = 0; i < MEIZU_EEPROM_ATTRS; i++)
		device_remove_file(dev, meizu_eeprom_attrs[i]);
}

/* ------------------------------------------------------------------------- */
/* OIS: sysfslink only (ROM 0x161968..0x161980)                              */
/* ------------------------------------------------------------------------- */

int meizu_cam_ois_bind(struct device *dev, u32 index)
{
	static char ois_link_name[] = "ois";

	(void)index;
	return meizu_sysfslink_register_name(dev, ois_link_name);
}
