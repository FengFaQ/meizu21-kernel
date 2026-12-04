// SPDX-License-Identifier: GPL-2.0-only
/*
 * Meizu M68 force-touch controller driver.
 */

#include <linux/delay.h>
#include <linux/firmware.h>
#include <linux/gpio.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/input.h>
#include <linux/interrupt.h>
#include <linux/ioctl.h>
#include <linux/jiffies.h>
#include <linux/kobject.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of_gpio.h>
#include <linux/pm.h>
#include <linux/pm_runtime.h>
#include <linux/regulator/consumer.h>
#include <linux/slab.h>
#include <linux/timer.h>
#include <linux/uaccess.h>
#include <linux/workqueue.h>
#include <asm/unaligned.h>

#define CS_PRESS_INPUT_NAME	"ndt"
#define CS_PRESS_KEY_CODE	0x2bd
#define CS_PRESS_MAX_TRANSFER	256

#define CS_FW_NAME		"cspress_m68fw.csf"
#define CS_FW_HEADER_LEN	6
#define CS_FW_ALIGN		128
#define CS_FW_PAGE		32
#define CS_FW_MAGIC0		0x18
#define CS_FW_MAGIC1		0x68

#define CS_REG_DEVICE_INFO	0x02
#define CS_REG_MANUFACTURER	0x03
#define CS_REG_MODULE		0x04
#define CS_REG_FW_VERSION	0x05
#define CS_REG_SLEEP		0x07
#define CS_REG_SHORTCUT_KEY	0x10
#define CS_REG_INTERRUPT_MODE	0x1e
#define CS_REG_LOG_MODE		0x1f
#define CS_REG_PRESS_FLAG	0x20
#define CS_REG_PRESS_DATA	0x21
#define CS_REG_FORCE		0x26
#define CS_REG_CALIBRATION	0x27
#define CS_REG_TOUCH_TH		0x28
#define CS_REG_LEAVE_TH		0x29
#define CS_REG_VIBRATE_TIME1	0x2a
#define CS_REG_VIBRATE_TIME2	0x2b
#define CS_REG_RAW		0x80
#define CS_REG_EEPROM		0x81
#define CS_REG_UPDATE_FLAG	0x83
#define CS_REG_FW_CMD		0xa1

#define CS_PRESS_IOC_MAGIC	'n'
#define CS_PRESS_IOCTL_MODE	_IOW(CS_PRESS_IOC_MAGIC, 0, int)
#define CS_PRESS_IOCTL_CONTROL	_IOW(CS_PRESS_IOC_MAGIC, 1, int)

struct cs_press {
	struct device *dev;
	struct i2c_client *client;
	struct mutex io_lock; /* Serializes controller transactions. */
	struct gpio_desc *power_gpio;
	struct gpio_desc *irq_gpio;
	struct input_dev *input;
	struct miscdevice miscdev;
	struct kobject *compat_kobj;
	struct regulator *vdd;
	struct work_struct update_work;
	struct work_struct probe_work;
	struct work_struct get_press_work;
	struct work_struct powerdown_work;
	struct work_struct unblank_work;
	struct delayed_work i2c_check_work;
	struct timer_list timer;
	struct notifier_block fb_notifier;
	int press_threshold[2];
	int vibrate_time[2];
	u32 cali_param[5];
	u8 ic_fw_ver[2];
	atomic_t power_count;
	bool key_down;
	bool irq_enabled;
	bool firmware_updating;
	bool log_enabled;
	bool suspended;
};

static int cs_press_transfer(struct cs_press *cs, struct i2c_msg *messages,
			     int count)
{
	int attempt;
	int ret = -EIO;

	for (attempt = 0; attempt < 3; attempt++) {
		ret = i2c_transfer(cs->client->adapter, messages, count);
		if (ret == count)
			return 0;
		if (ret >= 0)
			ret = -EIO;
		usleep_range(10000, 11000);
	}

	return ret;
}

static int cs_press_read(struct cs_press *cs, u8 reg, void *data, size_t size)
{
	struct i2c_msg messages[] = {
		{
			.addr = cs->client->addr,
			.len = 1,
			.buf = &reg,
		},
		{
			.addr = cs->client->addr,
			.flags = I2C_M_RD,
			.len = size,
			.buf = data,
		},
	};
	int ret;

	if (!size || size > CS_PRESS_MAX_TRANSFER)
		return -EINVAL;

	mutex_lock(&cs->io_lock);
	ret = cs_press_transfer(cs, messages, ARRAY_SIZE(messages));
	mutex_unlock(&cs->io_lock);
	return ret;
}

static int cs_press_write(struct cs_press *cs, u8 reg, const void *data,
			  size_t size)
{
	struct i2c_msg message = {
		.addr = cs->client->addr,
	};
	u8 *buffer;
	int ret;

	if (!size || size > CS_PRESS_MAX_TRANSFER)
		return -EINVAL;

	buffer = kmalloc(size + 1, GFP_KERNEL);
	if (!buffer)
		return -ENOMEM;
	buffer[0] = reg;
	memcpy(buffer + 1, data, size);
	message.len = size + 1;
	message.buf = buffer;

	mutex_lock(&cs->io_lock);
	ret = cs_press_transfer(cs, &message, 1);
	mutex_unlock(&cs->io_lock);
	kfree(buffer);
	return ret;
}

static int cs_press_read_sample(struct cs_press *cs, u8 *location,
				int *pressure)
{
	u8 ignored;
	u8 flag;
	u8 data[3];
	int ret;

	/* A read from the information window wakes the controller I2C path. */
	cs_press_read(cs, CS_REG_DEVICE_INFO, &ignored, sizeof(ignored));
	ret = cs_press_read(cs, CS_REG_PRESS_FLAG, &flag, sizeof(flag));
	if (ret)
		return ret;
	if (!flag)
		return -ENODATA;

	ret = cs_press_read(cs, CS_REG_PRESS_DATA, data, sizeof(data));
	if (ret)
		return ret;
	if (data[2] != (u8)(data[0] + data[1]))
		return -EBADMSG;

	*location = flag;
	*pressure = (s16)get_unaligned_le16(data);
	return 0;
}

