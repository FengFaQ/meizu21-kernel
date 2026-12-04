// SPDX-License-Identifier: GPL-2.0-only
/*
 * AWINIC AW20072 LED driver for the Meizu notification ring.
 *
 * Reconstructed from the Flyme 6.1.25 vendor module.  The hardware is a
 * 16-LED RGB matrix driven through an I2C register page interface.  The
 * driver exposes the ring both as a LED class device (sysfs attributes) and,
 * when the DT has no child node, as a misc character device with the raw I2C
 * ioctl interface used by the Meizu userspace LED service.
 */

#include <linux/delay.h>
#include <linux/device.h>
#include <linux/firmware.h>
#include <linux/fs.h>
#include <linux/gpio.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/i2c-dev.h>
#include <linux/leds.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/of_gpio.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/sysfs.h>
#include <linux/uaccess.h>
#include <linux/workqueue.h>

#define AW20072_REG_PAGE		0xf0
#define AW20072_REG_ID			0x00
#define AW20072_CHIP_ID			0x18

#define AW20072_PAGE_CONTROL		0xc0
#define AW20072_PAGE_COLOR		0xc1
#define AW20072_PAGE_BRIGHTNESS		0xc2
#define AW20072_PAGE_DIMMING		0xc4

#define AW20072_LED_COUNT		16
#define AW20072_CHANNELS		(AW20072_LED_COUNT * 3)
#define AW20072_BRIGHTNESS_MAX		0x3f
#define AW20072_EFFECT_COUNT		17
#define AW20072_EFFECT_MAX		18
#define AW20072_IMAX_COUNT		16
#define AW20072_IMAX_MAX		0x0f

#define AW20072_CFG_NAME_LEN		64
#define AW20072_IMAX_NAME_LEN		32
#define AW20072_MAX_I2C_MSGS		42

struct aw20072_breath_map {
	u32 index;
	u8 red;
	u8 green;
	u8 blue;
	u8 pad;
};

struct aw20072 {
	struct i2c_client *client;
	struct device *dev;
	struct led_classdev cdev;
	struct work_struct brightness_work;
	struct mutex cfg_lock;
	int reset_gpio;
	int irq_gpio;
	u8 flags;
	u32 imax;
	u8 effect;
	u32 rgbcolor;
	u32 rgbbrightness;
	bool led_on_flag;
	bool misc_registered;
	bool led_registered;
};

static struct i2c_client *g_aw20072_client;
static int i2c_log_flag;

static irqreturn_t aw20072_irq(int irq, void *data);

/*
 * Register visibility bitmap used by the "reg" sysfs attribute.  Bit 0 means
 * the register may be read through the debug attribute.
 */
