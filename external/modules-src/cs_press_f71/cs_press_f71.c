// SPDX-License-Identifier: GPL-2.0
/*
 * cs_press_f71.c — Meizu 21 (M2461 / SM8650) pressure ("forcetouch") driver,
 * reconstructed from the shipped ROM module cs_press_f71.ko
 * (sha256 c4b205b05c60d81f149b4cadd17ad52349f6098842a4c6df57c72829a2ce4fd9).
 *
 * The public meizu-8650-kernel module tree only publishes cs_press_m68, which
 * is a different driver (misc + input + regulator + panel-event-notifier,
 * depends on boot_mode,meizu-sys,panel_event_notifier).  cs_press_f71 is
 * self-contained: one i2c driver ("meizu,cs_press_f71"), a misc device, two
 * input devices, 15 procfs debug entries and the CSA37F71 firmware protocol.
 * It depends on boot_mode only (get_boot_mode()).
 *
 * Nothing here is fabricated for the sake of matching CRCs: the ABI imports
 * are produced by the real declarations, and the module exports nothing.
 */

#include <linux/module.h>
#include <linux/version.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/types.h>
#include <linux/string.h>
#include <linux/slab.h>
#include <linux/delay.h>
#include <linux/mutex.h>
#include <linux/rtmutex.h>
#include <linux/wait.h>
#include <linux/sched.h>
#include <linux/kthread.h>
#include <linux/i2c.h>
#include <linux/of.h>
#include <linux/of_gpio.h>
#include <linux/gpio.h>
#include <linux/gpio/consumer.h>
#include <linux/input.h>
#include <linux/miscdevice.h>
#include <linux/fs.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/uaccess.h>
#include <linux/firmware.h>
#include <linux/regulator/consumer.h>

#include "boot_mode.h"