static struct cs_press *cs_press_from_dev(struct device *dev)
{
	return i2c_get_clientdata(to_i2c_client(dev));
}

/* ------------------------------------------------------------------ */
/* Stock-equivalent register access and controller housekeeping        */
/* ------------------------------------------------------------------ */

static int _cs_ReadReg(struct cs_press *cs, u8 reg, u8 *data, size_t size)
{
	return cs_press_read(cs, reg, data, size);
}

static int _cs_WriteReg(struct cs_press *cs, u8 reg, const u8 *data,
			size_t size)
{
	return cs_press_write(cs, reg, data, size);
}

static int wake_up_chip(struct cs_press *cs)
{
	u8 ignored;

	/* The information window wakes the controller I2C path. */
	return _cs_ReadReg(cs, CS_REG_DEVICE_INFO, &ignored, sizeof(ignored));
}

static int cs_set_sleep_status(struct cs_press *cs, u8 value)
{
	return _cs_WriteReg(cs, CS_REG_SLEEP, &value, sizeof(value));
}

static int cs_set_interrupt_status(struct cs_press *cs, bool enabled)
{
	u8 mode = enabled ? 0 : 1;

	return _cs_WriteReg(cs, CS_REG_INTERRUPT_MODE, &mode, sizeof(mode));
}

static int cs_set_log_status(struct cs_press *cs, bool enabled)
{
	u8 mode = enabled ? 1 : 0;

	cs->log_enabled = enabled;
	return _cs_WriteReg(cs, CS_REG_LOG_MODE, &mode, sizeof(mode));
}

static int check_i2c(struct cs_press *cs)
{
	u8 value;

	return _cs_ReadReg(cs, CS_REG_DEVICE_INFO, &value, sizeof(value));
}

/* ------------------------------------------------------------------ */
/* EEPROM slot / calibration                                          */
/* ------------------------------------------------------------------ */

static int cs_slot_rw(struct cs_press *cs, bool write, u8 *buf, size_t len)
{
	if (!len || len > CS_PRESS_MAX_TRANSFER)
		return -EINVAL;
	if (write)
		return _cs_WriteReg(cs, CS_REG_EEPROM, buf, len);
	return _cs_ReadReg(cs, CS_REG_EEPROM, buf, len);
}

static u8 cal_check_sum(const u8 *data, size_t len)
{
	u8 sum = 0;
	size_t i;

	for (i = 0; i < len; i++)
		sum += data[i];
	return sum;
}

static int read_calibrate_param(struct cs_press *cs, u8 channel, u32 *value)
{
	u8 raw[4];
	int ret;

	ret = _cs_ReadReg(cs, CS_REG_CALIBRATION + channel, raw, sizeof(raw));
	if (ret)
		return ret;
	*value = get_unaligned_le32(raw);
	return 0;
}

static int write_calibrate_param(struct cs_press *cs, u8 channel, u32 value)
{
	u8 raw[4];

	put_unaligned_le32(value, raw);
	return _cs_WriteReg(cs, CS_REG_CALIBRATION + channel, raw, sizeof(raw));
}

static int read_updateFailFlag(struct cs_press *cs, u8 *flag)
{
	return _cs_ReadReg(cs, CS_REG_UPDATE_FLAG, flag, sizeof(*flag));
}

static int write_updateFailFlag(struct cs_press *cs, u8 flag)
{
	return _cs_WriteReg(cs, CS_REG_UPDATE_FLAG, &flag, sizeof(flag));
}

static int read_eeprom_data(struct cs_press *cs, u8 *buf, size_t len)
{
	return cs_slot_rw(cs, false, buf, len);
}

static int __maybe_unused dump_eeprom(struct cs_press *cs)
{
	u8 data[32];

	return read_eeprom_data(cs, data, sizeof(data));
}

/*
 * The stock driver keeps a five-word calibration record in EEPROM.  CH0 is
 * the only channel exposed through calibration sysfs; compare it against the
 * value held by the controller and restore the EEPROM copy when it drifts.
 */
static int compare_cali_param(struct cs_press *cs)
{
	u8 slot[32] = {};
	u32 rom_value;
	u32 ic_value;
	int ret;

	ret = cs_slot_rw(cs, false, slot, sizeof(slot));
	if (ret) {
		dev_err(cs->dev, "read slot failed: %d\n", ret);
		return ret;
	}
	if (slot[0] != cal_check_sum(slot + 1, 4)) {
		dev_warn(cs->dev, "calibration slot checksum mismatch\n");
		return -EBADMSG;
	}
	rom_value = get_unaligned_le32(slot + 1);
	ret = read_calibrate_param(cs, 0, &ic_value);
	if (ret)
		return ret;
	dev_dbg(cs->dev, "read ROM Cali:%u, IC Cali:%u\n", rom_value,
		ic_value);
	if (rom_value == ic_value)
		return 0;

	ret = write_calibrate_param(cs, 0, rom_value);
	if (!ret)
		dev_info(cs->dev, "restored calibration CH0: 0x%08x\n",
			 rom_value);
	return ret;
}

/* ------------------------------------------------------------------ */
/* Pressure / vibrate tuning                                          */
/* ------------------------------------------------------------------ */

static int get_press_threshold(struct cs_press *cs, int *touch, int *leave)
{
	u8 raw[2];
	int ret;

	ret = _cs_ReadReg(cs, CS_REG_TOUCH_TH, raw, sizeof(raw));
	if (ret)
		return ret;
	*touch = raw[0];
	*leave = raw[1];
	cs->press_threshold[0] = *touch;
	cs->press_threshold[1] = *leave;
	dev_dbg(cs->dev, "TouchTh:%d,LeaveTh:%d\n", *touch, *leave);
	return 0;
}

static int set_press_threshold(struct cs_press *cs, int touch, int leave)
{
	u8 raw[2] = { touch & 0xff, leave & 0xff };

	cs->press_threshold[0] = touch;
	cs->press_threshold[1] = leave;
	return _cs_WriteReg(cs, CS_REG_TOUCH_TH, raw, sizeof(raw));
}