static const u8 aw20072_reg_access[256] = {
	0x01, 0x03, 0x03, 0x03, 0x02, 0x03, 0x00, 0x00,
	0x00, 0x03, 0x03, 0x01, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x02,
	0x02, 0x02, 0x02, 0x02, 0x02, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x03, 0x03, 0x03, 0x03, 0x03,
	0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03,
	0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03,
	0x03, 0x03, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

/*
 * Logical LED number to physical RGB register triplet.  This permutation is
 * part of the factory userspace ABI; entry 0 is unused.
 */
static const struct aw20072_breath_map breathlight_arrange[AW20072_EFFECT_COUNT] = {
	{ 0,  0x00, 0x00, 0x00 },
	{ 1,  0x1e, 0x1f, 0x20 },
	{ 2,  0x21, 0x22, 0x23 },
	{ 3,  0x24, 0x25, 0x26 },
	{ 4,  0x27, 0x28, 0x29 },
	{ 5,  0x2a, 0x2b, 0x2c },
	{ 6,  0x2d, 0x2e, 0x2f },
	{ 7,  0x00, 0x01, 0x02 },
	{ 8,  0x03, 0x04, 0x05 },
	{ 9,  0x06, 0x07, 0x08 },
	{ 10, 0x09, 0x0a, 0x0b },
	{ 11, 0x0c, 0x0d, 0x0e },
	{ 12, 0x0f, 0x10, 0x11 },
	{ 13, 0x12, 0x13, 0x14 },
	{ 14, 0x15, 0x16, 0x17 },
	{ 15, 0x18, 0x19, 0x1a },
	{ 16, 0x1b, 0x1c, 0x1d },
};

static const char aw20072_cfg_name[AW20072_EFFECT_COUNT][AW20072_CFG_NAME_LEN] = {
	"aw20072_cfg_led_off.bin",
	"aw20072_led_white_on.bin",
	"aw20072_led_red_on.bin",
	"aw20072_led_green_on.bin",
	"aw20072_led_blue_on.bin",
	"aw20072_led_half_white_on.bin",
	"aw20072_led_breath_white.bin",
	"aw20072_led_breath_red.bin",
	"aw20072_led_breath_green.bin",
	"aw20072_led_breath_blue.bin",
	"aw20072_led_breath_orange.bin",
	"aw20072_led_breath_yellow.bin",
	"aw20072_led_breath_pink.bin",
	"aw20072_led_breath_tender_green.bin",
	"aw20072_led_breath_cyan.bin",
	"aw20072_led_breath_purple.bin",
	"test.bin",
};

static const char aw20072_imax_name[AW20072_IMAX_COUNT][AW20072_IMAX_NAME_LEN] = {
	"AW20072_IMAX_10mA",
	"AW20072_IMAX_20mA",
	"AW20072_IMAX_30mA",
	"AW20072_IMAX_40mA",
	"AW20072_IMAX_60mA",
	"AW20072_IMAX_80mA",
	"AW20072_IMAX_120mA",
	"AW20072_IMAX_160mA",
	"AW20072_IMAX_3P3mA",
	"AW20072_IMAX_6P7mA",
	"AW20072_IMAX_10P0mA",
	"AW20072_IMAX_13P3mA",
	"AW20072_IMAX_20P0mA",
	"AW20072_IMAX_26P7mA",
	"AW20072_IMAX_40P0mA",
	"AW20072_IMAX_53P3mA",
};

static int aw20072_i2c_write(struct aw20072 *aw, u8 reg, u8 value)
{
	int ret;

	ret = i2c_smbus_write_byte_data(aw->client, reg, value);
	if (ret < 0) {
		pr_err("3[%s][%04d]%s: i2c_write cnt=%d error=%d\n",
		       "aw20072_led", 0, "aw20072_i2c_write", 0, ret);
		msleep(1);
		ret = i2c_smbus_write_byte_data(aw->client, reg, value);
		if (ret < 0) {
			pr_err("3[%s][%04d]%s: i2c_write cnt=%d error=%d\n",
			       "aw20072_led", 0, "aw20072_i2c_write", 1, ret);
			msleep(1);
			return ret;
		}
	}

	if (i2c_log_flag)
		pr_info("3[%s][%04d]%s: i2c write succeed ! reg_addr[0x%02x]  reg_data[0x%02x]\n",
			"aw20072_led", 0, "aw20072_i2c_write", reg, value);
	return ret;
}

static int aw20072_i2c_read(struct aw20072 *aw, u8 reg, u8 *value)
{
	int ret;

	ret = i2c_smbus_read_byte_data(aw->client, reg);
	if (ret < 0) {
		pr_err("3[%s][%04d]%s: i2c_read cnt=%d error=%d\n",
		       "aw20072_led", 0, "aw20072_i2c_read", 0, ret);
		msleep(1);
		ret = i2c_smbus_read_byte_data(aw->client, reg);
		if (ret < 0) {
			pr_err("3[%s][%04d]%s: i2c_read cnt=%d error=%d\n",
			       "aw20072_led", 0, "aw20072_i2c_read", 1, ret);
			msleep(1);
			return ret;
		}
	}

	*value = (u8)ret;
	if (i2c_log_flag)
		pr_info("3[%s][%04d]%s: i2c read succeed ! reg_addr[0x%02x]  reg_data[0x%02x]\n",
			"aw20072_led", 0, "aw20072_i2c_read", reg, *value);
	return ret;
}

static void aw20072_hw_reset(struct aw20072 *aw)
{
	pr_info("3[%s][%04d]%s: enter\n",
		"aw20072_led", 0, "aw20072_hw_reset");

	if (!aw)
		return;
	if (!gpio_is_valid(aw->reset_gpio)) {
		dev_err(aw->dev,
			"%s: no reset gpio provided, will not HW reset device\n",
			"aw20072_hw_reset");
		return;
	}

	gpiod_set_raw_value_cansleep(gpio_to_desc(aw->reset_gpio), 0);
	msleep(1);
	gpiod_set_raw_value_cansleep(gpio_to_desc(aw->reset_gpio), 1);
	usleep_range(2000, 2500);

	pr_info("3[%s][%04d]%s: enter out\n",
		"aw20072_led", 0, "aw20072_hw_reset");
}

static int aw20072_light_off(struct aw20072 *aw)
{
	int reg;

	aw20072_i2c_write(aw, AW20072_REG_PAGE, AW20072_PAGE_CONTROL);
	aw20072_i2c_write(aw, 0x02, 0x01);
	msleep(2);
	aw20072_i2c_write(aw, 0x03, 0x00);
	for (reg = 0x31; reg <= 0x3c; reg++)
		aw20072_i2c_write(aw, reg, 0x00);
	aw20072_i2c_write(aw, 0x80, 0x05);
	aw20072_i2c_write(aw, 0x01, 0x00);
	msleep(10);
	aw->led_on_flag = false;
	return 0;
}

static void aw20072_brightness_work(struct work_struct *work)
{
	struct aw20072 *aw = container_of(work, struct aw20072,
					  brightness_work);
	enum led_brightness brightness = aw->cdev.brightness;
	enum led_brightness max = aw->cdev.max_brightness;
	int reg;

	if (brightness > max)
		brightness = max;

	aw20072_i2c_write(aw, AW20072_REG_PAGE, AW20072_PAGE_CONTROL);
	if (brightness) {
		aw20072_i2c_write(aw, 0x01, 0x00);
		aw20072_i2c_write(aw, AW20072_REG_PAGE,
				  AW20072_PAGE_DIMMING);
		for (reg = 0; reg < 0x8e; reg += 2)
			aw20072_i2c_write(aw, reg, AW20072_BRIGHTNESS_MAX);
		aw20072_i2c_write(aw, AW20072_REG_PAGE,
				  AW20072_PAGE_DIMMING);
		for (reg = 1; reg < 0x8e; reg += 2)
			aw20072_i2c_write(aw, reg, brightness);
	} else {
		aw20072_i2c_write(aw, AW20072_REG_PAGE,
				  AW20072_PAGE_DIMMING);
		for (reg = 0; reg < 0x8e; reg += 2)
			aw20072_i2c_write(aw, reg, 0x00);
		aw20072_i2c_write(aw, AW20072_REG_PAGE,
				  AW20072_PAGE_DIMMING);
		for (reg = 1; reg < 0x8e; reg += 2)
			aw20072_i2c_write(aw, reg, 0x00);
		aw20072_i2c_write(aw, AW20072_REG_PAGE,
				  AW20072_PAGE_CONTROL);
		aw20072_i2c_write(aw, 0x01, 0x80);
	}
}

static void aw20072_set_brightness(struct led_classdev *cdev,
				   enum led_brightness value)
{
	struct aw20072 *aw = container_of(cdev, struct aw20072, cdev);

	cdev->brightness = value;
	queue_work(system_wq, &aw->brightness_work);
}

static int aw20072_setup_page(struct aw20072 *aw, u8 page)
{
	aw20072_i2c_write(aw, AW20072_REG_PAGE, AW20072_PAGE_CONTROL);
	aw20072_i2c_write(aw, 0x02, 0x01);
	msleep(2);
	aw20072_i2c_write(aw, 0x03, 0x08);
	aw20072_i2c_write(aw, 0x80, 0x05);
	aw20072_i2c_write(aw, 0x01, 0x00);
	aw20072_i2c_write(aw, AW20072_REG_PAGE, page);
	return 0;
}

static ssize_t aw20072_reg_show(struct device *dev,
				struct device_attribute *attr, char *buf)
{
	struct led_classdev *cdev = dev_get_drvdata(dev);
	struct aw20072 *aw = container_of(cdev, struct aw20072, cdev);
	size_t len = 0;
	int reg;

	aw20072_i2c_write(aw, AW20072_REG_PAGE, AW20072_PAGE_CONTROL);
	for (reg = 0; reg < 256; reg++) {
		u8 value = 0;

		if (!(aw20072_reg_access[reg] & 0x01))
			continue;
		aw20072_i2c_read(aw, reg, &value);
		len += scnprintf(buf + len, PAGE_SIZE - len,
				 "reg:0x%02x=0x%02x\n", reg, value);
	}
	return len;
}

static ssize_t aw20072_reg_store(struct device *dev,
				 struct device_attribute *attr,
				 const char *buf, size_t count)
{
	struct led_classdev *cdev = dev_get_drvdata(dev);
	struct aw20072 *aw = container_of(cdev, struct aw20072, cdev);
	unsigned int reg;
	unsigned int value;

	if (sscanf(buf, "%x %x", &reg, &value) == 2)
		aw20072_i2c_write(aw, reg, value);
	return count;
}
static DEVICE_ATTR(reg, 0664, aw20072_reg_show, aw20072_reg_store);

static ssize_t aw20072_hwen_show(struct device *dev,
				 struct device_attribute *attr, char *buf)
{
	struct led_classdev *cdev = dev_get_drvdata(dev);
	struct aw20072 *aw = container_of(cdev, struct aw20072, cdev);
	int value = -1;

	if (gpio_is_valid(aw->reset_gpio))
		value = gpiod_get_raw_value(gpio_to_desc(aw->reset_gpio));
	return scnprintf(buf, PAGE_SIZE, "hwen=%d\n", value);
}

static ssize_t aw20072_hwen_store(struct device *dev,
				  struct device_attribute *attr,
				  const char *buf, size_t count)
{
	struct led_classdev *cdev = dev_get_drvdata(dev);
	struct aw20072 *aw = container_of(cdev, struct aw20072, cdev);
	int value;

	if (sscanf(buf, "%d", &value) != 1)
		return count;

	if (value == 1) {
		aw20072_hw_reset(aw);
	} else if (value == 0) {
		if (gpio_is_valid(aw->reset_gpio)) {
			gpiod_set_raw_value_cansleep(
				gpio_to_desc(aw->reset_gpio), 0);
			msleep(1);
		} else {
			dev_err(aw->dev, "%s: rst request failed\n",
				"aw20072_hwen_store");
		}
	}
	return count;
}
static DEVICE_ATTR(hwen, 0664, aw20072_hwen_show, aw20072_hwen_store);

static ssize_t aw20072_effect_show(struct device *dev,
				   struct device_attribute *attr, char *buf)
{
	struct led_classdev *cdev = dev_get_drvdata(dev);
	struct aw20072 *aw = container_of(cdev, struct aw20072, cdev);
	size_t len = 0;
	int i;

	for (i = 0; i < AW20072_EFFECT_COUNT; i++)
		len += scnprintf(buf + len, PAGE_SIZE - len,
				 "cfg[%d] = %s\n", i, aw20072_cfg_name[i]);
	if (aw->effect < AW20072_EFFECT_COUNT)
		len += scnprintf(buf + len, PAGE_SIZE - len,
				 "current cfg = %s\n",
				 aw20072_cfg_name[aw->effect]);
	return len;
}

static void aw20072_cfg_loaded(const struct firmware *fw, void *context);

static ssize_t aw20072_effect_store(struct device *dev,
				    struct device_attribute *attr,
				    const char *buf, size_t count)
{
	struct led_classdev *cdev = dev_get_drvdata(dev);
	struct aw20072 *aw = container_of(cdev, struct aw20072, cdev);
	unsigned int effect;

	if (sscanf(buf, "%d", &effect) != 1)
		return count;

	aw->effect = (u8)effect;
	if (effect == 0)
		aw->led_on_flag = false;

	dev_info(aw->dev, "3[%s][%04d]%s: effect cfg name= [%s]\n",
		 "aw20072_led", 0, "aw20072_effect_store",
		 effect < AW20072_EFFECT_COUNT ?
		 aw20072_cfg_name[effect] : "undefined");

	if (effect >= AW20072_EFFECT_COUNT) {
		pr_err("3[%s][%04d]%s: effect %d over s value, Undefined is effect!!\n",
		       "aw20072_led", 0, "aw20072_effect_store", effect);
		return count;
	}

	dev_info(aw->dev, "3[%s][%04d]%s: breathlight effect name: [%s]\n",
		 "aw20072_led", 0, "aw20072_effect_store",
		 aw20072_cfg_name[effect]);

	request_firmware_nowait(THIS_MODULE, true, aw20072_cfg_name[effect],
				aw->dev, GFP_KERNEL, aw, aw20072_cfg_loaded);
	return count;
}
static DEVICE_ATTR(effect, 0664, aw20072_effect_show, aw20072_effect_store);

static void aw20072_cfg_loaded(const struct firmware *fw, void *context)
{
	struct aw20072 *aw = context;
	size_t offset;
	u8 page = 0;

	if (!fw) {
		dev_err(aw->dev, "3[%s][%04d]%s: failed to read %s\n",
			"aw20072_led", 0, "aw20072_cfg_loaded",
			aw20072_cfg_name[aw->effect]);
		return;
	}

	mutex_lock(&aw->cfg_lock);
	dev_info(aw->dev, "3[%s][%04d]%s: loaded %s - size: %zu\n",
		 "aw20072_led", 0, "aw20072_cfg_loaded",
		 aw20072_cfg_name[aw->effect], fw->size);

	if (!fw->data) {
		release_firmware(fw);
		mutex_unlock(&aw->cfg_lock);
		dev_info(aw->dev, "3[%s][%04d]%s: cfg update complete\n",
			 "aw20072_led", 0, "aw20072_cfg_loaded");
		return;
	}

	for (offset = 0; offset + 1 < fw->size; offset += 2) {
		u8 reg = fw->data[offset];
		u8 value = fw->data[offset + 1];

		aw20072_i2c_write(aw, reg, value);
		if (reg == AW20072_REG_PAGE)
			page = value;
		if (page == AW20072_PAGE_CONTROL && reg == 0x02 && value == 0x01)
			usleep_range(2000, 2500);
	}

	release_firmware(fw);
	mutex_unlock(&aw->cfg_lock);
	dev_info(aw->dev, "3[%s][%04d]%s: cfg update complete\n",
		 "aw20072_led", 0, "aw20072_cfg_loaded");
}

static ssize_t aw20072_imax_show(struct device *dev,
				 struct device_attribute *attr, char *buf)
{
	struct led_classdev *cdev = dev_get_drvdata(dev);
	struct aw20072 *aw = container_of(cdev, struct aw20072, cdev);
	size_t len = 0;
	int i;

	for (i = 0; i < AW20072_IMAX_COUNT; i++)
		len += scnprintf(buf + len, PAGE_SIZE - len,
				 "imax[%x] = %s\n", i, aw20072_imax_name[i]);
	if (aw->imax < AW20072_IMAX_COUNT)
		len += scnprintf(buf + len, PAGE_SIZE - len,
				 "current id = 0x%02x, imax = %s\n",
				 aw->imax, aw20072_imax_name[aw->imax]);
	return len;
}

static ssize_t aw20072_imax_store(struct device *dev,
				  struct device_attribute *attr,
				  const char *buf, size_t count)
{
	struct led_classdev *cdev = dev_get_drvdata(dev);
	struct aw20072 *aw = container_of(cdev, struct aw20072, cdev);
	unsigned int value;
	u8 regval;

	if (sscanf(buf, "%d", &value) != 1)
		return count;

	aw->imax = min(value, (unsigned int)AW20072_IMAX_MAX);
	aw20072_i2c_write(aw, AW20072_REG_PAGE, AW20072_PAGE_CONTROL);
	aw20072_i2c_read(aw, 0x03, &regval);
	regval = (regval & 0x0f) | (aw->imax << 4);
	aw20072_i2c_write(aw, 0x03, regval);
	return count;
}
static DEVICE_ATTR(imax, 0664, aw20072_imax_show, aw20072_imax_store);

static int aw20072_write_led_rgb(struct aw20072 *aw, int led, unsigned int rgb)
{
	int base;

	if (led < 0 || led >= AW20072_LED_COUNT)
		return -EINVAL;

	base = led * 3;
	aw20072_i2c_write(aw, base + 0,
			  (rgb >> 18) & 0x3f);
	aw20072_i2c_write(aw, base + 1,
			  (rgb >> 10) & 0x3f);
	aw20072_i2c_write(aw, base + 2,
			  (rgb >> 2) & 0x3f);
	return 0;
}

static ssize_t aw20072_rgbcolor_store(struct device *dev,
				      struct device_attribute *attr,
				      const char *buf, size_t count)
{
	struct led_classdev *cdev = dev_get_drvdata(dev);
	struct aw20072 *aw = container_of(cdev, struct aw20072, cdev);
	unsigned int led;
	unsigned int rgb;

	if (sscanf(buf, "%x %x", &led, &rgb) != 2)
		return count;
	if (led >= AW20072_LED_COUNT)
		return -EINVAL;

	aw20072_setup_page(aw, AW20072_PAGE_COLOR);
	aw20072_write_led_rgb(aw, led, rgb);
	return count;
}
static DEVICE_ATTR(rgbcolor, 0220, NULL, aw20072_rgbcolor_store);

static ssize_t aw20072_allrgbcolor_store(struct device *dev,
					 struct device_attribute *attr,
					 const char *buf, size_t count)
{
	struct led_classdev *cdev = dev_get_drvdata(dev);
	struct aw20072 *aw = container_of(cdev, struct aw20072, cdev);
	unsigned int rgb;
	int i;

	if (sscanf(buf, "%x", &rgb) != 1)
		return count;

	aw20072_setup_page(aw, AW20072_PAGE_COLOR);
	for (i = 0; i < AW20072_LED_COUNT; i++)
		aw20072_write_led_rgb(aw, i, rgb);
	return count;
}
static DEVICE_ATTR(allrgbcolor, 0220, NULL, aw20072_allrgbcolor_store);

static int aw20072_write_led_brightness(struct aw20072 *aw, int led,
					unsigned int rgb)
{
	int base;

	if (led < 0 || led >= AW20072_LED_COUNT)
		return -EINVAL;

	base = led * 3;
	aw20072_i2c_write(aw, base + 0, (rgb >> 16) & 0xff);
	aw20072_i2c_write(aw, base + 1, (rgb >> 8) & 0xff);
	aw20072_i2c_write(aw, base + 2, rgb & 0xff);
	return 0;
}

static ssize_t aw20072_rgbbrightness_store(struct device *dev,
					   struct device_attribute *attr,
					   const char *buf, size_t count)
{
	struct led_classdev *cdev = dev_get_drvdata(dev);
	struct aw20072 *aw = container_of(cdev, struct aw20072, cdev);
	unsigned int led;
	unsigned int rgb;

	if (sscanf(buf, "%x %x", &led, &rgb) != 2)
		return count;
	if (led >= AW20072_LED_COUNT)
		return -EINVAL;

	aw->rgbbrightness = rgb;
	aw20072_setup_page(aw, AW20072_PAGE_BRIGHTNESS);
	aw20072_write_led_brightness(aw, led, rgb);
	return count;
}
static DEVICE_ATTR(rgbbrightness, 0220, NULL, aw20072_rgbbrightness_store);

static ssize_t aw20072_allrgbbrightness_store(struct device *dev,
					      struct device_attribute *attr,
					      const char *buf, size_t count)
{
	struct led_classdev *cdev = dev_get_drvdata(dev);
	struct aw20072 *aw = container_of(cdev, struct aw20072, cdev);
	unsigned int rgb;
	int i;

	if (sscanf(buf, "%x", &rgb) != 1)
		return count;

	aw->rgbbrightness = rgb;
	aw20072_setup_page(aw, AW20072_PAGE_BRIGHTNESS);
	for (i = 0; i < AW20072_LED_COUNT; i++)
		aw20072_write_led_brightness(aw, i, rgb);
	return count;
}
static DEVICE_ATTR(allrgbbrightness, 0220, NULL, aw20072_allrgbbrightness_store);

static ssize_t aw20072_light_store(struct device *dev,
				   struct device_attribute *attr,
				   const char *buf, size_t count)
{
	struct led_classdev *cdev = dev_get_drvdata(dev);
	struct aw20072 *aw = container_of(cdev, struct aw20072, cdev);
	const struct aw20072_breath_map *map;
	unsigned int led;
	unsigned int brightness;
	unsigned int rgb;
	int reg;

	if (sscanf(buf, "%d %d %x", &led, &brightness, &rgb) != 3)
		return count;

	aw20072_light_off(aw);
	if (led > AW20072_LED_COUNT)
		led = AW20072_LED_COUNT;
	if (led == 0)
		return count;
	if (brightness >= 0x40)
		brightness = AW20072_BRIGHTNESS_MAX;
	if (brightness == 0)
		return count;
	map = &breathlight_arrange[led];

	aw20072_i2c_write(aw, AW20072_REG_PAGE, AW20072_PAGE_CONTROL);
	aw20072_i2c_write(aw, 0x02, 0x01);
	msleep(2);
	aw20072_i2c_write(aw, 0x03, 0x08);
	aw20072_i2c_write(aw, 0x80, 0x05);
	aw20072_i2c_write(aw, 0x01, 0x00);
	aw20072_i2c_write(aw, AW20072_REG_PAGE, AW20072_PAGE_COLOR);
	aw->led_on_flag = true;

	for (reg = 0; reg < AW20072_CHANNELS; reg++) {
		u8 value = 0;

		if (reg == map->red || reg == map->green || reg == map->blue)
			value = brightness;
		aw20072_i2c_write(aw, reg, value);
	}

	aw20072_i2c_write(aw, AW20072_REG_PAGE, AW20072_PAGE_BRIGHTNESS);
	for (reg = 0; reg < AW20072_CHANNELS; reg++) {
		u8 value = 0;

		if (reg == map->red)
			value = rgb >> 16;
		else if (reg == map->green)
			value = rgb >> 8;
		else if (reg == map->blue)
			value = rgb;
		aw20072_i2c_write(aw, reg, value);
	}
	return count;
}
static DEVICE_ATTR(light, 0220, NULL, aw20072_light_store);

static ssize_t aw20072_all_light_store(struct device *dev,
				       struct device_attribute *attr,
				       const char *buf, size_t count)
{
	struct led_classdev *cdev = dev_get_drvdata(dev);
	struct aw20072 *aw = container_of(cdev, struct aw20072, cdev);
	unsigned int brightness;
	unsigned int rgb;
	int reg;

	if (sscanf(buf, "%d %x", &brightness, &rgb) != 2)
		return count;

	aw20072_light_off(aw);
	dev_info(aw->dev, "3[%s][%04d]%s: write data: all led brightness:%d, color:%06x\n",
		 "aw20072_led", 0, "aw20072_all_light_store", brightness, rgb);
	if (brightness >= 0x40)
		brightness = AW20072_BRIGHTNESS_MAX;
	if (brightness == 0)
		return count;

	aw20072_i2c_write(aw, AW20072_REG_PAGE, AW20072_PAGE_CONTROL);
	aw20072_i2c_write(aw, 0x02, 0x01);
	msleep(2);
	aw20072_i2c_write(aw, 0x03, 0x08);
	aw20072_i2c_write(aw, 0x80, 0x05);
	aw20072_i2c_write(aw, 0x01, 0x00);
	aw20072_i2c_write(aw, AW20072_REG_PAGE, AW20072_PAGE_COLOR);
	aw->led_on_flag = true;

	for (reg = 0; reg < AW20072_CHANNELS; reg++)
		aw20072_i2c_write(aw, reg, brightness);

	aw20072_i2c_write(aw, AW20072_REG_PAGE, AW20072_PAGE_BRIGHTNESS);
	for (reg = 0; reg < AW20072_CHANNELS; reg += 3) {
		aw20072_i2c_write(aw, reg, rgb >> 16);
		aw20072_i2c_write(aw, reg + 1, rgb >> 8);
		aw20072_i2c_write(aw, reg + 2, rgb);
	}
	return count;
}
static DEVICE_ATTR(all_light, 0220, NULL, aw20072_all_light_store);

static ssize_t aw20072_alone_light_store(struct device *dev,
					 struct device_attribute *attr,
					 const char *buf, size_t count)
{
	struct led_classdev *cdev = dev_get_drvdata(dev);
	struct aw20072 *aw = container_of(cdev, struct aw20072, cdev);
	const struct aw20072_breath_map *map;
	unsigned int led;
	unsigned int brightness;
	unsigned int rgb;

	if (sscanf(buf, "%d %d %x", &led, &brightness, &rgb) != 3)
		return count;

	dev_info(aw->dev, "3[%s][%04d]%s: write data: led number:%d, brightness:%d, color:%06x, led_on_flag = %d\n",
		 "aw20072_led", 0, "aw20072_alone_light_store",
		 led, brightness, rgb, aw->led_on_flag);

	if (led > AW20072_LED_COUNT)
		led = AW20072_LED_COUNT;
	if (led == 0) {
		aw20072_light_off(aw);
		return count;
	}
	if (brightness >= 0x40)
		brightness = AW20072_BRIGHTNESS_MAX;

	if (!aw->led_on_flag) {
		aw20072_i2c_write(aw, AW20072_REG_PAGE,
				  AW20072_PAGE_CONTROL);
		aw20072_i2c_write(aw, 0x02, 0x01);
		msleep(2);
		aw20072_i2c_write(aw, 0x03, 0x08);
		aw20072_i2c_write(aw, 0x80, 0x05);
		aw20072_i2c_write(aw, 0x01, 0x00);
		aw->led_on_flag = true;
	}

	map = &breathlight_arrange[led];
	aw20072_i2c_write(aw, AW20072_REG_PAGE, AW20072_PAGE_COLOR);
	aw20072_i2c_write(aw, map->red, brightness);
	aw20072_i2c_write(aw, map->green, brightness);
	aw20072_i2c_write(aw, map->blue, brightness);

	aw20072_i2c_write(aw, AW20072_REG_PAGE, AW20072_PAGE_BRIGHTNESS);
	aw20072_i2c_write(aw, map->red, rgb >> 16);
	aw20072_i2c_write(aw, map->green, rgb >> 8);
	aw20072_i2c_write(aw, map->blue, rgb);
	return count;
}
static DEVICE_ATTR(alone_light, 0220, NULL, aw20072_alone_light_store);

static ssize_t aw20072_i2c_log_store(struct device *dev,
				     struct device_attribute *attr,
				     const char *buf, size_t count)
{
	int value;

	if (sscanf(buf, "%d", &value) == 1)
		i2c_log_flag = value;

	pr_info("3[%s][%04d]%s: i2c_log_flag = %d\n",
		"aw20072_led", 0, "aw20072_i2c_log_store", i2c_log_flag);
	return count;
}
static DEVICE_ATTR(i2c_log, 0220, NULL, aw20072_i2c_log_store);

static struct attribute *aw20072_attributes[] = {
	&dev_attr_reg.attr,
	&dev_attr_hwen.attr,
	&dev_attr_effect.attr,
	&dev_attr_imax.attr,
	&dev_attr_rgbcolor.attr,
	&dev_attr_allrgbcolor.attr,
	&dev_attr_rgbbrightness.attr,
	&dev_attr_allrgbbrightness.attr,
	&dev_attr_light.attr,
	&dev_attr_all_light.attr,
	&dev_attr_alone_light.attr,
	&dev_attr_i2c_log.attr,
	NULL,
};

static const struct attribute_group aw20072_attribute_group = {
	.attrs = aw20072_attributes,
};

static int aw20072_i2c_ioctl_rdwr(struct i2c_client *client, int nmsgs,
				 struct i2c_msg *msgs)
{
	void __user **ubufs;
	struct i2c_msg *msg;
	int i;
	int ret;

	if (nmsgs <= 0 || nmsgs > AW20072_MAX_I2C_MSGS)
		return -EINVAL;

	ubufs = kcalloc(nmsgs, sizeof(*ubufs), GFP_KERNEL);
	if (!ubufs)
		return -ENOMEM;

	ret = 0;
	for (i = 0; i < nmsgs; i++) {
		msg = &msgs[i];
		ubufs[i] = msg->buf;
		msg->buf = NULL;
		if (!msg->len)
			continue;
		msg->buf = memdup_user(ubufs[i], msg->len);
		if (IS_ERR(msg->buf)) {
			ret = PTR_ERR(msg->buf);
			msg->buf = NULL;
			goto out;
		}
		if (msg->flags & I2C_M_RECV_LEN) {
			if (msg->buf[0] < 1 ||
			    msg->buf[0] > I2C_SMBUS_BLOCK_MAX) {
				ret = -EPROTO;
				goto out;
			}
			msg->len = msg->buf[0] + 1;
		}
	}

	ret = i2c_transfer(client->adapter, msgs, nmsgs);
	if (ret == nmsgs)
		ret = 0;
	else if (ret >= 0)
		ret = -EIO;

	for (i = 0; i < nmsgs && ret == 0; i++) {
		msg = &msgs[i];
		if ((msg->flags & I2C_M_RD) && msg->len) {
			if (copy_to_user(ubufs[i], msg->buf, msg->len))
				ret = -EFAULT;
		}
	}

out:
	for (i = 0; i < nmsgs; i++)
		kfree(msgs[i].buf);
	kfree(ubufs);
	return ret;
}

static long aw20072_ioctl(struct file *file, unsigned int cmd,
			  unsigned long arg)
{
	struct i2c_client *client = file->private_data;
	struct i2c_rdwr_ioctl_data data;
	struct i2c_msg *msgs;
	int ret;

	switch (cmd) {
	case 0x701:
		if ((s32)arg < 0)
			return -EINVAL;
		client->adapter->retries = arg;
		return 0;
	case 0x702:
		if ((s32)arg < 0)
			return -EINVAL;
		client->adapter->timeout = msecs_to_jiffies(arg * 10);
		return 0;
	case 0x707:
		if (copy_from_user(&data, (void __user *)arg, sizeof(data)))
			return -EFAULT;
		if (!data.msgs || !data.nmsgs ||
		    data.nmsgs > AW20072_MAX_I2C_MSGS)
			return -EINVAL;
		msgs = memdup_user(data.msgs,
				   data.nmsgs * sizeof(struct i2c_msg));
		if (IS_ERR(msgs))
			return PTR_ERR(msgs);
		ret = aw20072_i2c_ioctl_rdwr(client, data.nmsgs, msgs);
		kfree(msgs);
		return ret;
	default:
		return -ENOTTY;
	}
}

static int aw20072_open(struct inode *inode, struct file *file)
{
	if (!try_module_get(THIS_MODULE))
		return -ENODEV;
	file->private_data = g_aw20072_client;
	return 0;
}

static int aw20072_release(struct inode *inode, struct file *file)
{
	file->private_data = NULL;
	module_put(THIS_MODULE);
	return 0;
}

static const struct file_operations aw20072_fops = {
	.owner = THIS_MODULE,
	.open = aw20072_open,
	.release = aw20072_release,
	.unlocked_ioctl = aw20072_ioctl,
	.llseek = no_llseek,
};

static struct miscdevice aw20072_led_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "aw20072_led",
	.fops = &aw20072_fops,
};