#define CS_LOG(level, fmt, ...) \
	pr_err("[" "cs_press" "][" level "] [%s: %d] " fmt, __func__, __LINE__, ##__VA_ARGS__)
#define CS_DBG(fmt, ...)  CS_LOG("DEBUG", fmt, ##__VA_ARGS__)
#define CS_DEBUG(fmt, ...) CS_DBG(fmt, ##__VA_ARGS__)
#define CS_INFO(fmt, ...) CS_LOG("INFO", fmt, ##__VA_ARGS__)
#define CS_ERR(fmt, ...)  CS_LOG("ERR", fmt, ##__VA_ARGS__)

/* ---- register map (recovered from the ROM's immediate operands) ---------- */
#define CS_REG_DEBUG_MODE	0xf6
#define CS_REG_DEBUG_READY	0xf7
#define CS_REG_DEBUG_DATA	0xf8
#define CS_REG_SLEEP		0x55
#define CS_REG_MAGIC		0x01
#define CS_REG_DBG_CMD		0x14
#define CS_REG_CALI_CMD		0x1c
#define CS_REG_CALI_CFG		0x30
#define CS_REG_CALI_FACTOR	0x31
#define CS_REG_PRESS_CFG	0x32
#define CS_REG_PRESS_LEVEL	0x33
#define CS_REG_CALI_CHECK	0x34
#define CS_REG_SENSOR_STATUS	0x36
#define CS_REG_OFFSET		0x37
#define CS_REG_PRESS_TRIG	0x5b
#define CS_REG_FW_INFO		0x10
#define CS_REG_KEY_EVENT	0xd3

/* ---- data types (BTF: CS_*_Def) ----------------------------------------- */
struct CS_FW_INFO_Def {
	u16 manufacturer_id;
	u16 module_id;
	u16 fw_version;
};

struct CS_RAWDATA_Def {
	s16 rawdata[8];
};

struct CS_PROCESSED_DATA_Def {
	s16 arith_rawdata[1];
	s16 baseline[1];
	s16 diffdata[1];
	s16 energy_data[1];
};

struct CS_CALIBRATION_RESULT_Def {
	u8 calibration_channel;
	u8 calibration_progress;
	u16 calibration_factor;
	s16 press_adc_1st;
	s16 press_adc_2nd;
	s16 press_adc_3rd;
};

struct CS_NOISE_DATA_Def {
	s16 noise_peak[1];
	u32 noise_std[1];
};

struct CS_OFFSET_DATA_Def {
	s16 offset[1];
};

struct CS_SENSOR_STATUS_Def {
	s16 status[1];
};

/* firmware image: 16-byte header, then the payload at offset 0x100 */
struct fw_array {
	u8  header[10];
	__be16 version;
	u16 reserved;
	__be16 length;
	u8  pad[0x100 - 0x10];
	u8  data[];
};

/* BTF `cs_press_t`, 792 bytes, offsets verified against the ROM binaries */
struct cs_press_t {
	int major;
	struct class *class;
	struct device *device_irq0;
	struct device *device_irq1;
	struct i2c_client *client;
	struct kobject *kobj;
	int rst_gpio;
	int power_gpio;
	struct proc_dir_entry *p_proc_dir;
	unsigned short read_reg_len;
	unsigned char read_reg_data[64];
	unsigned char update_type;
	unsigned char updating_flag;
	struct delayed_work i2c_check_worker;
	struct delayed_work update_worker;
	struct delayed_work delay_run_worker;
	struct delayed_work register_fb_worker;
	struct work_struct unblank_work;
	struct work_struct powerdown_work;
	struct workqueue_struct *cs_work_wq;
	struct workqueue_struct *notifier_work_wq;
};

unsigned char top_press_status;
unsigned char bottom_press_status;
static struct cs_press_t g_cs_press;

static struct input_dev *cs_input_top_dev;
static struct input_dev *cs_input_bottom_dev;
int cs_press_irq0_gpio;
int cs_press_irq0_num;
static unsigned char cs_press_int_flag;
static unsigned char cs_irq_flag;
static void *fb_regist;

static DEFINE_MUTEX(i2c_rw_lock);
static DEFINE_MUTEX(key_code_lock);
static DECLARE_WAIT_QUEUE_HEAD(cs_press_waiter);

static char *cs_driver_ver = "1.0";

void cs_press_struct_init(void)
{
	g_cs_press.update_type = 0;
	g_cs_press.updating_flag = 0;
}

void set_device_updating_flag(unsigned char flag)
{
	g_cs_press.updating_flag = flag;
}

unsigned char get_device_updating_flag(void)
{
	return g_cs_press.updating_flag;
}

static int cs_press_event_handler(void *data);
static irqreturn_t cs_press_interrupt_handler(int irq, void *dev_id);
static struct miscdevice csa37f71_misc;
static struct i2c_driver csa37f71_driver;
static void cs_procfs_delete(void);

/* ---- low level i2c ------------------------------------------------------ */

int cs_press_iic_write(unsigned char regAddress, unsigned char *buf, int len)
{
	struct i2c_msg msg;
	unsigned char *tmp;
	int i, ret = -1;

	if (!buf) {
		CS_ERR("input buf is NULL\n");
		return -1;
	}
	if (!len) {
		CS_ERR("input len is invalid,len = 0\n");
		return -1;
	}
	if (!(len & 0xff)) {
		CS_ERR("input len is invalid,len = 0\n");
		return -1;
	}

	tmp = kmalloc((len & 0xff) + 1, GFP_KERNEL);
	if (!tmp) {
		CS_ERR("kmalloc  failed\n");
		return -1;
	}
	tmp[0] = regAddress;
	memcpy(tmp + 1, buf, len & 0xff);

	msg.addr = g_cs_press.client->addr;
	msg.flags = 0;
	msg.len = (len & 0xff) + 1;
	msg.buf = tmp;

	mutex_lock(&i2c_rw_lock);
	for (i = 0; i < 5; i++) {
		ret = i2c_transfer(g_cs_press.client->adapter, &msg, 1);
		if (ret > 0)
			break;
		CS_ERR("i2c write failed! err_code:%d\n", ret);
	}
	mutex_unlock(&i2c_rw_lock);
	kfree(tmp);

	return ret > 0 ? 0 : -1;
}

int cs_press_iic_read(unsigned char regAddress, unsigned char *buf, int len)
{
	struct i2c_msg msg[2];
	unsigned char reg = regAddress;
	int i, ret = -1;

	if (!buf) {
		CS_ERR("input buf is NULL\n");
		return -1;
	}
	if (!len) {
		CS_ERR("input len is invalid,len = 0\n");
		return -1;
	}

	msg[0].addr = g_cs_press.client->addr;
	msg[0].flags = 0;
	msg[0].len = 1;
	msg[0].buf = &reg;
	msg[1].addr = g_cs_press.client->addr;
	msg[1].flags = I2C_M_RD;
	msg[1].len = len;
	msg[1].buf = buf;

	mutex_lock(&i2c_rw_lock);
	for (i = 0; i < 5; i++) {
		ret = i2c_transfer(g_cs_press.client->adapter, msg, 2);
		if (ret > 0)
			break;
		CS_ERR("i2c read failed! err_code:%d\n", ret);
	}
	mutex_unlock(&i2c_rw_lock);

	if (ret < 0) {
		CS_ERR("cs_i2c_read_bytes err\n");
		return -1;
	}
	return 0;
}

static int cs_press_iic_write_double_reg(unsigned int regAddress,
					 unsigned char *buf, int len)
{
	struct i2c_msg msg;
	unsigned char *tmp;
	int ret = -1;

	if (!buf) {
		CS_ERR("input buf is NULL\n");
		return -1;
	}
	if (!len) {
		CS_ERR("input len is invalid,len = 0\n");
		return -1;
	}

	tmp = kmalloc((len & 0xff) + 2, GFP_KERNEL);
	if (!tmp) {
		CS_ERR("kmalloc  failed\n");
		return -1;
	}
	*(__be16 *)tmp = cpu_to_be16(regAddress & 0xffff);
	memcpy(tmp + 2, buf, len & 0xff);

	msg.addr = g_cs_press.client->addr;
	msg.flags = 0;
	msg.len = (len & 0xff) + 2;
	msg.buf = tmp;

	ret = i2c_transfer(g_cs_press.client->adapter, &msg, 1);
	if (ret < 0)
		CS_ERR("i2c write failed! err_code:%d\n", ret);
	kfree(tmp);
	return ret;
}

static int cs_press_iic_read_double_reg(unsigned int regAddress,
					unsigned char *buf, int len)
{
	struct i2c_msg msg[2];
	__be16 reg = cpu_to_be16(regAddress & 0xffff);
	int ret;

	if (!buf) {
		CS_ERR("input buf is NULL\n");
		return -1;
	}
	if (!len) {
		CS_ERR("input len is invalid,len = 0\n");
		return -1;
	}

	msg[0].addr = g_cs_press.client->addr;
	msg[0].flags = 0;
	msg[0].len = 2;
	msg[0].buf = (u8 *)&reg;
	msg[1].addr = g_cs_press.client->addr;
	msg[1].flags = I2C_M_RD;
	msg[1].len = len;
	msg[1].buf = buf;

	ret = i2c_transfer(g_cs_press.client->adapter, msg, 2);
	if (ret != 2)
		CS_ERR("i2c read failed! err_code:%d\n", ret);
	CS_DBG("cs_press_iic_read_double_reg ! <regAddress: 0x%x>  len:%d  d0[%x] d1[%x] d2[%x] d3[%x] d4[%x] d5[%x]\n",
	       regAddress & 0xffff, len, buf[0], buf[1], buf[2], buf[3],
	       buf[4], buf[5]);
	return ret == 2 ? 0 : ret;
}

int cs_press_iic_rw_test(unsigned char data)
{
	unsigned char w = data, r = 0;
	int i, ret = 0;

	for (i = 0; i < 3; i++) {
		cs_press_iic_write(0, &w, 1);
		cs_press_iic_read(0, &r, 1);
		if (r == w) {
			CS_INFO("iic test ok,w:%d,rd:%d\n", r, r);
			return 0;
		}
		CS_ERR("iic test failed,w:%d,rd:%d  %d\n", w, r, -1);
		msleep(1);
	}
	ret = -1;
	return ret;
}

/* ---- input/key layer ---------------------------------------------------- */

int fml_input_dev_init(void)
{
	cs_input_top_dev = input_allocate_device();
	if (cs_input_top_dev) {
		cs_input_top_dev->name = "ndt";
		__set_bit(EV_KEY, cs_input_top_dev->evbit);
		__set_bit(702, cs_input_top_dev->keybit);
		if (input_register_device(cs_input_top_dev))
			CS_ERR("input register top press device error = %d\n", 0);
	}

	cs_input_bottom_dev = input_allocate_device();
	if (cs_input_bottom_dev) {
		cs_input_bottom_dev->name = "ndt";
		__set_bit(EV_KEY, cs_input_bottom_dev->evbit);
		__set_bit(701, cs_input_bottom_dev->keybit);
		if (input_register_device(cs_input_bottom_dev))
			CS_ERR("input register bottom press device error = %d\n", 0);
	}
	return 0;
}

int fml_input_dev_exit(void)
{
	input_unregister_device(cs_input_top_dev);
	input_free_device(cs_input_top_dev);
	input_unregister_device(cs_input_bottom_dev);
	input_free_device(cs_input_bottom_dev);
	return 0;
}

int get_key_event(void)
{
	unsigned char val = 0;

	cs_press_iic_read(CS_REG_KEY_EVENT, &val, 1);
	CS_INFO("reg=%d,buf[0]=%d,len=%d,err\n", CS_REG_KEY_EVENT, val, 1);
	return val;
}

int fml_key_report(void)
{
	int val;

	val = gpiod_get_raw_value(gpio_to_desc(cs_press_irq0_gpio));
	if (val == 0 && top_press_status == 0) {
		CS_INFO("ndt top press down.\n");
		val = 1;
	} else if (gpiod_get_raw_value(gpio_to_desc(cs_press_irq0_gpio)) == 1 &&
		   top_press_status == 1) {
		CS_INFO("ndt top press up.\n");
		val = 0;
	} else {
		return 0;
	}

	input_event(cs_input_top_dev, EV_KEY, 702, val);
	input_event(cs_input_top_dev, EV_SYN, SYN_REPORT, 0);
	top_press_status = val;
	return 0;
}

/* ---- interrupt / worker ------------------------------------------------- */

int eint_init(void)
{
	struct task_struct *task;

	init_waitqueue_head(&cs_press_waiter);
	task = kthread_create_on_node(cs_press_event_handler, NULL, -1, "cs_press");
	if (!IS_ERR(task))
		wake_up_process(task);

	if (cs_irq_flag) {
		CS_INFO("cs_press Eint already disabled!\n");
	} else {
		cs_irq_flag = 1;
		disable_irq_nosync(cs_press_irq0_num);
	}
	CS_INFO("init_irq ok");
	return 0;
}

static int cs_press_event_handler(void *data)
{
	while (!kthread_should_stop()) {
		wait_event_interruptible(cs_press_waiter, cs_press_int_flag);
		cs_press_int_flag = 0;

		mutex_lock(&key_code_lock);
		fml_key_report();
		mutex_unlock(&key_code_lock);

		if (cs_irq_flag == 1) {
			cs_irq_flag = 0;
			enable_irq(cs_press_irq0_num);
		} else {
			CS_INFO("cs_press Eint already enabled!\n");
		}
	}
	return 0;
}

int eint_exit(void)
{
	input_unregister_device(cs_input_top_dev);
	input_free_device(cs_input_top_dev);
	input_unregister_device(cs_input_bottom_dev);
	input_free_device(cs_input_bottom_dev);
	return 0;
}

static void cs_press_rstpin_high(void)
{
	if (g_cs_press.rst_gpio > 0x1ff) {
		CS_ERR("gpio rst is invalid\n");
		return;
	}
	gpiod_set_raw_value(gpio_to_desc(g_cs_press.rst_gpio), 1);
	printk("\0013cs_press rst hight\n");
}

static void cs_press_rstpin_low(void)
{
	if (g_cs_press.rst_gpio > 0x1ff) {
		CS_ERR("gpio rst is invalid\n");
		return;
	}
	gpiod_set_raw_value(gpio_to_desc(g_cs_press.rst_gpio), 0);
	printk("\0013cs_press rst low\n");
}

int cs_press_reset_ic(void)
{
	CS_DBG("cs_press_reset_ic\n");
	rt_mutex_lock(&g_cs_press.client->adapter->bus_lock);
	cs_press_rstpin_high();
	msleep(100);
	cs_press_rstpin_low();
	msleep(80);
	rt_mutex_unlock(&g_cs_press.client->adapter->bus_lock);
	return 0;
}

/* ---- firmware update ---------------------------------------------------- */


int cs_press_fw_force_update(struct fw_array *fw)
{
	u8 magic[8];
	u8 tmp[256];
	u16 version, length;
	int i, ret = -1;

	memset(magic, 0, sizeof(magic));
	CS_INFO("fw update start\n");

	if (cs_irq_flag) {
		CS_INFO("cs_press Eint already disabled!\n");
	} else {
		cs_irq_flag = 1;
		disable_irq_nosync(cs_press_irq0_num);
	}

	version = be16_to_cpu(fw->version);
	length = be16_to_cpu(fw->length);
	*(u32 *)&magic[4] = 0x5aa555aa;
	*(u32 *)&magic[0] = 0x73534150;

	cs_press_reset_ic();
	cs_press_iic_write_double_reg(0, &magic[4], 4);
	msleep(1500);

	if (length >= 0x80) {
		for (i = 0; i < (length >> 7); i++) {
			ret = cs_press_iic_write_double_reg(i << 7,
							    fw->data + i * 0x80,
							    0x80);
			if (ret < 0) {
				CS_ERR("ERR:iic write failed\n");
				goto out;
			}
			msleep(10);
		}
	}

	if (length >> 8) {
		for (i = 0; i < (length >> 8); i++) {
			ret = cs_press_iic_read_double_reg(i << 8, tmp, 0x100);
			if (ret < 0) {
				CS_ERR("ERR:iic write failed\n");
				goto out;
			}
			{
				int j;

				for (j = 0; j < 0x100; j++) {
					if (tmp[j] != fw->data[i * 0x100 + j])
						break;
				}
				if (j != 0x100) {
					CS_ERR("ERR:check code data failed\n");
					ret = 0xff;
					goto out;
				}
			}
			msleep(5);
		}
	}

	cs_press_iic_write_double_reg(0, &magic[0], 4);
	msleep(50);
	cs_press_reset_ic();
	msleep(300);

	memset(tmp, 0, sizeof(tmp));
	cs_press_iic_read(CS_REG_FW_INFO, tmp, 6);
	{
		u16 read_version = be16_to_cpu(*(__be16 *)(tmp + 2));

		CS_INFO("update version:%x,last version:%x\n", version,
			read_version);
		if (read_version == version) {
			CS_INFO("Burning firmware success!\n");
			ret = 0;
		} else {
			CS_ERR("ERR:fw_read_version != fw_default_version\n");
			ret = 0xff;
		}
	}

out:
	if (cs_irq_flag == 1) {
		cs_irq_flag = 0;
		enable_irq(cs_press_irq0_num);
	} else {
		CS_INFO("cs_press Eint already enabled!\n");
	}
	g_cs_press.updating_flag = 0;
	return ret;
}

int cs_press_fw_high_version_update(struct fw_array *fw)
{
	u8 buf[256];
	u16 default_version, read_version;
	signed char ret;
	int i;

	memset(buf, 0, sizeof(buf));
	msleep(300);
	if (cs_press_iic_read(CS_REG_FW_INFO, buf, 6) < 0) {
		CS_ERR("read AP_VERSION_REG failed\n");
		default_version = 0;
		read_version = 0;
	} else {
		default_version = be16_to_cpu(fw->version);
		read_version = be16_to_cpu(*(__be16 *)(buf + 2));
	}

	if (read_version == default_version) {
		CS_INFO("f71 ic firmware version is same or higher,no need update!\n");
		g_cs_press.updating_flag = 0;
		return 1;
	}

	for (i = 0; i < 4; i++) {
		ret = (signed char)cs_press_fw_force_update(fw);
		if (ret < 0)
			CS_ERR("update failed,ret:%d\n", ret);
		if (!ret)
			break;
	}

	CS_INFO("update finished,default version:%x,read version:%x\n",
		default_version, read_version);
	return ret;
}

int fml_firmware_send_data(const unsigned char *data, unsigned int size)
{
	u16 length;
	int ret;

	if (!data) {
		CS_ERR("data buffer null:\n");
		goto end;
	}

	length = be16_to_cpu(*(__be16 *)(data + 0xe));
	CS_INFO("[fw file len:%x,fw body len: %x]\n", size, length);

	if (!length) {
		CS_ERR("[err!fw body len err!len=%x]\n", size);
		goto end;
	}
	if ((unsigned int)(length + 0x100) != size) {
		CS_ERR("[err!fw file len err! len=%x]\n", size);
		goto end;
	}

	g_cs_press.updating_flag = 1;
	if (g_cs_press.update_type == 1) {
		CS_INFO("fw force update\n");
		ret = cs_press_fw_force_update((struct fw_array *)data);
		g_cs_press.updating_flag = 0;
	} else {
		CS_INFO("fw high version update\n");
		ret = cs_press_fw_high_version_update((struct fw_array *)data);
	}

	if (ret < 0) {
		CS_ERR("Burning firmware fails!\n");
		return -1;
	}
	return 0;

end:
	CS_INFO("end\n");
	return -1;
}

static void fml_firmware_config_cb(const struct firmware *fw, void *context)
{
	if (!fw)
		return;

	if (fml_firmware_send_data(fw->data, fw->size) < 0) {
		CS_ERR("firmware send data err:%d\n", -1);
		release_firmware(fw);
		msleep(10);
		CS_INFO("end\n");
	}
}

int fml_fw_update_by_file(void)
{
	void *context;
	int ret;

	CS_INFO("fml_fw_update_by_file start\n");
	context = devm_kzalloc(&g_cs_press.client->dev, 792, GFP_KERNEL);
	if (!context) {
		CS_ERR("devm_kzalloc failed\n");
		return -1;
	}
	*(struct i2c_client **)((char *)context + 0x20) = g_cs_press.client;

	ret = request_firmware_nowait(THIS_MODULE, true, "cspress_f71fw.nfw",
				      &g_cs_press.client->dev, GFP_KERNEL,
				      context, fml_firmware_config_cb);
	devm_kfree(&g_cs_press.client->dev, context);

	if (ret) {
		CS_ERR("request_firmware_nowait failed:%d\n", ret);
		return -1;
	}
	CS_INFO("fml_fw_update_by_file end\n");
	return 0;
}

/* ---- register read helpers --------------------------------------------- */

int cs_press_read_fw_info(struct CS_FW_INFO_Def *fw_info)
{
	u8 buf[256];
	int ret = 0;

	memset(buf, 0, sizeof(buf));
	if (!fw_info)
		CS_ERR("ERR:point fw_info NULL\n");

	cs_press_iic_rw_test(0x67);
	cs_press_iic_read(0x03, buf, 2);
	CS_DEBUG("%x,%x\n", buf[0], buf[1]);
	CS_DEBUG("%x\n", *(u16 *)buf);
	fw_info->manufacturer_id = *(u16 *)buf;

	cs_press_iic_read(0x04, buf, 2);
	ret |= 0;
	fw_info->module_id = *(u16 *)buf;

	ret |= cs_press_iic_read(CS_REG_FW_INFO, buf, 6);
	if (!(ret & 0xff))
		fw_info->fw_version = be16_to_cpu(*(__be16 *)(buf + 2));
	return ret;
}

int cs_press_set_device_wakeup(void)
{
	unsigned char val = 1;
	int i, ret = 0;

	for (i = 0; i < 4; i++) {
		ret = cs_press_iic_write(0x06, &val, 1);
		if (!(ret & 0xff))
			break;
		msleep(1);
	}
	return ret;
}

int cs_press_set_device_sleep(void)
{
	unsigned char wbuf[3] = { 0x00, 0x01, 0xff };
	unsigned char rbuf[3] = { 0x00, 0xff, 0xff };
	int i, ret;

	for (i = 0; i < 5; i++) {
		ret = cs_press_iic_write(CS_REG_SLEEP, wbuf, 3);
		if (!(ret & 0xff)) {
			msleep(1);
			if (!cs_press_iic_read(CS_REG_SLEEP, rbuf, 3) &&
			    rbuf[0] == 0 && rbuf[1] == rbuf[2])
				return 0;
		}
		msleep(1);
	}
	return -1;
}

int cs_press_read_rawdata_init(void)
{
	unsigned char v;

	cs_press_iic_rw_test(0x67);
	v = 0;
	cs_press_iic_write(CS_REG_DEBUG_MODE, &v, 1);
	cs_press_iic_write(CS_REG_DEBUG_READY, &v, 1);
	v = 1;
	return cs_press_iic_write(CS_REG_DEBUG_MODE, &v, 1) < 0 ? 0xff : 0;
}


int cs_press_read_rawdata(struct CS_RAWDATA_Def *raw)
{
	unsigned char len = 0;
	unsigned char buf[32];
	int i, ret = 0;

	memset(buf, 0, sizeof(buf));
	memset(raw, 0, sizeof(*raw));
	cs_press_iic_read(CS_REG_DEBUG_READY, &len, 1);
	if ((unsigned char)(len - 1) > 0x0f) {
		CS_ERR("byte_num invalid:%d\n", len);
		ret = 0xff;
	} else if (len & 1) {
		ret = 0xff;
	} else if (cs_press_iic_read(CS_REG_DEBUG_DATA, buf, len) < 0) {
		CS_ERR("DEBUG_DATA_REG read failed\n");
		ret = 0xff;
	} else {
		for (i = 0; i < len / 2; i++)
			raw->rawdata[i] = *(u16 *)&buf[i * 2];
	}
	len = 0;
	cs_press_iic_write(CS_REG_DEBUG_READY, &len, 1);
	return ret;
}

int cs_press_read_processed_data_init(void)
{
	unsigned char v;

	cs_press_iic_rw_test(0x67);
	v = 0;
	cs_press_iic_write(CS_REG_DEBUG_MODE, &v, 1);
	cs_press_iic_write(CS_REG_DEBUG_READY, &v, 1);
	v = 20;
	return cs_press_iic_write(CS_REG_DEBUG_MODE, &v, 1) < 0 ? 0xff : 0;
}

int cs_press_read_processed_data(struct CS_PROCESSED_DATA_Def *data)
{
	unsigned char v = 0;
	u8 buf[16];
	int ret = 0xff;

	memset(buf, 0, sizeof(buf));
	if (cs_press_iic_read(CS_REG_DEBUG_READY, &v, 1) < 0)
		goto out;
	if (v != 0x0a)
		goto out;
	if (cs_press_iic_read(CS_REG_DEBUG_DATA, buf, 0x0a) < 0) {
		CS_ERR("DEBUG_DATA_REG read failed\n");
		goto out;
	}
	{
		u16 *p = (u16 *)buf;

		if (*(u16 *)(buf + 8) == (u16)(p[0] + p[1] + p[2] + p[3]))
			memcpy(data, buf, sizeof(*data));
	}
	ret = 0;
out:
	v = 0;
	cs_press_iic_write(CS_REG_DEBUG_READY, &v, 1);
	return ret;
}

int cs_press_read_ndt_debug_init(void)
{
	unsigned char v = 0;
	int i, ret = 0;

	cs_press_iic_rw_test(0x67);
	cs_press_iic_write(CS_REG_DEBUG_MODE, &v, 1);
	cs_press_iic_write(CS_REG_DEBUG_READY, &v, 1);
	v = 0xf8;
	for (i = 0; i < 5; i++) {
		if (cs_press_iic_write(CS_REG_DEBUG_MODE, &v, 1) >= 0) {
			ret = 0;
			break;
		}
		CS_ERR("DEBUG_MODE_REG write failed\n");
		ret = 0xff;
	}
	CS_INFO("debug init %d\n", ret);
	return ret;
}

int cs_press_read_calibration_factor(unsigned char ch_num, u16 *cal_factor)
{
	u8 buf[8];
	u8 v;
	int ret = 0xff;

	memset(buf, 0, sizeof(buf));
	if (!cal_factor) {
		CS_ERR("point cal_factor if NULL\n");
		return 0xff;
	}

	cs_press_iic_rw_test(0x67);
	v = 0;
	cs_press_iic_write(CS_REG_DEBUG_MODE, &v, 1);
	cs_press_iic_write(CS_REG_DEBUG_READY, &v, 1);
	v = CS_REG_CALI_FACTOR;
	if (cs_press_iic_write(CS_REG_DEBUG_MODE, &v, 1) < 0) {
		CS_ERR("DEBUG_MODE_REG write failed\n");
	}
	buf[0] = ch_num;
	if (cs_press_iic_write(CS_REG_DEBUG_DATA, buf, 2) < 0)
		CS_ERR("DEBUG_DATA_REG write failed\n");
	v = 2;
	if (cs_press_iic_write(CS_REG_DEBUG_READY, &v, 1) < 0)
		CS_ERR("DEBUG_READY_REG write failed\n");
	msleep(20);

	v = 0;
	if (cs_press_iic_read(CS_REG_DEBUG_READY, &v, 1) < 0)
		return 0xff;
	if (v != 4)
		return 0xff;
	if (cs_press_iic_read(CS_REG_DEBUG_DATA, buf, 4) < 0) {
		CS_ERR("DEBUG_DATA_REG read failed\n");
		return 0xff;
	}
	*cal_factor = *(u16 *)buf;
	ret = 0;
	return ret;
}

int cs_press_write_calibration_factor(unsigned char ch_num, u16 cal_factor)
{
	u8 buf[8];
	u8 v;
	int ret = 0xff;

	memset(buf, 0, sizeof(buf));
	cs_press_iic_rw_test(0x67);
	v = 0;
	cs_press_iic_write(CS_REG_DEBUG_MODE, &v, 1);
	cs_press_iic_write(CS_REG_DEBUG_READY, &v, 1);
	v = CS_REG_CALI_CFG;
	if (cs_press_iic_write(CS_REG_DEBUG_MODE, &v, 1) < 0) {
		CS_ERR("DEBUG_MODE_REG write failed\n");
	}
	buf[0] = ch_num;
	buf[1] = 0;
	buf[2] = cal_factor & 0xff;
	buf[3] = cal_factor >> 8;
	if (cs_press_iic_write(CS_REG_DEBUG_DATA, buf, 6) < 0)
		CS_ERR("DEBUG_DATA_REG write failed\n");
	v = 6;
	if (cs_press_iic_write(CS_REG_DEBUG_READY, &v, 1) < 0)
		CS_ERR("DEBUG_READY_REG write failed\n");
	msleep(60);

	{
		u16 rd = 0;
		cs_press_read_calibration_factor(ch_num, &rd);
		if (rd != cal_factor) {
			CS_ERR("set calibration factor failed\n");
			return 0xff;
		}
	}
	ret = 0;
	return ret;
}

int cs_press_calibration_enable(unsigned char ch_num)
{
	unsigned char v = ch_num + 1;

	cs_press_iic_rw_test(0x67);
	msleep(1);
	cs_press_iic_write(CS_REG_CALI_CMD, &v, 1);
	return 0;
}

int cs_press_calibration_disable(void)
{
	unsigned char v = 0;

	cs_press_iic_rw_test(0x67);
	msleep(1);
	cs_press_iic_write(CS_REG_CALI_CMD, &v, 1);
	return 0;
}

int cs_press_read_press_level(u16 *press_level)
{
	u8 buf[8];
	u8 v;
	int ret = 0xff;

	memset(buf, 0, sizeof(buf));
	if (!press_level) {
		CS_ERR("point press_level is NULL\n");
		return 0xff;
	}
	cs_press_iic_rw_test(0x67);
	v = 0;
	cs_press_iic_write(CS_REG_DEBUG_MODE, &v, 1);
	cs_press_iic_write(CS_REG_DEBUG_READY, &v, 1);
	v = CS_REG_PRESS_LEVEL;
	if (cs_press_iic_write(CS_REG_DEBUG_MODE, &v, 1) < 0)
		CS_ERR("DEBUG_MODE_REG write failed\n");
	if (cs_press_iic_write(CS_REG_DEBUG_DATA, buf, 2) < 0)
		CS_ERR("DEBUG_DATA_REG write failed\n");
	v = 2;
	if (cs_press_iic_write(CS_REG_DEBUG_READY, &v, 1) < 0)
		CS_ERR("DEBUG_READY_REG write failed\n");
	msleep(20);

	v = 0;
	if (cs_press_iic_read(CS_REG_DEBUG_READY, &v, 1) < 0)
		return 0xff;
	if (v != 4)
		return 0xff;
	if (cs_press_iic_read(CS_REG_DEBUG_DATA, buf, 4) < 0) {
		CS_ERR("DEBUG_DATA_REG read failed\n");
		return 0xff;
	}
	*press_level = *(u16 *)buf;
	ret = 0;
	return ret;
}

int cs_press_write_press_level(u16 press_level)
{
	u8 buf[8];
	u8 v;
	u16 rd = 0;

	memset(buf, 0, sizeof(buf));
	cs_press_iic_rw_test(0x67);
	v = 0;
	cs_press_iic_write(CS_REG_DEBUG_MODE, &v, 1);
	cs_press_iic_write(CS_REG_DEBUG_READY, &v, 1);
	v = CS_REG_PRESS_CFG;
	if (cs_press_iic_write(CS_REG_DEBUG_MODE, &v, 1) < 0)
		CS_ERR("DEBUG_MODE_REG write failed\n");
	buf[0] = 0;
	buf[1] = 0;
	buf[2] = press_level & 0xff;
	buf[3] = press_level >> 8;
	if (cs_press_iic_write(CS_REG_DEBUG_DATA, buf, 6) < 0)
		CS_ERR("DEBUG_DATA_REG write failed\n");
	v = 6;
	if (cs_press_iic_write(CS_REG_DEBUG_READY, &v, 1) < 0)
		CS_ERR("DEBUG_READY_REG write failed\n");
	msleep(60);
	cs_press_read_press_level(&rd);
	return rd != press_level ? -1 : 0;
}

int cs_press_calibration_check(struct CS_CALIBRATION_RESULT_Def *calibration_result)
{
	u8 buf[16];
	u8 v;
	int ret = 0;

	memset(buf, 0, sizeof(buf));
	if (!calibration_result) {
		CS_ERR("point calibration_result is NULL\n");
		return -1;
	}
	v = CS_REG_CALI_CHECK;
	if (cs_press_iic_write(CS_REG_DEBUG_MODE, &v, 1) < 0) {
		CS_ERR("DEBUG_MODE_REG write failed\n");
		return 0xff;
	}
	v = 0;
	if (cs_press_iic_read(CS_REG_DEBUG_READY, &v, 1) < 0)
		return 0xff;
	if (v != 0x0a)
		return ret;
	if (cs_press_iic_read(CS_REG_DEBUG_DATA, buf, 0x0a) < 0) {
		CS_ERR("DEBUG_DATA_REG read failed\n");
		return 0xff;
	}
	memcpy(calibration_result, buf, 0x0a);
	if (calibration_result->calibration_progress == 0xff)
		ret = 3;
	else if (calibration_result->calibration_progress == 0xf2)
		ret = 2;
	else if (calibration_result->calibration_progress > 0xef)
		ret = 1;
	return ret;
}

int cs_press_read_noise_init(u16 ch_num)
{
	u8 buf[8];
	u8 v;
	int ret = 0;

	memset(buf, 0, sizeof(buf));
	cs_press_iic_rw_test(0x67);
	v = 0;
	cs_press_iic_write(CS_REG_DEBUG_MODE, &v, 1);
	cs_press_iic_write(CS_REG_DEBUG_READY, &v, 1);
	v = 0x11;
	if (cs_press_iic_write(CS_REG_DEBUG_MODE, &v, 1) < 0) {
		CS_ERR("DEBUG_MODE_REG write failed\n");
		ret = 0xff;
	}
	*(u16 *)buf = ch_num;
	if (cs_press_iic_write(CS_REG_DEBUG_DATA, buf, 2) < 0) {
		CS_ERR("DEBUG_DATA_REG write failed\n");
		ret = 0xff;
	}
	v = 2;
	if (cs_press_iic_write(CS_REG_DEBUG_READY, &v, 1) < 0) {
		CS_ERR("DEBUG_READY_REG write failed\n");
		ret |= 0xff;
	}
	return ret;
}

int cs_press_read_noise(struct CS_NOISE_DATA_Def *noise_data)
{
	u8 buf[16];
	u8 v = 0;
	int ret = 0xff;

	memset(buf, 0, sizeof(buf));
	if (!noise_data) {
		CS_ERR("point noise_data is NULL\n");
		return 0xff;
	}
	cs_press_iic_rw_test(0x67);
	if (cs_press_iic_read(CS_REG_DEBUG_READY, &v, 1) < 0)
		return 0xff;
	if (v != 6)
		return 0xff;
	if (cs_press_iic_read(CS_REG_DEBUG_DATA, buf, 6) < 0) {
		CS_ERR("DEBUG_DATA_REG read failed\n");
		goto out;
	}
	memcpy(noise_data, buf, 6);
	ret = 0;
out:
	return ret;
}

int cs_press_read_offset(struct CS_OFFSET_DATA_Def *offset_data)
{
	u8 buf[8];
	u8 v = 0;
	int ret = 0xff;

	memset(buf, 0, sizeof(buf));
	if (!offset_data) {
		CS_ERR("point offset_data is NULL\n");
		return 0xff;
	}
	cs_press_iic_rw_test(0x67);
	v = 0;
	cs_press_iic_write(CS_REG_DEBUG_MODE, &v, 1);
	cs_press_iic_write(CS_REG_DEBUG_READY, &v, 1);
	v = CS_REG_OFFSET;
	if (cs_press_iic_write(CS_REG_DEBUG_MODE, &v, 1) < 0)
		CS_ERR("DEBUG_MODE_REG write failed\n");
	v = 0;
	if (cs_press_iic_write(CS_REG_DEBUG_READY, &v, 1) < 0)
		CS_ERR("DEBUG_READY_REG write failed\n");
	msleep(50);

	v = 0;
	if (cs_press_iic_read(CS_REG_DEBUG_READY, &v, 1) < 0)
		return 0xff;
	if (v != 2)
		return 0xff;
	if (cs_press_iic_read(CS_REG_DEBUG_DATA, buf, 2) < 0) {
		CS_ERR("DEBUG_DATA_REG read failed\n");
		return 0xff;
	}
	memcpy(offset_data, buf, 2);
	ret = 0;
	return ret;
}

int cs_press_read_sensor_status(struct CS_SENSOR_STATUS_Def *sensor_status)
{
	u8 buf[8];
	u8 v = 0;

	memset(buf, 0, sizeof(buf));
	if (!sensor_status) {
		CS_ERR("point sensor_status is NULL\n");
		return 0xff;
	}
	cs_press_iic_rw_test(0x67);
	v = 0;
	cs_press_iic_write(CS_REG_DEBUG_MODE, &v, 1);
	cs_press_iic_write(CS_REG_DEBUG_READY, &v, 1);
	if (cs_press_iic_write(CS_REG_DEBUG_READY, &v, 1) < 0)
		CS_ERR("DEBUG_READY_REG write failed\n");
	v = CS_REG_SENSOR_STATUS;
	if (cs_press_iic_write(CS_REG_DEBUG_MODE, &v, 1) < 0)
		CS_ERR("DEBUG_MODE_REG write failed\n");
	msleep(50);
	v = 0;
	if (cs_press_iic_read(CS_REG_DEBUG_READY, &v, 1) < 0)
		return 0xff;
	if (v != 1)
		return 0xff;
	if (cs_press_iic_read(CS_REG_DEBUG_DATA, buf, 1) < 0)
		return 0xff;
	sensor_status->status[0] = buf[0];
	return 0;
}

int cs_write_calibration_command(unsigned char *data)
{
	u8 v;
	int ret = 0;

	if (!data) {
		CS_ERR("point data is NULL\n");
		return 0xff;
	}
	cs_press_iic_rw_test(0x67);
	v = 0;
	cs_press_iic_write(CS_REG_DEBUG_MODE, &v, 1);
	cs_press_iic_write(CS_REG_DEBUG_READY, &v, 1);
	v = 0x14;
	if (cs_press_iic_write(CS_REG_DEBUG_MODE, &v, 1) < 0)
		CS_ERR("DEBUG_MODE_REG write failed\n");
	if (cs_press_iic_read(CS_REG_DEBUG_DATA, data, 2) < 0) {
		CS_ERR("DEBUG_DATA_REG read failed\n");
		ret = 0xff;
	}
	return ret;
}

int cs_read_boot_version(unsigned char *version_data)
{
	if (!version_data) {
		CS_ERR("point version_data is NULL\n");
		return 0xff;
	}
	cs_press_reset_ic();
	return cs_press_iic_read_double_reg(0xf100, version_data, 4);
}

int cs_set_press_threshold(unsigned int left_val, unsigned int right_val)
{
	u8 buf[8];
	u8 hi_l = left_val >> 8, hi_r = right_val >> 8;
	int i, ret = 0;

	memset(buf, 0, sizeof(buf));
	buf[0] = left_val;
	buf[1] = hi_l;
	buf[2] = right_val;
	buf[3] = hi_r;
	buf[5] = (u8)(-3 - hi_r - (left_val + right_val + hi_l));

	for (i = 0; i < 4; i++) {
		ret = cs_press_iic_write(CS_REG_PRESS_TRIG, buf, 8);
		if (!(ret & 0xff))
			break;
		msleep(1);
	}
	CS_DEBUG("write press trig:ok %d %d\n", left_val, right_val);
	return ret;
}

int cs_press_init(void)
{
	u8 buf[8];

	CS_INFO("cs driver ver %s\n", cs_driver_ver);
	cs_press_reset_ic();
	memset(buf, 0, sizeof(buf));
	cs_press_iic_read(0xf1, buf, 2);
	return 0;
}

/* ---- debug channel ----------------------------------------------------- */

int set_debug_mode(unsigned char regAddress, unsigned char data)
{
	unsigned char v = data;
	int ret;

	ret = cs_press_iic_write(regAddress, &v, 1);
	if (!ret)
		CS_DEBUG("reg = 0x%x, data = 0x%x, len = %d\n", regAddress, data, 1);
	else
		CS_DEBUG("reg = 0x%x, data = 0x%x, len = %d, err\n", regAddress, data, 1);

	v = 0;
	ret |= cs_press_iic_write(CS_REG_DEBUG_READY, &v, 1);
	if (!ret)
		CS_DEBUG("reg = 0x%x, data = 0x%x, len = %d\n", CS_REG_DEBUG_READY, v, 1);
	else
		CS_DEBUG("reg = 0x%x, data = 0x%x, len = %d, err\n", CS_REG_DEBUG_READY, v, 1);
	return ret;
}

int get_debug_data_ready(unsigned char regAddress)
{
	unsigned char v = 0;
	int ret;

	ret = cs_press_iic_read(regAddress, &v, 1);
	if (!ret)
		CS_DEBUG("reg = 0x%x, data = 0x%x, len = %d\n", regAddress, v, 1);
	else
		CS_DEBUG("reg = 0x%x, data = 0x%x, len = %d, err\n", regAddress, v, 1);
	return v;
}

int get_debug_data(unsigned char regAddress, unsigned char *data, int len)
{
	unsigned char *tmp;
	int ret;

	tmp = kmalloc(len, GFP_KERNEL);
	if (!tmp) {
		CS_ERR("kmalloc fails. line : %d\n", __LINE__);
		return -1;
	}
	memset(tmp, 0, len);
	ret = cs_press_iic_read(regAddress, tmp, len);
	if (!ret) {
		int i;

		CS_DEBUG("reg = 0x%x, data = 0x%x, len = %d\n", regAddress, tmp[0], len);
		for (i = 0; i < len; i++)
			data[i] = tmp[i];
	}
	kfree(tmp);
	return ret;
}

/* ---- device tree / irq ------------------------------------------------- */

int cs_check_i2c(void)
{
	int i;

	for (i = 0; i < 3; i++) {
		if (cs_press_iic_rw_test(0x67) >= 0)
			return 1;
		msleep(50);
		CS_INFO("read fw ver fail!retry:%d\n", 2 - i);
	}

	cs_press_reset_ic();
	msleep(300);
	if (cs_press_iic_rw_test(0x67) >= 0)
		return 1;
	CS_INFO("reset fw fail!retry:%d\n", 2);
	cs_press_reset_ic();
	msleep(300);
	if (cs_press_iic_rw_test(0x67) >= 0)
		return 1;
	CS_INFO("reset fw fail!retry:%d\n", 1);
	cs_press_reset_ic();
	msleep(300);
	if (cs_press_iic_rw_test(0x67) >= 0)
		return 1;
	CS_INFO("reset fw fail!retry:%d\n", 0);
	return -1;
}

int cs_parse_dts(struct i2c_client *client)
{
	struct device_node *np = client->dev.of_node;
	struct regulator *vdd;
	int ret;

	CS_DBG("cs_parse_dts\n");

	cs_press_irq0_gpio = of_get_named_gpio_flags(np, "irq0-gpio", 0, NULL);
	if (cs_press_irq0_gpio >= 0x200) {
		dev_err(&client->dev, "cs_press request_irq0 IRQ fail\n");
		CS_ERR("fail cs_press_irq0_gpio %d\n", cs_press_irq0_gpio);
		return -1;
	}
	CS_DEBUG("cs_press_irq0_gpio %d\n", cs_press_irq0_gpio);
	if (gpio_request(cs_press_irq0_gpio, "cs-press-irq0"))
		dev_err(&client->dev, "cs_press request_irq0 IRQ fail !,ret=%d.\n", -1);

	cs_press_irq0_num = gpiod_to_irq(gpio_to_desc(cs_press_irq0_gpio));
	if (cs_press_irq0_num < 0) {
		CS_ERR("failed to  cs_press_irq_num %d\n", cs_press_irq0_num);
		return -1;
	}
	CS_DEBUG("cs_press_irq0_num %d\n", cs_press_irq0_num);

	init_waitqueue_head(&cs_press_waiter);
	ret = request_threaded_irq(cs_press_irq0_num, NULL,
				   cs_press_interrupt_handler,
				   IRQF_TRIGGER_RISING | IRQF_TRIGGER_FALLING | IRQF_ONESHOT,
				   "ndt_top_irq", NULL);
	if (ret >= 1)
		dev_err(&client->dev, "cs_press request_irq0 IRQ fail !,ret=%d\n", ret);

	g_cs_press.rst_gpio = of_get_named_gpio_flags(np, "reset-gpio", 0, NULL);
	if (g_cs_press.rst_gpio >= 0x200) {
		dev_err(&client->dev, "cs_press request_rst fail\n");
	} else {
		if (gpio_request(g_cs_press.rst_gpio, "reset-gpio"))
			dev_err(&client->dev, "cs_press request rst fail !,ret=%d.\n", -1);
		gpiod_direction_output_raw(gpio_to_desc(g_cs_press.rst_gpio), 0);
		msleep(50);
		gpiod_set_raw_value(gpio_to_desc(g_cs_press.rst_gpio), 0);
	}

	g_cs_press.power_gpio = of_get_named_gpio_flags(np, "enable3v3_gpio", 0, NULL);
	if (g_cs_press.power_gpio >= 0x200) {
		dev_err(&client->dev, "cs_press enable3v3_gpio fail\n");
	} else {
		gpio_free(g_cs_press.power_gpio);
		udelay(5000);
		if (gpio_request(g_cs_press.power_gpio, "enable3v3_gpio"))
			dev_err(&client->dev, "cs_press request enable3v3_gpio fail !,ret=%d.\n", -1);
		gpiod_direction_output_raw(gpio_to_desc(g_cs_press.power_gpio), 0);
		msleep(50);
		gpiod_set_raw_value(gpio_to_desc(g_cs_press.power_gpio), 1);
	}

	vdd = regulator_get(&client->dev, "vdd_2v8");
	if (!vdd) {
		dev_err(&client->dev, "%s: vdd_2v8 is NULL\n", __func__);
	} else {
		dev_err(&client->dev, "%s:vdd_2v8 is not NULL\n", __func__);
		if (regulator_enable(vdd))
			dev_err(&client->dev, "%s: vdd_2v8 enable fail\n", __func__);
	}
	CS_INFO("end---\n");
	return 0;
}

irqreturn_t cs_press_interrupt_handler(int irq, void *dev_id)
{
	cs_press_int_flag = 1;
	if (!cs_irq_flag) {
		cs_irq_flag = 1;
		disable_irq_nosync(cs_press_irq0_num);
		__wake_up(&cs_press_waiter, TASK_NORMAL, 1, NULL);
		return IRQ_HANDLED;
	}
	CS_INFO("cs_press Eint already disabled!\n");
	__wake_up(&cs_press_waiter, TASK_NORMAL, 1, NULL);
	return IRQ_HANDLED;
}

int cs_unregister_dts(void)
{
	if (g_cs_press.power_gpio <= 0x1ff) {
		gpio_free(g_cs_press.power_gpio);
		CS_DEBUG("reset gpio free\n");
	}
	if (cs_press_irq0_gpio <= 0x1ff) {
		free_irq(cs_press_irq0_num, fb_regist);
		gpio_free(cs_press_irq0_gpio);
		CS_DEBUG("irq0 gpio free\n");
		fb_regist = NULL;
	}
	return 0;
}

/* ---- misc / proc ------------------------------------------------------- */

static int csa37f71_open(struct inode *inode, struct file *filp)
{
	CS_DEBUG("csa37f71_open\n");
	return g_cs_press.client ? 0 : -1;
}

static int csa37f71_release(struct inode *inode, struct file *filp)
{
	return 0;
}

static ssize_t csa37f71_read(struct file *filp, char __user *buf,
			     size_t count, loff_t *ppos)
{
	unsigned char reg;
	unsigned char *tmp;
	int ret;

	tmp = kmalloc(count, GFP_KERNEL);
	if (!tmp)
		return -ENOMEM;
	if (copy_from_user(&reg, buf, 1)) {
		kfree(tmp);
		return -EFAULT;
	}
	ret = cs_press_iic_read(reg, tmp, count);
	if (ret < 0) {
		kfree(tmp);
		return -1;
	}
	if (copy_to_user(buf + 1, tmp, count)) {
		kfree(tmp);
		return -EFAULT;
	}
	kfree(tmp);
	return count;
}

static ssize_t csa37f71_write(struct file *filp, const char __user *buf,
			      size_t count, loff_t *ppos)
{
	unsigned char reg;
	unsigned char *tmp;
	int ret;

	tmp = kmalloc(count, GFP_KERNEL);
	if (!tmp)
		return -ENOMEM;
	if (copy_from_user(&reg, buf, 1)) {
		kfree(tmp);
		return -EFAULT;
	}
	if (copy_from_user(tmp, buf + 1, count)) {
		kfree(tmp);
		return -EFAULT;
	}
	ret = cs_press_iic_write(reg, tmp, count);
	kfree(tmp);
	return ret < 0 ? ret : 0;
}

/* generic 15-entry procfs table (names in .rodata+0x2f8, ops in +0x5e8) */
static const char proc_list[15][50] = {
	"fw_info",
	"read_boot_version",
	"fw_update_file",
	"rw_reg",
	"cs_iic_test",
	"read_rawdata",
	"read_cali_coef",
	"read_force_data",
	"read_effic_force_value",
	"force_update_fw",
	"left_press_trig",
	"right_press_trig",
	"press_game_switch",
	"sleep",
	"cal_data",
};

static int cs_proc_fw_info_show(struct seq_file *m, void *v);
static int cs_read_boot_version_show(struct seq_file *m, void *v);
static int cs_proc_show(struct seq_file *m, void *v);
static int cs_proc_rw_reg_show(struct seq_file *m, void *v);
static int cs_proc_get_rawdata_show(struct seq_file *m, void *v);
static int cs_proc_calibration_param_show(struct seq_file *m, void *v);
static int cs_proc_get_forcedata_show(struct seq_file *m, void *v);
static int cs_proc_get_effic_forcevalue_show(struct seq_file *m, void *v);
static int cs_force_update_fw_show(struct seq_file *m, void *v);
static int cs_read_left_press_trig_show(struct seq_file *m, void *v);
static int cs_read_right_press_trig_show(struct seq_file *m, void *v);
static int cs_read_game_switch_show(struct seq_file *m, void *v);
static int cs_read_sleep_status_show(struct seq_file *m, void *v);
static int cs_proc_Calibration_status_show(struct seq_file *m, void *v);

static int cs_proc_fw_info_open(struct inode *inode, struct file *file)
{
	if (!file)
		return -1;
	return single_open(file, cs_proc_fw_info_show, NULL);
}

static int cs_proc_read_boot_version_open(struct inode *inode, struct file *file)
{
	return single_open(file, cs_read_boot_version_show, NULL);
}

static int cs_proc_open(struct inode *inode, struct file *file)
{
	return single_open(file, cs_proc_show, NULL);
}

static int cs_proc_rw_reg_open(struct inode *inode, struct file *file)
{
	CS_INFO("reg open start\n");
	return single_open(file, cs_proc_rw_reg_show, NULL);
}

static int cs_proc_get_rawdata_open(struct inode *inode, struct file *file)
{
	if (!file)
		return -1;
	return single_open(file, cs_proc_get_rawdata_show, NULL);
}

static int cs_proc_calicoef_open(struct inode *inode, struct file *file)
{
	if (!file)
		return -1;
	return single_open(file, cs_proc_calibration_param_show, NULL);
}

static int cs_proc_get_forcedata_open(struct inode *inode, struct file *file)
{
	if (!file) {
		CS_ERR("filp is null\n");
		return -1;
	}
	return single_open(file, cs_proc_get_forcedata_show, NULL);
}

static int cs_proc_get_effic_forcevalue_open(struct inode *inode, struct file *file)
{
	if (!file) {
		CS_ERR("filp is null\n");
		return -1;
	}
	return single_open(file, cs_proc_get_effic_forcevalue_show, NULL);
}

static int cs_proc_force_update_fw(struct inode *inode, struct file *file)
{
	if (!file) {
		CS_ERR("filp is null\n");
		return -1;
	}
	return single_open(file, cs_force_update_fw_show, NULL);
}

static int cs_proc_read_left_press_gear_open(struct inode *inode, struct file *file)
{
	return single_open(file, cs_read_left_press_trig_show, NULL);
}

static int cs_proc_read_right_press_trig_open(struct inode *inode, struct file *file)
{
	return single_open(file, cs_read_right_press_trig_show, NULL);
}

static int cs_proc_read_game_switch_open(struct inode *inode, struct file *file)
{
	return single_open(file, cs_read_game_switch_show, NULL);
}

static int cs_proc_read_sleep_status_open(struct inode *inode, struct file *file)
{
	return single_open(file, cs_read_sleep_status_show, NULL);
}

static int cs_proc_Calibration_status_open(struct inode *inode, struct file *file)
{
	if (!file)
		return -1;
	return single_open(file, cs_proc_Calibration_status_show, NULL);
}

/* ---- procfs handlers --------------------------------------------------- */

static ssize_t cs_proc_write(struct file *filp, const char __user *buf,
			     size_t count, loff_t *ppos)
{
	char *tmp;

	tmp = kmalloc(count, GFP_KERNEL);
	if (!tmp)
		return count;
	if (copy_from_user(tmp, buf, count)) {
		memset(tmp + (count - 0), 0, 0);
		kfree(tmp);
		return count;
	}
	kfree(tmp);
	return count;
}

static ssize_t cs_proc_fw_file_update_write(struct file *filp,
					    const char __user *buf,
					    size_t count, loff_t *ppos)
{
	char *tmp;
	int ret;

	CS_DEBUG("cs_proc_fw_file_update_write!\n");
	tmp = kmalloc(count, GFP_KERNEL);
	if (!tmp)
		return count;
	if (copy_from_user(tmp, buf, count)) {
		kfree(tmp);
		return count;
	}
	g_cs_press.update_type = (tmp[0] == 0x32);
	ret = fml_fw_update_by_file();
	if (!ret)
		CS_INFO("pass!\n");
	else
		CS_ERR("%d,failed!\n", ret);
	kfree(tmp);
	return count;
}

static ssize_t cs_proc_rw_reg_write(struct file *filp, const char __user *buf,
				    size_t count, loff_t *ppos)
{
	char *tmp, *p, *end;
	unsigned int val = 0;
	int idx = 0, state = 0;

	CS_INFO("reg write start\n");
	if (!count) {
		CS_ERR("PARAM invalid\n");
		return count;
	}
	tmp = kmalloc(count, GFP_KERNEL);
	if (!tmp)
		return count;
	if (copy_from_user(tmp, buf, count)) {
		kfree(tmp);
		return count;
	}
	end = tmp + count;
	for (p = tmp; p < end;) {
		CS_DEBUG("idx:%d\n", idx);
		p = strstr(p, "0x");
		if (!p) {
			CS_ERR("cant find firstc\n");
			break;
		}
		p[4] = 0;
		if (kstrtouint(p, 0, &val)) {
			CS_ERR("fail to covert digit\n");
			break;
		}
		if (idx == 0) {
			state = val;
			CS_ERR("set_mode:%d\n", val);
		} else {
			g_cs_press.read_reg_data[idx - 1] = val;
			CS_ERR("tempdata:%d\n", val);
		}
		idx++;
		p += 5;
	}
	(void)state;
	kfree(tmp);
	return count;
}

static ssize_t cs_proc_iic_rw_test_write(struct file *filp,
					 const char __user *buf,
					 size_t count, loff_t *ppos)
{
	char *tmp, *p;
	unsigned int val = 0;
	int ret;

	if (!count) {
		CS_ERR("argument err\n");
		return count;
	}
	tmp = kmalloc(count, GFP_KERNEL);
	if (!tmp)
		return count;
	if (copy_from_user(tmp, buf, count)) {
		kfree(tmp);
		return count;
	}
	p = strstr(tmp, "0x");
	if (!p) {
		CS_ERR("param format invalid\n");
		goto out;
	}
	p[4] = 0;
	if (kstrtouint(p, 0, &val)) {
		CS_ERR("param convert to int failed\n");
		goto out;
	}
	ret = cs_press_iic_rw_test(val);
	if (ret < 0)
		CS_ERR("iic_rw_test:err:%d\n", ret);
	else
		CS_ERR("iic_rw_test:ok:%d\n", ret);
out:
	kfree(tmp);
	return count;
}

static ssize_t cs_proc_left_press_trig_write(struct file *filp,
					     const char __user *buf,
					     size_t count, loff_t *ppos)
{
	char tmp[128] = {0};
	unsigned int val = 0, scaled;
	int ret;
	u8 data[8];

	if (count > 127) {
		CS_ERR("copy_from_user error\n");
		return count;
	}
	if (copy_from_user(tmp, buf, count)) {
		CS_ERR("copy_from_user error\n");
		return count;
	}
	if (kstrtouint(tmp, 10, &val)) {
		CS_ERR("err kstrtouint\n");
		return count;
	}
	CS_DEBUG("left trig %d\n", val);
	cs_press_iic_rw_test(0x67);
	memset(data, 0, sizeof(data));
	if (cs_press_iic_read(CS_REG_PRESS_TRIG, data, 8)) {
		CS_ERR("read left trig err\n");
		return count;
	}
	scaled = val * 3 * 2 / 100;
	data[0] = val & 0xff;
	data[1] = val >> 8;
	data[2] = scaled & 0xff;
	data[3] = scaled >> 8;
	ret = cs_press_iic_write(CS_REG_PRESS_TRIG, data, 8);
	if (ret) {
		CS_ERR("write left trig err\n");
		return count;
	}
	{
		u16 magic = 0xa55b;
		cs_press_iic_write(0x01, (u8 *)&magic, 2);
	}
	return count;
}

static ssize_t cs_proc_right_press_trig_write(struct file *filp,
					      const char __user *buf,
					      size_t count, loff_t *ppos)
{
	char tmp[128] = {0};
	unsigned int val = 0, scaled;
	int ret;
	u8 data[8];

	if (count > 127)
		return count;
	if (copy_from_user(tmp, buf, count)) {
		CS_ERR("copy_from_user error\n");
		return count;
	}
	if (kstrtouint(tmp, 10, &val)) {
		CS_ERR("err kstrtouint\n");
		return count;
	}
	CS_DEBUG("right trig %d\n", val);
	cs_press_iic_rw_test(0x67);
	memset(data, 0, sizeof(data));
	if (cs_press_iic_read(CS_REG_PRESS_TRIG, data, 8)) {
		CS_ERR("read right trig err\n");
		return count;
	}
	scaled = val * 3 * 2 / 100;
	data[4] = val & 0xff;
	data[5] = val >> 8;
	data[6] = scaled & 0xff;
	data[7] = scaled >> 8;
	ret = cs_press_iic_write(CS_REG_PRESS_TRIG, data, 8);
	if (ret) {
		CS_ERR("write right trig err\n");
		return count;
	}
	{
		u16 magic = 0xa55b;
		cs_press_iic_write(0x01, (u8 *)&magic, 2);
	}
	return count;
}

static ssize_t cs_proc_game_switch_write(struct file *filp,
					 const char __user *buf,
					 size_t count, loff_t *ppos)
{
	char tmp[128] = {0};
	unsigned int val = 0;
	u8 data;

	if (copy_from_user(tmp, buf, count)) {
		CS_ERR("copy_from_user error\n");
		return count;
	}
	if (kstrtouint(tmp, 10, &val)) {
		CS_ERR("err kstrtouint\n");
		return count;
	}
	if (val > 1) {
		CS_ERR("game_switch invalid %d\n", val);
		return count;
	}
	CS_DEBUG("switch mode err\n");
	cs_press_iic_rw_test(0x67);
	if (val)
		CS_ERR("enter game mode\n");
	else
		CS_ERR("exit game mode\n");
	data = val ? 2 : 0;
	cs_press_iic_write(CS_REG_SLEEP, &data, 1);
	{
		u16 magic = 0xab55;
		cs_press_iic_write(0x01, (u8 *)&magic, 2);
	}
	return count;
}

static ssize_t cs_proc_sleep_status_write(struct file *filp,
					  const char __user *buf,
					  size_t count, loff_t *ppos)
{
	char tmp[128] = {0};
	unsigned int val = 0;
	u8 data;

	if (copy_from_user(tmp, buf, count)) {
		CS_ERR("copy_from_user error\n");
		return count;
	}
	if (kstrtouint(tmp, 10, &val)) {
		CS_ERR("err kstrtouint\n");
		return count;
	}
	if (val > 1) {
		CS_ERR("set sleep status invalid %d\n", val);
		return count;
	}
	if (val)
		CS_DEBUG("forcetouch enter sleep\n");
	else
		CS_DEBUG("forcetouch exit sleep\n");
	cs_press_iic_rw_test(0x67);
	data = val ? 2 : 0;
	cs_press_iic_write(CS_REG_SLEEP, &data, 1);
	{
		u16 magic = 0xab55;
		cs_press_iic_write(0x01, (u8 *)&magic, 2);
	}
	return count;
}

static int cs_proc_fw_info_show(struct seq_file *m, void *v)
{
	struct CS_FW_INFO_Def fw_info;
	u8 buf[8] = {0};

	memset(&fw_info, 0, sizeof(fw_info));
	cs_press_iic_rw_test(0x67);
	cs_press_iic_read(CS_REG_FW_INFO, buf, 6);
	seq_printf(m, "fw_ver: %d %d %d %d\n", buf[0], buf[1], buf[2], buf[3]);
	seq_printf(m, "%d\n", *(u16 *)buf);
	CS_INFO("end\n");
	return 0;
}

static int cs_read_boot_version_show(struct seq_file *m, void *v)
{
	u8 version[4] = {0};

	cs_read_boot_version(version);
	return 0;
}

static int cs_proc_show(struct seq_file *m, void *v)
{
	return 0;
}

static int cs_proc_rw_reg_show(struct seq_file *m, void *v)
{
	printk("\0013cs_press set rst_gpio\n");
	gpiod_set_raw_value(gpio_to_desc(g_cs_press.rst_gpio), 1);
	msleep(2000);
	gpiod_set_raw_value(gpio_to_desc(g_cs_press.rst_gpio), 0);
	msleep(2000);
	return 0;
}

static int cs_proc_get_rawdata_show(struct seq_file *m, void *v)
{
	struct CS_RAWDATA_Def raw;
	int i;

	memset(&raw, 0, sizeof(raw));
	cs_press_iic_rw_test(0x67);
	{
		u8 v = CS_REG_DEBUG_DATA;
		cs_press_iic_write(CS_REG_DEBUG_MODE, &v, 1);
	}
	msleep(5);
	{
		u8 v = 0;
		if (cs_press_iic_read(CS_REG_DEBUG_READY, &v, 1) < 0 || v != 0x40) {
			seq_printf(m, "Data is not ready yet!\n");
			return 0;
		}
	}
	cs_press_read_rawdata(&raw);
	for (i = 0; i < 8; i++)
		seq_printf(m, "raw_data %d = %d\n", i, raw.rawdata[i]);
	return 0;
}

static int cs_proc_calibration_param_show(struct seq_file *m, void *v)
{
	u8 buf[16] = {0};

	cs_press_iic_rw_test(0x67);
	cs_press_iic_read(0x24, buf, 8);
	seq_printf(m, "%d\n", *(u16 *)(buf + 0));
	seq_printf(m, "%d\n", *(u16 *)(buf + 2));
	seq_printf(m, "%d\n", *(u16 *)(buf + 4));
	seq_printf(m, "%d\n", *(u16 *)(buf + 6));
	seq_printf(m, "\n");
	return 0;
}

static int cs_proc_get_forcedata_show(struct seq_file *m, void *v)
{
	u8 buf[64] = {0};
	int i;

	cs_press_iic_rw_test(0x67);
	{
		u8 v = 0x21;
		cs_press_iic_write(CS_REG_DEBUG_MODE, &v, 1);
	}
	msleep(5);
	{
		u8 v = 0;
		cs_press_iic_read(CS_REG_DEBUG_READY, &v, 1);
	}
	cs_press_iic_read(CS_REG_DEBUG_DATA, buf, 32);
	seq_printf(m, "D0 : %d, D1 : %d, D2 : %d, len : %d\n",
		   buf[0], buf[1], buf[2], 32);
	{
		u8 v = 0;
		cs_press_iic_write(CS_REG_DEBUG_READY, &v, 1);
	}
	{
		u8 v = 0;
		cs_press_iic_write(CS_REG_DEBUG_MODE, &v, 1);
	}
	for (i = 0; i < 8; i++)
		seq_printf(m, "%d ", buf[i]);
	return 0;
}

static int cs_proc_get_effic_forcevalue_show(struct seq_file *m, void *v)
{
	u8 buf[64] = {0};
	int i;

	cs_press_iic_rw_test(0x67);
	{
		u8 v = 0x21;
		cs_press_iic_write(CS_REG_DEBUG_MODE, &v, 1);
	}
	msleep(5);
	{
		u8 v = 0;
		cs_press_iic_read(CS_REG_DEBUG_READY, &v, 1);
	}
	cs_press_iic_read(CS_REG_DEBUG_DATA, buf, 32);
	seq_printf(m, "effic_forcevalue:D0 : %d, D1 : %d, D2 : %d, len : %d\n",
		   buf[0], buf[1], buf[2], 32);
	{
		u8 v = 0;
		cs_press_iic_write(CS_REG_DEBUG_READY, &v, 1);
	}
	{
		u8 v = 0;
		cs_press_iic_write(CS_REG_DEBUG_MODE, &v, 1);
	}
	for (i = 0; i < 8; i++)
		seq_printf(m, "%d ", buf[i]);
	return 0;
}

static int cs_force_update_fw_show(struct seq_file *m, void *v)
{
	g_cs_press.update_type = 1;
	fml_fw_update_by_file();
	return 0;
}

static int cs_read_left_press_trig_show(struct seq_file *m, void *v)
{
	u8 data[8] = {0};

	cs_press_iic_rw_test(0x67);
	cs_press_iic_read(CS_REG_PRESS_TRIG, data, 8);
	seq_printf(m, "left trig %d\n", *(u16 *)(data + 0));
	seq_printf(m, "left trig %d\n", *(u16 *)(data + 2));
	seq_printf(m, "\n");
	return 0;
}

static int cs_read_right_press_trig_show(struct seq_file *m, void *v)
{
	u8 data[8] = {0};

	cs_press_iic_rw_test(0x67);
	cs_press_iic_read(CS_REG_PRESS_TRIG, data, 8);
	seq_printf(m, "right trig %d\n", *(u16 *)(data + 4));
	seq_printf(m, "right trig %d\n", *(u16 *)(data + 6));
	seq_printf(m, "\n");
	return 0;
}

static int cs_read_game_switch_show(struct seq_file *m, void *v)
{
	u8 val = 0;

	cs_press_iic_rw_test(0x67);
	if (cs_press_iic_read(CS_REG_SLEEP, &val, 1) < 0) {
		CS_ERR("read game mode err\n");
		return 0;
	}
	if (val == 2) {
		CS_DEBUG("read game mode %d\n", val);
		seq_printf(m, "game mode\n");
	} else {
		seq_printf(m, "not game mode\n");
	}
	return 0;
}

static int cs_read_sleep_status_show(struct seq_file *m, void *v)
{
	u8 val = 0;

	cs_press_iic_rw_test(0x67);
	if (cs_press_iic_read(CS_REG_SLEEP, &val, 1) < 0) {
		CS_ERR("read sleep status err\n");
		return 0;
	}
	if (val == 2)
		seq_printf(m, "forcetouch is sleep\n");
	else
		seq_printf(m, "forcetouch not sleep\n");
	return 0;
}

static int cs_proc_Calibration_status_show(struct seq_file *m, void *v)
{
	u8 val = 0;

	cs_press_iic_rw_test(0x67);
	if (cs_press_iic_read(0x52, &val, 1) < 0) {
		CS_ERR("read Calibration status err\n");
		return 0;
	}
	seq_printf(m, "%d\n", val);
	return 0;
}

static void cs_procfs_delete(void)
{
	int i;

	for (i = 0; i < 15; i++) {
		remove_proc_entry(proc_list[i], g_cs_press.p_proc_dir);
		CS_DEBUG("proc %s is removed", proc_list[i]);
	}
	remove_proc_entry("cs_press", NULL);
}

static const struct proc_ops proc_fops[15] = {
	[0] = { .proc_open = cs_proc_fw_info_open, .proc_read = seq_read, .proc_release = single_release },
	[1] = { .proc_open = cs_proc_read_boot_version_open, .proc_read = seq_read, .proc_write = cs_proc_write, .proc_release = single_release },
	[2] = { .proc_open = cs_proc_open, .proc_read = seq_read, .proc_write = cs_proc_fw_file_update_write, .proc_release = single_release },
	[3] = { .proc_open = cs_proc_rw_reg_open, .proc_read = seq_read, .proc_write = cs_proc_rw_reg_write, .proc_release = single_release },
	[4] = { .proc_open = cs_proc_open, .proc_read = seq_read, .proc_write = cs_proc_iic_rw_test_write, .proc_release = single_release },
	[5] = { .proc_open = cs_proc_get_rawdata_open, .proc_read = seq_read, .proc_release = single_release },
	[6] = { .proc_open = cs_proc_calicoef_open, .proc_read = seq_read, .proc_release = single_release },
	[7] = { .proc_open = cs_proc_get_forcedata_open, .proc_read = seq_read, .proc_release = single_release },
	[8] = { .proc_open = cs_proc_get_effic_forcevalue_open, .proc_read = seq_read, .proc_release = single_release },
	[9] = { .proc_open = cs_proc_force_update_fw, .proc_read = seq_read, .proc_release = single_release },
	[10] = { .proc_open = cs_proc_read_left_press_gear_open, .proc_read = seq_read, .proc_write = cs_proc_left_press_trig_write, .proc_release = single_release },
	[11] = { .proc_open = cs_proc_read_right_press_trig_open, .proc_read = seq_read, .proc_write = cs_proc_right_press_trig_write, .proc_release = single_release },
	[12] = { .proc_open = cs_proc_read_game_switch_open, .proc_read = seq_read, .proc_write = cs_proc_game_switch_write, .proc_release = single_release },
	[13] = { .proc_open = cs_proc_read_sleep_status_open, .proc_read = seq_read, .proc_write = cs_proc_sleep_status_write, .proc_release = single_release },
	[14] = { .proc_open = cs_proc_Calibration_status_open, .proc_read = seq_read, .proc_release = single_release },
};

/* ---- i2c driver -------------------------------------------------------- */

static const struct i2c_device_id csa37f71_id[] = {
	{ "cs_press", 0 },
	{ }
};
MODULE_DEVICE_TABLE(i2c, csa37f71_id);

static const struct of_device_id of_csa37f71_match[] = {
	{ .compatible = "meizu,cs_press_f71" },
	{ }
};

static int csa37f71_probe(struct i2c_client *client, const struct i2c_device_id *id)
{
	int ret, i;

	if (!i2c_check_functionality(client->adapter, I2C_FUNC_I2C)) {
		pr_err("cs_press i2c error\n");
		return 0;
	}
	CS_DEBUG("cs_press probe init!!\n");

	ret = misc_register(&csa37f71_misc);
	if (ret) {
		CS_ERR("misc_register error ret = %d\n", ret);
		if (cs_input_top_dev) {
			input_unregister_device(cs_input_top_dev);
			cs_input_top_dev = NULL;
		}
		if (cs_input_bottom_dev) {
			input_unregister_device(cs_input_bottom_dev);
			cs_input_bottom_dev = NULL;
		}
		return ret;
	}

	g_cs_press.client = client;
	ret = cs_parse_dts(client);
	if (ret) {
		CS_ERR("get_gpio_info failed\n");
		return -1;
	}

	g_cs_press.update_type = 0;
	g_cs_press.updating_flag = 0;
	g_cs_press.p_proc_dir = proc_mkdir("cs_press", NULL);
	if (g_cs_press.p_proc_dir) {
		for (i = 0; i < 15; i++) {
			if (!proc_create_data(proc_list[i], 0666,
					      g_cs_press.p_proc_dir,
					      &proc_fops[i], NULL)) {
				CS_ERR("proc %s create failed", proc_list[i]);
				remove_proc_entry("cs_press", NULL);
				break;
			}
		}
	}
	eint_init();
	CS_DEBUG("cs_press probe end!\n");
	return 0;
}

static void csa37f71_remove(struct i2c_client *client)
{
	CS_DEBUG("csa37f71_remove\n");
	cs_unregister_dts();
	cs_procfs_delete();
	if (cs_input_top_dev) {
		input_unregister_device(cs_input_top_dev);
		input_free_device(cs_input_top_dev);
	}
	if (cs_input_bottom_dev) {
		input_unregister_device(cs_input_bottom_dev);
		input_free_device(cs_input_bottom_dev);
	}
	misc_deregister(&csa37f71_misc);
	g_cs_press.client = NULL;
}

static const struct file_operations csa37f71_fops = {
	.owner = THIS_MODULE,
	.read = csa37f71_read,
	.write = csa37f71_write,
	.open = csa37f71_open,
	.release = csa37f71_release,
};

static struct miscdevice csa37f71_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "cs_press",
	.fops = &csa37f71_fops,
};

static struct i2c_driver csa37f71_driver = {
	.probe = csa37f71_probe,
	.remove = csa37f71_remove,
	.id_table = csa37f71_id,
	.driver = {
		.name = "cs_press",
		.of_match_table = of_csa37f71_match,
	},
};

static int __init csa37f71_init(void)
{
	if (get_boot_mode() == 2 || get_boot_mode() == 3) {
		pr_err("%s: boot mode isn't NORMAL.\n", __func__);
		return 0;
	}
	return i2c_register_driver(THIS_MODULE, &csa37f71_driver);
}

static void __exit csa37f71_exit(void)
{
	pr_err("[cs_press][DEBUG] [%s: %d] module exit\n", __func__, __LINE__);
	i2c_del_driver(&csa37f71_driver);
	cs_procfs_delete();
}

module_init(csa37f71_init);
module_exit(csa37f71_exit);

MODULE_INFO(intree, "Y");
MODULE_DESCRIPTION("CS_PRESS");
MODULE_AUTHOR("bsp_misc@meizu>");
MODULE_LICENSE("GPL");