static int get_vibrate_time(struct cs_press *cs, int *time1, int *time2)
{
	u8 raw[2];
	int ret;

	ret = _cs_ReadReg(cs, CS_REG_VIBRATE_TIME1, raw, sizeof(raw));
	if (ret)
		return ret;
	*time1 = raw[0];
	*time2 = raw[1];
	cs->vibrate_time[0] = *time1;
	cs->vibrate_time[1] = *time2;
	return 0;
}

static int set_vibrate_time(struct cs_press *cs, int time1, int time2)
{
	u8 raw[2] = { time1 & 0xff, time2 & 0xff };

	cs->vibrate_time[0] = time1;
	cs->vibrate_time[1] = time2;
	return _cs_WriteReg(cs, CS_REG_VIBRATE_TIME1, raw, sizeof(raw));
}

/* ------------------------------------------------------------------ */
/* Firmware update: data always comes from request_firmware()          */
/* ------------------------------------------------------------------ */

static int checkin_fw(struct cs_press *cs)
{
	u8 boot = 0;

	if (_cs_ReadReg(cs, 0x00, &boot, sizeof(boot)))
		return -EIO;
	dev_dbg(cs->dev, "Into AP success! buf[0] is 0x%x\n", boot);
	/* 0xa5 means the controller sits in its bootloader. */
	return boot == 0xa5 ? 0 : 1;
}

static int readFW_Version(struct cs_press *cs)
{
	int ret;

	ret = _cs_ReadReg(cs, CS_REG_FW_VERSION, cs->ic_fw_ver,
			  sizeof(cs->ic_fw_ver));
	if (ret) {
		dev_err(cs->dev, "read FW version fail! %02x%02x\n",
			cs->ic_fw_ver[0], cs->ic_fw_ver[1]);
		return ret;
	}
	dev_info(cs->dev, "read FW version success! FW:%x.%x\n",
		 cs->ic_fw_ver[0], cs->ic_fw_ver[1]);
	return 0;
}

static int CsUpdataWcmd(struct cs_press *cs, u8 command, const u8 *data,
			size_t len)
{
	u8 buffer[CS_PRESS_MAX_TRANSFER];

	if (len + 1 > sizeof(buffer))
		return -EINVAL;
	buffer[0] = command;
	if (len)
		memcpy(buffer + 1, data, len);
	return _cs_WriteReg(cs, CS_REG_FW_CMD, buffer, len + 1);
}

static int CsUpdataRcmd(struct cs_press *cs, u8 command, u8 *data, size_t len)
{
	int ret;

	ret = _cs_WriteReg(cs, CS_REG_FW_CMD, &command, sizeof(command));
	if (ret)
		return ret;
	return _cs_ReadReg(cs, CS_REG_FW_CMD, data, len);
}

static int CsUpdataWSigncmd(struct cs_press *cs, u8 sign)
{
	return CsUpdataWcmd(cs, 0x02, &sign, sizeof(sign));
}

static int CsUpdataResetcmd(struct cs_press *cs)
{
	u8 command = 0x00;

	return _cs_WriteReg(cs, CS_REG_FW_CMD, &command, sizeof(command));
}

static int CsUpdataSkipcmd(struct cs_press *cs)
{
	u8 command = 0x03;

	return _cs_WriteReg(cs, CS_REG_FW_CMD, &command, sizeof(command));
}

static int CsUpdataCheckBld(struct cs_press *cs)
{
	u8 status = 0;

	if (CsUpdataRcmd(cs, 0x04, &status, sizeof(status)))
		return -EIO;
	return status;
}

static void cs_press_power_reset(struct cs_press *cs, bool up);

static int BurnFW(struct cs_press *cs, const u8 *fw, size_t len)
{
	u8 page[CS_FW_PAGE + 1];
	u8 verify[CS_FW_PAGE];
	size_t offset;
	int ret;

	if (!fw || !len || len % CS_FW_ALIGN) {
		dev_err(cs->dev, "burn len is not 128*: %zu\n", len);
		return -EINVAL;
	}

	cs_press_power_reset(cs, true);
	msleep(50);

	ret = CsUpdataCheckBld(cs);
	if (ret < 0)
		goto out;

	for (offset = 0; offset < len; offset += CS_FW_PAGE) {
		page[0] = offset / CS_FW_PAGE;
		memcpy(page + 1, fw + offset, CS_FW_PAGE);
		ret = CsUpdataWcmd(cs, 0x01, page, sizeof(page));
		if (ret) {
			dev_err(cs->dev, "write eeprom failed: %d\n", ret);
			goto out;
		}
		msleep(5);
		ret = CsUpdataRcmd(cs, page[0], verify, sizeof(verify));
		if (ret) {
			dev_err(cs->dev, "read eeprom failed: %d\n", ret);
			goto out;
		}
		if (memcmp(verify, fw + offset, CS_FW_PAGE)) {
			dev_err(cs->dev, "burn check error at %zu\n", offset);
			ret = -EBADMSG;
			goto out;
		}
	}

	ret = CsUpdataWSigncmd(cs, cal_check_sum(fw, len));
	if (ret)
		goto out;

	cs_press_power_reset(cs, true);
	msleep(300);
	ret = readFW_Version(cs);
	if (ret)
		goto out;
	if (cs->ic_fw_ver[0] != fw[0] || cs->ic_fw_ver[1] != fw[1]) {
		dev_err(cs->dev, "new fw version is not same!\n");
		ret = -EIO;
		goto out;
	}
	dev_info(cs->dev, "burn eeprom succeed!\n");

out:
	CsUpdataResetcmd(cs);
	cs_press_power_reset(cs, false);
	return ret;
}

/*
 * Firmware image loading.  The image is never embedded in this source file;
 * it is requested from userspace via the standard firmware loader.
 */