static int aw20072_parse_led_cdev(struct aw20072 *aw, struct device_node *np)
{
	struct device_node *child;
	const char *name = "aw20072_led";
	u8 regval = 0;
	u32 value;
	int ret;

	for_each_child_of_node(np, child) {
		ret = of_property_read_string(child, "aw20072,name", &name);
		if (ret)
			dev_err(aw->dev, "Failure reading led name, ret = %d\n",
				ret);

		ret = of_property_read_u32(child, "aw20072,imax", &value);
		if (!ret)
			aw->imax = value;
		else
			dev_err(aw->dev, "Failure reading imax, ret = %d\n",
				ret);

		ret = of_property_read_u32(child, "aw20072,brightness",
					   &value);
		if (!ret)
			aw->cdev.brightness = (enum led_brightness)value;
		else
			dev_err(aw->dev,
				"Failure reading brightness, ret = %d\n", ret);

		ret = of_property_read_u32(child, "aw20072,max_brightness",
					   &value);
		if (!ret)
			aw->cdev.max_brightness = (enum led_brightness)value;
		else
			dev_err(aw->dev,
				"Failure reading max brightness, ret = %d\n",
				ret);
	}

	if (!np || !of_get_next_child(np, NULL)) {
		ret = misc_register(&aw20072_led_misc);
		if (ret)
			dev_err(aw->dev, "3[%s][%04d]%s: misc register fail: %d\n",
				"aw20072_led", 0, "aw20072_parse_led_cdev",
				ret);
		else
			aw->misc_registered = true;
	}

	aw20072_i2c_write(aw, AW20072_REG_PAGE, AW20072_PAGE_CONTROL);
	aw20072_i2c_write(aw, 0x02, 0x01);
	msleep(2);
	aw20072_i2c_write(aw, 0x03, 0x08);
	aw20072_i2c_write(aw, 0x80, 0x05);
	aw20072_i2c_write(aw, 0x01, 0x00);

	aw20072_i2c_write(aw, AW20072_REG_PAGE, AW20072_PAGE_CONTROL);
	aw20072_i2c_read(aw, 0x03, &regval);
	regval = (regval & 0x0f) | ((aw->imax & 0x0f) << 4);
	aw20072_i2c_write(aw, 0x03, regval);
	aw20072_i2c_write(aw, 0x03, 0x08);
	aw20072_i2c_write(aw, 0x80, 0x05);

	INIT_WORK(&aw->brightness_work, aw20072_brightness_work);
	aw->cdev.name = name;
	aw->cdev.brightness_set = aw20072_set_brightness;
	ret = led_classdev_register_ext(aw->dev, &aw->cdev, NULL);
	if (ret) {
		dev_err(aw->dev, "unable to register led ret=%d\n", ret);
		return ret;
	}
	aw->led_registered = true;

	ret = sysfs_create_group(&aw->cdev.dev->kobj,
				 &aw20072_attribute_group);
	if (ret) {
		dev_err(aw->dev, "led sysfs ret: %d\n", ret);
		led_classdev_unregister(&aw->cdev);
		aw->led_registered = false;
	}
	return ret;
}