static int CsFWUpdate_Array(struct cs_press *cs)
{
	const struct firmware *fw;
	const u8 *payload;
	size_t payload_len;
	u8 update_flag = 0;
	int ret;

	read_updateFailFlag(cs, &update_flag);
	ret = request_firmware(&fw, CS_FW_NAME, cs->dev);
	if (ret) {
		dev_err(cs->dev, "Request firmware error, ret=%d\n", ret);
		return ret;
	}

	if (fw->size < CS_FW_HEADER_LEN ||
	    fw->data[0] != CS_FW_MAGIC0 || fw->data[1] != CS_FW_MAGIC1) {
		dev_err(cs->dev, "fw file != 18 68, can not update!\n");
		ret = -EINVAL;
		goto out;
	}

	payload_len = (fw->data[4] << 8) | fw->data[5];
	payload = fw->data + CS_FW_HEADER_LEN;
	if (payload_len > fw->size - CS_FW_HEADER_LEN) {
		dev_err(cs->dev, "fw length %zu exceeds image\n", payload_len);
		ret = -EINVAL;
		goto out;
	}

	cs->firmware_updating = true;
	ret = checkin_fw(cs);
	if (ret < 0)
		goto done;
	if (ret > 0) {
		/* Not in bootloader: only update when the file is newer. */
		ret = readFW_Version(cs);
		if (ret)
			goto done;
		if (!update_flag &&
		    payload_len >= sizeof(cs->ic_fw_ver) &&
		    cs->ic_fw_ver[0] >= payload[0] &&
		    cs->ic_fw_ver[1] >= payload[1]) {
			dev_info(cs->dev,
				 "ic fw version is same or higher,no need update!\n");
			CsUpdataSkipcmd(cs);
			ret = 0;
			goto done;
		}
	}

	write_updateFailFlag(cs, 1);
	ret = BurnFW(cs, payload, payload_len);
	if (!ret)
		write_updateFailFlag(cs, 0);
done:
	cs->firmware_updating = false;
out:
	release_firmware(fw);
	return ret;
}

static void update_work_func(struct work_struct *work)
{
	struct cs_press *cs = container_of(work, struct cs_press, update_work);

	CsFWUpdate_Array(cs);
	compare_cali_param(cs);
}

/* ------------------------------------------------------------------ */
/* Input reporting                                                    */
/* ------------------------------------------------------------------ */

static int getKeyCode(int location)
{
	switch (location) {
	case 0x01:
	case 0x02:
	case 0x04:
		return CS_PRESS_KEY_CODE;
	default:
		return CS_PRESS_KEY_CODE;
	}
}

static void report_key(struct cs_press *cs, int location, bool down)
{
	int key = getKeyCode(location);

	input_report_key(cs->input, key, down);
	input_sync(cs->input);
	cs->key_down = down;
	dev_dbg(cs->dev, "key %d %s, version=0x%02x%02x\n", key,
		down ? "down" : "up", cs->ic_fw_ver[0], cs->ic_fw_ver[1]);
}

static int cs_get_pressure(struct cs_press *cs, int *location, int *pressure)
{
	u8 loc;
	int value;
	int ret;

	ret = cs_press_read_sample(cs, &loc, &value);
	if (ret)
		return ret;
	*location = loc;
	*pressure = value;
	return 0;
}

static void cs_press_event_handler(struct cs_press *cs)
{
	int location;
	int pressure;
	int ret;

	wake_up_chip(cs);
	ret = cs_get_pressure(cs, &location, &pressure);
	if (ret == -ENODATA) {
		if (cs->key_down)
			report_key(cs, getKeyCode(0), false);
		return;
	}
	if (ret)
		return;
	report_key(cs, getKeyCode(location), pressure != 0);
}

static void get_press_work_func(struct work_struct *work)
{
	struct cs_press *cs =
		container_of(work, struct cs_press, get_press_work);

	cs_press_event_handler(cs);
}

static irqreturn_t cs_press_interrupt_handler(int irq, void *data)
{
	struct cs_press *cs = data;

	if (cs->suspended)
		return IRQ_HANDLED;
	queue_work(system_wq, &cs->get_press_work);
	return IRQ_HANDLED;
}

static int cs_irq_ctrl(struct cs_press *cs, bool enable)
{
	int irq;

	if (enable == cs->irq_enabled)
		return 0;
	irq = gpiod_to_irq(cs->irq_gpio);
	if (irq < 0)
		return irq;
	if (enable)
		enable_irq(irq);
	else
		disable_irq_nosync(irq);
	cs->irq_enabled = enable;
	return 0;
}

/* ------------------------------------------------------------------ */
/* Power management                                                   */
/* ------------------------------------------------------------------ */

static void cs_press_power_reset(struct cs_press *cs, bool up)
{
	if (!cs->power_gpio)
		return;
	if (up) {
		gpiod_set_raw_value(cs->power_gpio, 0);
		msleep(20);
		gpiod_set_raw_value(cs->power_gpio, 1);
		dev_dbg(cs->dev, "VDD power up!\n");
	} else {
		gpiod_set_raw_value(cs->power_gpio, 0);
		dev_dbg(cs->dev, "VDD power down!\n");
	}
}

static int cs_power_ctrl(struct cs_press *cs, bool enable)
{
	int count = atomic_read(&cs->power_count);
	int ret = 0;

	if (enable) {
		if (count == 0) {
			if (!IS_ERR_OR_NULL(cs->vdd))
				ret = regulator_enable(cs->vdd);
			if (!ret && cs->power_gpio)
				gpiod_set_raw_value(cs->power_gpio, 1);
		}
		atomic_inc(&cs->power_count);
	} else {
		if (count == 1) {
			if (cs->power_gpio)
				gpiod_set_raw_value(cs->power_gpio, 0);
			if (!IS_ERR_OR_NULL(cs->vdd))
				regulator_disable(cs->vdd);
		}
		if (count > 0)
			atomic_dec(&cs->power_count);
	}
	dev_dbg(cs->dev, "count %d power %d\n",
		atomic_read(&cs->power_count), enable);
	return ret;
}

static void powerdown_work_func(struct work_struct *work)
{
	struct cs_press *cs =
		container_of(work, struct cs_press, powerdown_work);

	cs_power_ctrl(cs, false);
}

static void unblank_work_func(struct work_struct *work)
{
	struct cs_press *cs = container_of(work, struct cs_press, unblank_work);

	cs_power_ctrl(cs, true);
}

static void cs_timer_func(struct timer_list *timer)
{
	struct cs_press *cs = from_timer(cs, timer, timer);

	queue_work(system_wq, &cs->get_press_work);
}

static void i2c_check_func(struct work_struct *work)
{
	struct cs_press *cs =
		container_of(to_delayed_work(work), struct cs_press,
			     i2c_check_work);
	int ret;

	ret = check_i2c(cs);
	if (ret)
		dev_err(cs->dev, "i2c check failed: %d\n", ret);
}

static void cs_probe_work_handler(struct work_struct *work)
{
	struct cs_press *cs = container_of(work, struct cs_press, probe_work);

	queue_work(system_wq, &cs->update_work);
	queue_delayed_work(system_wq, &cs->i2c_check_work, 3 * HZ);
}


static int cs_press_parse_dt(struct cs_press *cs)
{
	struct device_node *np = cs->dev->of_node;
	int gpio;

	if (!np)
		return -EINVAL;

	gpio = of_get_named_gpio(np, "enable1v8_gpio", 0);
	if (gpio_is_valid(gpio))
		dev_info(cs->dev, "cs_press get enable1v8_gpio:%d\n", gpio);
	else
		dev_warn(cs->dev, "cs_press get enable1v8_gpio fail\n");

	gpio = of_get_named_gpio(np, "irq-gpio", 0);
	if (!gpio_is_valid(gpio))
		dev_err(cs->dev, "cs_press irq-gpio fail\n");

	cs->vdd = regulator_get(cs->dev, "vdd_2v8");
	if (IS_ERR(cs->vdd)) {
		dev_warn(cs->dev, "vdd_2v8 unavailable\n");
		cs->vdd = NULL;
	}
	return 0;
}

static int cs_suspend(struct device *dev)
{
	struct cs_press *cs = dev_get_drvdata(dev);

	if (!cs)
		return 0;
	cs->suspended = true;
	cs_irq_ctrl(cs, false);
	cs_power_ctrl(cs, false);
	return 0;
}

static int cs_resume(struct device *dev)
{
	struct cs_press *cs = dev_get_drvdata(dev);

	if (!cs)
		return 0;
	cs_power_ctrl(cs, true);
	cs->suspended = false;
	cs_irq_ctrl(cs, true);
	return 0;
}

static int cs_suspend_runtime(struct device *dev)
{
	return cs_suspend(dev);
}

static int cs_resume_runtime(struct device *dev)
{
	return cs_resume(dev);
}

static int press_fb_notifier_callback(struct notifier_block *nb,
				      unsigned long event, void *data)
{
	struct cs_press *cs = container_of(nb, struct cs_press, fb_notifier);

	if (event == 1)
		queue_work(system_wq, &cs->unblank_work);
	else
		queue_work(system_wq, &cs->powerdown_work);
	return 0;
}

static int press_register_fb_notify(struct cs_press *cs)
{
	cs->fb_notifier.notifier_call = press_fb_notifier_callback;
	return 0;
}

static ssize_t fw_info_show(struct device *dev, struct device_attribute *attr,
			    char *buf)
{
	struct cs_press *cs = cs_press_from_dev(dev);
	u8 device_info[10] = {};
	u8 manufacturer[2] = {};
	u8 module[2] = {};
	u8 version[2] = {};
	int ret;

	ret = cs_press_read(cs, CS_REG_DEVICE_INFO, device_info,
			    sizeof(device_info));
	if (ret)
		return ret;
	ret = cs_press_read(cs, CS_REG_MANUFACTURER, manufacturer,
			    sizeof(manufacturer));
	if (ret)
		return ret;
	ret = cs_press_read(cs, CS_REG_MODULE, module, sizeof(module));
	if (ret)
		return ret;
	ret = cs_press_read(cs, CS_REG_FW_VERSION, version, sizeof(version));
	if (ret)
		return ret;

	return sysfs_emit(buf,
		"Dev:%*phN,Manu:%02X%02X,Module:%02u%02u,FW:0x%02X%02X\n",
		(int)sizeof(device_info), device_info, manufacturer[1],
		manufacturer[0], module[1], module[0], version[1], version[0]);
}
static DEVICE_ATTR_RO(fw_info);

static ssize_t force_value_show(struct device *dev,
				struct device_attribute *attr, char *buf)
{
	struct cs_press *cs = cs_press_from_dev(dev);
	u8 value[2];
	int ret;

	ret = cs_press_read(cs, CS_REG_FORCE, value, sizeof(value));
	if (ret)
		return ret;
	return sysfs_emit(buf, "%u\n", get_unaligned_le16(value));
}
static DEVICE_ATTR_RO(force_value);

static ssize_t get_press_show(struct device *dev,
			      struct device_attribute *attr, char *buf)
{
	struct cs_press *cs = cs_press_from_dev(dev);
	u8 location;
	int pressure;
	int ret;

	ret = cs_press_read_sample(cs, &location, &pressure);
	if (ret == -ENODATA)
		return sysfs_emit(buf, "TP no touch key location! ,\n");
	if (ret)
		return ret;
	return sysfs_emit(buf, "%u , %d\n", location, pressure);
}
static DEVICE_ATTR_RO(get_press);

static ssize_t get_raw_show(struct device *dev,
			    struct device_attribute *attr, char *buf)
{
	struct cs_press *cs = cs_press_from_dev(dev);
	u8 raw[6] = {};
	u8 raw_mode;
	u8 checksum = 0;
	u8 disable = 0;
	u8 enable = 1;
	unsigned int channels;
	unsigned int i;
	ssize_t length;
	int ret;

	ret = cs_press_read(cs, CS_REG_RAW, &raw_mode, sizeof(raw_mode));
	if (ret)
		return ret;
	if (raw_mode != enable) {
		ret = cs_press_write(cs, CS_REG_RAW, &enable, sizeof(enable));
		if (ret)
			return ret;
	}

	ret = cs_press_read(cs, CS_REG_RAW + 1, raw, sizeof(raw));
	if (ret) {
		length = ret;
		goto disable_raw;
	}

	channels = min_t(unsigned int, raw[0], 5);
	if (!channels) {
		length = sysfs_emit(buf, "read raw 80=0 ,\n");
		goto disable_raw;
	}