static int aw20072_probe(struct i2c_client *client)
{
	struct device_node *np = client->dev.of_node;
	struct aw20072 *aw;
	u8 chip_id = 0;
	int ret;

	if (!i2c_check_functionality(client->adapter, I2C_FUNC_I2C)) {
		dev_err(&client->dev, "check_functionality failed\n");
		return -EIO;
	}

	aw = devm_kzalloc(&client->dev, sizeof(*aw), GFP_KERNEL);
	if (!aw)
		return -ENOMEM;

	aw->client = client;
	aw->dev = &client->dev;
	aw->reset_gpio = -1;
	aw->irq_gpio = -1;
	aw->cdev.max_brightness = 255;
	mutex_init(&aw->cfg_lock);
	i2c_set_clientdata(client, aw);
	g_aw20072_client = client;

	if (np) {
		int gpio;

		gpio = of_get_named_gpio_flags(np, "reset-gpio", 0, NULL);
		aw->reset_gpio = gpio;
		if (gpio_is_valid(gpio)) {
			ret = devm_gpio_request_one(&client->dev, gpio,
						    GPIOF_OUT_INIT_HIGH,
						    "aw20072_rst");
			if (ret) {
				dev_err(&client->dev,
					"%s: rst request failed\n",
					"aw20072_i2c_probe");
				return ret;
			}
			dev_info(&client->dev,
				 "%s: reset gpio provided ok\n",
				 "aw20072_i2c_probe");
		} else {
			dev_err(&client->dev,
				"%s: no reset gpio provided, will not HW reset device\n",
				"aw20072_i2c_probe");
		}

		gpio = of_get_named_gpio_flags(np, "irq-gpio", 0, NULL);
		aw->irq_gpio = gpio;
		if (gpio_is_valid(gpio)) {
			ret = devm_gpio_request_one(&client->dev, gpio, 0,
						    "aw20072_rst");
			if (ret) {
				dev_err(&client->dev,
					"%s: int request failed\n",
					"aw20072_i2c_probe");
				return ret;
			}
			dev_info(&client->dev,
				 "%s: irq gpio provided ok\n",
				 "aw20072_i2c_probe");
			ret = devm_request_threaded_irq(&client->dev,
							gpiod_to_irq(gpio_to_desc(gpio)),
							NULL, aw20072_irq,
							IRQF_ONESHOT |
							IRQF_TRIGGER_FALLING,
							"aw20072_int", aw);
			if (ret) {
				dev_err(&client->dev,
					"%s: failed to request IRQ %d: %d\n",
					"aw20072_i2c_probe",
					gpiod_to_irq(gpio_to_desc(gpio)),
					ret);
				return ret;
			}
		} else {
			dev_info(&client->dev,
				 "%s: no irq gpio provided, will not suppport intterupt\n",
				 "aw20072_i2c_probe");
			aw->flags |= 0x01;
		}
	} else {
		aw->flags |= 0x01;
	}

	aw20072_hw_reset(aw);
	aw20072_i2c_write(aw, AW20072_REG_PAGE, AW20072_PAGE_CONTROL);
	ret = aw20072_i2c_read(aw, AW20072_REG_ID, &chip_id);
	if (chip_id != AW20072_CHIP_ID) {
		msleep(1);
		ret = aw20072_i2c_read(aw, AW20072_REG_ID, &chip_id);
	}
	if (chip_id != AW20072_CHIP_ID) {
		dev_err(&client->dev,
			"%s: failed to AW20072_REG_ID: %d\n",
			"aw20072_read_chipid", ret);
		return -EINVAL;
	}

	dev_info(&client->dev,
		 "3[%s][%04d]%s: This Chip is  AW20072    REG_ID: 0x%x\n",
		 "aw20072_led", 0, "aw20072_i2c_probe", chip_id);

	ret = aw20072_parse_led_cdev(aw, np);
	if (ret)
		dev_err(&client->dev, "aw20072_led_init: %d\n", ret);

	dev_info(&client->dev,
		 "3[%s][%04d]%s: probe completed successfully!\n",
		 "aw20072_led", 0, "aw20072_i2c_probe");
	aw->led_on_flag = false;
	return 0;
}