	for (i = 1; i < channels; i++)
		checksum += raw[i];
	if (raw[channels] != checksum) {
		length = -EBADMSG;
		goto disable_raw;
	}

	length = sysfs_emit(buf, "%d %d\n",
			    (s16)get_unaligned_le16(&raw[1]),
			    (s16)get_unaligned_le16(&raw[3]));

disable_raw:
	ret = cs_press_write(cs, CS_REG_RAW, &disable, sizeof(disable));
	return ret ? ret : length;
}
static DEVICE_ATTR_RO(get_raw);

static ssize_t debug_th_show(struct device *dev,
			     struct device_attribute *attr, char *buf)
{
	struct cs_press *cs = cs_press_from_dev(dev);
	int touch, leave, time1, time2;
	int ret;

	ret = get_press_threshold(cs, &touch, &leave);
	if (ret)
		return ret;
	ret = get_vibrate_time(cs, &time1, &time2);
	if (ret)
		return ret;
	return sysfs_emit(buf, "TouchTh:%d,LeaveTh:%d Vibration:%d,%d\n",
			  touch, leave, time1, time2);
}

static ssize_t debug_th_store(struct device *dev,
			      struct device_attribute *attr, const char *buf,
			      size_t count)
{
	struct cs_press *cs = cs_press_from_dev(dev);
	int touch, leave, time1, time2;
	int parsed;
	int ret;

	parsed = sscanf(buf, "%d %d %d %d", &touch, &leave, &time1, &time2);
	if (parsed < 2)
		return -EINVAL;

	ret = set_press_threshold(cs, touch, leave);
	if (ret)
		return ret;
	if (parsed >= 4) {
		ret = set_vibrate_time(cs, time1, time2);
		if (ret)
			return ret;
	}
	return count;
}
static DEVICE_ATTR_RW(debug_th);

static ssize_t sleep_show(struct device *dev, struct device_attribute *attr,
			  char *buf)
{
	struct cs_press *cs = cs_press_from_dev(dev);
	u8 sleep;
	u8 interrupt;
	int ret;

	ret = cs_press_read(cs, CS_REG_SLEEP, &sleep, sizeof(sleep));
	if (ret)
		return ret;
	ret = cs_press_read(cs, CS_REG_INTERRUPT_MODE, &interrupt,
			    sizeof(interrupt));
	if (ret)
		return ret;
	return sysfs_emit(buf, "Get IC sleep status [%u] interrupt status [%u]\n",
			  sleep, interrupt);
}

static ssize_t sleep_store(struct device *dev, struct device_attribute *attr,
			   const char *buf, size_t count)
{
	struct cs_press *cs = cs_press_from_dev(dev);
	u8 value;
	int ret;

	ret = kstrtou8(buf, 0, &value);
	if (ret)
		return ret;
	ret = cs_press_write(cs, CS_REG_INTERRUPT_MODE, &value, sizeof(value));
	return ret ? ret : count;
}
static DEVICE_ATTR_RW(sleep);

static ssize_t set_sleep_status_store(struct device *dev,
				      struct device_attribute *attr,
				      const char *buf, size_t count)
{
	struct cs_press *cs = cs_press_from_dev(dev);
	u8 value;
	int ret;

	ret = kstrtou8(buf, 0, &value);
	if (ret)
		return ret;
	ret = cs_set_sleep_status(cs, value);
	return ret ? ret : count;
}
static DEVICE_ATTR_WO(set_sleep_status);

static ssize_t set_interrupt_status_store(struct device *dev,
					  struct device_attribute *attr,
					  const char *buf, size_t count)
{
	struct cs_press *cs = cs_press_from_dev(dev);
	unsigned int status;
	int ret;

	ret = kstrtouint(buf, 0, &status);
	if (ret)
		return ret;
	ret = cs_set_interrupt_status(cs, !status);
	return ret ? ret : count;
}
static DEVICE_ATTR_WO(set_interrupt_status);

static ssize_t set_log_status_store(struct device *dev,
				    struct device_attribute *attr,
				    const char *buf, size_t count)
{
	struct cs_press *cs = cs_press_from_dev(dev);
	bool enable;
	int ret;

	ret = kstrtobool(buf, &enable);
	if (ret)
		return ret;
	ret = cs_set_log_status(cs, enable);
	return ret ? ret : count;
}
static DEVICE_ATTR_WO(set_log_status);

static ssize_t cal_data_show(struct device *dev,
			     struct device_attribute *attr, char *buf)
{
	struct cs_press *cs = cs_press_from_dev(dev);
	u8 value;
	int ret;

	ret = cs_press_read(cs, CS_REG_CALIBRATION, &value, sizeof(value));
	if (ret)
		return ret;
	return sysfs_emit(buf, "%x\n", value);
}

static ssize_t cal_data_store(struct device *dev,
			      struct device_attribute *attr, const char *buf,
			      size_t count)
{
	struct cs_press *cs = cs_press_from_dev(dev);
	u8 slot[32] = {};
	int slope, intercept;
	int ret;

	if (sscanf(buf, "%d %d", &slope, &intercept) != 2)
		return -EINVAL;

	slot[1] = slope & 0xff;
	slot[2] = (slope >> 8) & 0xff;
	slot[3] = intercept & 0xff;
	slot[4] = (intercept >> 8) & 0xff;
	slot[0] = cal_check_sum(slot + 1, 4);
	ret = cs_slot_rw(cs, true, slot, sizeof(slot));
	return ret ? ret : count;
}
static DEVICE_ATTR_RW(cal_data);

static ssize_t cali_param_show(struct device *dev,
			       struct device_attribute *attr, char *buf)
{
	struct cs_press *cs = cs_press_from_dev(dev);
	u32 values[5];
	int i;
	int ret;

	for (i = 0; i < ARRAY_SIZE(values); i++) {
		ret = read_calibrate_param(cs, i, &values[i]);
		if (ret)
			return ret;
		cs->cali_param[i] = values[i];
	}
	return sysfs_emit(buf, "%u %u %u %u %u\n", values[0], values[1],
			  values[2], values[3], values[4]);
}

static ssize_t cali_param_store(struct device *dev,
				struct device_attribute *attr, const char *buf,
				size_t count)
{
	struct cs_press *cs = cs_press_from_dev(dev);
	unsigned int channel;
	u32 value;
	int ret;

	if (sscanf(buf, "%u %u", &channel, &value) != 2)
		return -EINVAL;
	if (channel >= ARRAY_SIZE(cs->cali_param))
		return -EINVAL;

	ret = write_calibrate_param(cs, channel, value);
	if (ret)
		return ret;
	cs->cali_param[channel] = value;
	return count;
}
static DEVICE_ATTR_RW(cali_param);

static ssize_t shortcut_key_store(struct device *dev,
				  struct device_attribute *attr,
				  const char *buf, size_t count)
{
	struct cs_press *cs = cs_press_from_dev(dev);
	unsigned int position;
	unsigned int enabled;
	u8 value;
	int ret;

	if (sscanf(buf, "%u %u", &position, &enabled) != 2)
		return -EINVAL;
	value = enabled ? min(position, 0xffU) : 0;
	ret = cs_press_write(cs, CS_REG_SHORTCUT_KEY, &value, sizeof(value));
	return ret ? ret : count;
}
static DEVICE_ATTR_WO(shortcut_key);

static ssize_t cs_gpio_show(struct device *dev,
			    struct device_attribute *attr, char *buf)
{
	struct cs_press *cs = cs_press_from_dev(dev);

	return sysfs_emit(buf, "reset gpio value %d\n",
			  gpiod_get_value_cansleep(cs->power_gpio));
}
static DEVICE_ATTR_RO(cs_gpio);

static ssize_t cs_irq_show(struct device *dev, struct device_attribute *attr,
			   char *buf)
{
	struct cs_press *cs = cs_press_from_dev(dev);

	return sysfs_emit(buf, "Irq gpio is %s value %d\n",
			  cs->irq_enabled ? "Normal" : "Disabled",
			  gpiod_get_value_cansleep(cs->irq_gpio));
}

static ssize_t cs_irq_store(struct device *dev, struct device_attribute *attr,
			    const char *buf, size_t count)
{
	struct cs_press *cs = cs_press_from_dev(dev);
	bool enable;
	int irq = gpiod_to_irq(cs->irq_gpio);
	int ret;

	ret = kstrtobool(buf, &enable);
	if (ret)
		return ret;
	if (enable == cs->irq_enabled)
		return count;
	if (enable)
		enable_irq(irq);
	else
		disable_irq(irq);
	cs->irq_enabled = enable;
	return count;
}
static DEVICE_ATTR_RW(cs_irq);

static struct attribute *cs_press_attrs[] = {
	&dev_attr_fw_info.attr,
	&dev_attr_force_value.attr,
	&dev_attr_get_press.attr,
	&dev_attr_get_raw.attr,
	&dev_attr_debug_th.attr,
	&dev_attr_sleep.attr,
	&dev_attr_set_sleep_status.attr,
	&dev_attr_set_interrupt_status.attr,
	&dev_attr_set_log_status.attr,
	&dev_attr_cal_data.attr,
	&dev_attr_cali_param.attr,
	&dev_attr_shortcut_key.attr,
	&dev_attr_cs_gpio.attr,
	&dev_attr_cs_irq.attr,
	NULL,
};
ATTRIBUTE_GROUPS(cs_press);

static int cs_press_misc_open(struct inode *inode, struct file *file)
{
	struct miscdevice *misc = file->private_data;
	struct cs_press *cs = container_of(misc, struct cs_press, miscdev);

	file->private_data = cs;
	return nonseekable_open(inode, file);
}

static long cs_press_misc_ioctl(struct file *file, unsigned int command,
				unsigned long argument)
{
	switch (command) {
	case CS_PRESS_IOCTL_MODE:
		return argument <= 2 ? 0 : -EINVAL;
	case CS_PRESS_IOCTL_CONTROL:
		return 0;
	default:
		return -EINVAL;
	}
}

static ssize_t cs_press_misc_read(struct file *file, char __user *buffer,
				  size_t count, loff_t *position)
{
	struct cs_press *cs = file->private_data;
	u8 reg;
	u8 *data;
	int ret;

	if (!count || count > CS_PRESS_MAX_TRANSFER)
		return -EINVAL;
	if (copy_from_user(&reg, buffer, sizeof(reg)))
		return -EFAULT;
	data = kmalloc(count, GFP_KERNEL);
	if (!data)
		return -ENOMEM;
	ret = cs_press_read(cs, reg, data, count);
	if (!ret && copy_to_user(buffer + 1, data, count))
		ret = -EFAULT;
	kfree(data);
	return ret ? ret : 2;
}

static ssize_t cs_press_misc_write(struct file *file,
				   const char __user *buffer, size_t count,
				   loff_t *position)
{
	struct cs_press *cs = file->private_data;
	u8 reg;
	u8 *data;
	int ret;

	if (!count || count > CS_PRESS_MAX_TRANSFER)
		return -EINVAL;
	if (copy_from_user(&reg, buffer, sizeof(reg)))
		return -EFAULT;
	data = memdup_user(buffer + 1, count);
	if (IS_ERR(data))
		return PTR_ERR(data);
	ret = cs_press_write(cs, reg, data, count);
	kfree(data);
	return ret ? ret : 1;
}

static loff_t cs_press_misc_llseek(struct file *file, loff_t offset,
				   int whence)
{
	if (whence != SEEK_SET || offset < 0 || offset > 0xff)
		return -EINVAL;
	file->f_pos = offset;
	return offset;
}

static const struct file_operations cs_press_fops = {
	.owner = THIS_MODULE,
	.open = cs_press_misc_open,
	.read = cs_press_misc_read,
	.write = cs_press_misc_write,
	.llseek = cs_press_misc_llseek,
	.unlocked_ioctl = cs_press_misc_ioctl,
};

static void cs_press_power_off(void *data)
{
	struct cs_press *cs = data;

	gpiod_set_value_cansleep(cs->power_gpio, 0);
}