static void aw20072_remove(struct i2c_client *client)
{
	struct aw20072 *aw = i2c_get_clientdata(client);

	if (!aw)
		return;

	if (aw->led_registered) {
		sysfs_remove_group(&aw->cdev.dev->kobj,
				   &aw20072_attribute_group);
		led_classdev_unregister(&aw->cdev);
		aw->led_registered = false;
	}
	if (aw->misc_registered) {
		misc_deregister(&aw20072_led_misc);
		aw->misc_registered = false;
	}
	if (gpio_is_valid(aw->irq_gpio))
		devm_free_irq(aw->dev,
			      gpiod_to_irq(gpio_to_desc(aw->irq_gpio)), aw);
	cancel_work_sync(&aw->brightness_work);
	g_aw20072_client = NULL;
	devm_kfree(aw->dev, aw);
}

static irqreturn_t aw20072_irq(int irq, void *data)
{
	struct aw20072 *aw = data;
	u8 intst = 0;

	pr_info("3[%s][%04d]%s: enter\n",
		"aw20072_led", 0, "aw20072_irq");
	aw20072_i2c_read(aw, 0x0b, &intst);
	pr_info("3[%s][%04d]%s: reg INTST=0x%x\n",
		"aw20072_led", 0, "aw20072_irq", intst);
	pr_info("3[%s][%04d]%s: exit\n",
		"aw20072_led", 0, "aw20072_irq");
	return IRQ_HANDLED;
}

static const struct of_device_id aw20072_of_match[] = {
	{ .compatible = "awinic,aw20072_led" },
	{ }
};
MODULE_DEVICE_TABLE(of, aw20072_of_match);

static const struct i2c_device_id aw20072_i2c_id[] = {
	{ "aw20072_led", 0 },
	{ }
};
MODULE_DEVICE_TABLE(i2c, aw20072_i2c_id);

static struct i2c_driver aw20072_i2c_driver = {
	.driver = {
		.name = "aw20072",
		.of_match_table = aw20072_of_match,
	},
	.probe_new = aw20072_probe,
	.remove = aw20072_remove,
	.id_table = aw20072_i2c_id,
};
module_i2c_driver(aw20072_i2c_driver);

MODULE_DESCRIPTION("AW20072 LED Driver");
MODULE_LICENSE("GPL v2");