static int cs_press_probe(struct i2c_client *client,
			  const struct i2c_device_id *id)
{
	struct cs_press *cs;
	int irq;
	int power_gpio;
	int irq_gpio;
	int ret;

	if (!i2c_check_functionality(client->adapter, I2C_FUNC_I2C))
		return -EOPNOTSUPP;

	cs = devm_kzalloc(&client->dev, sizeof(*cs), GFP_KERNEL);
	if (!cs)
		return -ENOMEM;
	cs->dev = &client->dev;
	cs->client = client;
	mutex_init(&cs->io_lock);
	atomic_set(&cs->power_count, 1);
	i2c_set_clientdata(client, cs);
	dev_set_drvdata(&client->dev, cs);

	INIT_WORK(&cs->update_work, update_work_func);
	INIT_WORK(&cs->probe_work, cs_probe_work_handler);
	INIT_WORK(&cs->get_press_work, get_press_work_func);
	INIT_WORK(&cs->powerdown_work, powerdown_work_func);
	INIT_WORK(&cs->unblank_work, unblank_work_func);
	INIT_DELAYED_WORK(&cs->i2c_check_work, i2c_check_func);
	timer_setup(&cs->timer, cs_timer_func, 0);
	press_register_fb_notify(cs);
	cs_press_parse_dt(cs);

	power_gpio = of_get_named_gpio(client->dev.of_node,
				       "enable1v8_gpio", 0);
	if (!gpio_is_valid(power_gpio))
		return power_gpio;
	ret = devm_gpio_request_one(&client->dev, power_gpio,
				    GPIOF_OUT_INIT_HIGH, "cs-press-1v8");
	if (ret)
		return ret;
	cs->power_gpio = gpio_to_desc(power_gpio);
	ret = devm_add_action_or_reset(&client->dev, cs_press_power_off, cs);
	if (ret)
		return ret;

	msleep(40);

	irq_gpio = of_get_named_gpio(client->dev.of_node, "irq-gpio", 0);
	if (!gpio_is_valid(irq_gpio))
		return irq_gpio;
	ret = devm_gpio_request_one(&client->dev, irq_gpio, GPIOF_IN,
				    "cs-press-irq");
	if (ret)
		return ret;
	cs->irq_gpio = gpio_to_desc(irq_gpio);
	irq = gpiod_to_irq(cs->irq_gpio);
	if (irq < 0)
		return irq;

	cs->input = devm_input_allocate_device(&client->dev);
	if (!cs->input)
		return -ENOMEM;
	cs->input->name = CS_PRESS_INPUT_NAME;
	input_set_capability(cs->input, EV_KEY, CS_PRESS_KEY_CODE);
	input_set_abs_params(cs->input, ABS_MT_PRESSURE, 0, 0xffff, 0, 0);
	ret = input_register_device(cs->input);
	if (ret)
		return ret;

	ret = devm_request_threaded_irq(&client->dev, irq, NULL,
					cs_press_interrupt_handler,
					IRQF_TRIGGER_RISING | IRQF_TRIGGER_FALLING |
					IRQF_ONESHOT, "cs_press", cs);
	if (ret)
		return ret;
	cs->irq_enabled = true;

	ret = sysfs_create_groups(&client->dev.kobj, cs_press_groups);
	if (ret)
		return ret;

	cs->compat_kobj = kobject_create_and_add("cs_press", NULL);
	if (!cs->compat_kobj) {
		ret = -ENOMEM;
		goto err_remove_groups;
	}
	ret = sysfs_create_link(cs->compat_kobj, &client->dev.kobj,
				"cs_press");
	if (ret)
		goto err_put_kobject;

	cs->miscdev.minor = MISC_DYNAMIC_MINOR;
	cs->miscdev.name = "ndt";
	cs->miscdev.fops = &cs_press_fops;
	cs->miscdev.parent = &client->dev;
	ret = misc_register(&cs->miscdev);
	if (ret)
		goto err_remove_link;

	queue_work(system_wq, &cs->probe_work);
	return 0;

err_remove_link:
	sysfs_remove_link(cs->compat_kobj, "cs_press");
err_put_kobject:
	kobject_put(cs->compat_kobj);
	cs->compat_kobj = NULL;
err_remove_groups:
	sysfs_remove_groups(&client->dev.kobj, cs_press_groups);
	return ret;
}

static void cs_press_remove(struct i2c_client *client)
{
	struct cs_press *cs = i2c_get_clientdata(client);

	cs->irq_enabled = false;
	cancel_work_sync(&cs->update_work);
	cancel_work_sync(&cs->probe_work);
	cancel_work_sync(&cs->get_press_work);
	cancel_work_sync(&cs->powerdown_work);
	cancel_work_sync(&cs->unblank_work);
	cancel_delayed_work_sync(&cs->i2c_check_work);
	del_timer_sync(&cs->timer);
	misc_deregister(&cs->miscdev);
	if (cs->compat_kobj) {
		sysfs_remove_link(cs->compat_kobj, "cs_press");
		kobject_put(cs->compat_kobj);
	}
	sysfs_remove_groups(&client->dev.kobj, cs_press_groups);
	if (!IS_ERR_OR_NULL(cs->vdd))
		regulator_put(cs->vdd);
}

static const struct dev_pm_ops cs_pm_ops = {
	SET_SYSTEM_SLEEP_PM_OPS(cs_suspend, cs_resume)
	SET_RUNTIME_PM_OPS(cs_suspend_runtime, cs_resume_runtime, NULL)
};

static const struct of_device_id cs_press_of_match[] = {
	{ .compatible = "meizu,cs_press_m68" },
	{ }
};
MODULE_DEVICE_TABLE(of, cs_press_of_match);

static const struct i2c_device_id cs_press_i2c_ids[] = {
	{ "ndt" },
	{ }
};
MODULE_DEVICE_TABLE(i2c, cs_press_i2c_ids);

static struct i2c_driver cs_press_driver = {
	.driver = {
		.name = "ndt",
		.of_match_table = cs_press_of_match,
		.pm = &cs_pm_ops,
	},
	.probe = cs_press_probe,
	.remove = cs_press_remove,
	.id_table = cs_press_i2c_ids,
};
module_i2c_driver(cs_press_driver);

MODULE_DESCRIPTION("Meizu M68 force-touch controller");
MODULE_LICENSE("GPL");
