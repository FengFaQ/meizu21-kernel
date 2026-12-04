// SPDX-License-Identifier: GPL-2.0-only
/*
 * ADAPS Photonics AI11BA dToF sensor driver.
 */

#include <linux/device.h>
#include <linux/delay.h>
#include <linux/errno.h>
#include <linux/fs.h>
#include <linux/gpio.h>
#include <linux/i2c.h>
#include <linux/kernel.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/of_gpio.h>
#include <linux/slab.h>
#include <linux/sysfs.h>
#include <linux/uaccess.h>
#include <linux/version.h>

#include <linux/ai11ba_dtof.h>

#include "ai11ba_meizu_compat.h"

#define AI11BA_DRIVER_VERSION "Dtof_V2.1_Build20221202a"
#define AI11BA_MISC_NAME "dtof_only"
#define AI11BA_SYSFS_LINK_NAME "dtof"

#define AI11BA_REG_CHIP_ID 0x00
#define AI11BA_REG_RAM_ADDRESS 0xfe
#define AI11BA_REG_RAM_DATA 0xff

#define AI11BA_CHIP_ID_A118 0xa118
#define AI11BA_CHIP_ID_A11B 0xa11b

#define AI11BA_RESET_UNLOCK_REG 0xa2
#define AI11BA_RESET_UNLOCK_VALUE 0x37d3
#define AI11BA_RESET_CONFIG_REG 0xd0
#define AI11BA_RESET_CONFIG_VALUE 0x0008
#define AI11BA_RESET_START_REG 0xb1
#define AI11BA_RESET_START_VALUE 0x8141
#define AI11BA_VERIFY_TRIES 10
#define AI11BA_PROBE_TRIES 5

#define AI11BA_BATCH_MAX_MSGS (DTOF_BATCH_MAX_TRANSFERS * 2)
#define AI11BA_BATCH_WRITE_BYTES (1 + DTOF_BATCH_MAX_WORDS * 2)

struct dtof_transfer_function;

struct ai11ba_device {
	struct device *dev;
	struct i2c_client *client;
	struct gpio_desc *reset_gpiod;
	int reset_gpio;
	/* Stock-style I2C operation table (dtof_i2c_* family). */
	const struct dtof_transfer_function *ops;
	/* Serialize ioctl operations and reset sequences. */
	struct mutex ioctl_lock;
	struct miscdevice miscdev;
	bool misc_registered;
	bool sysfs_registered;
	bool meizu_link_registered;
	bool reset_state;
	u32 reset_count;
};

int s_module_load_state;
EXPORT_SYMBOL_GPL(s_module_load_state);

static int ai11ba_i2c_transfer(struct ai11ba_device *dtof,
			       struct i2c_msg *msgs, int num, bool bus_locked)
{
	int ret;

	if (bus_locked)
		ret = __i2c_transfer(dtof->client->adapter, msgs, num);
	else
		ret = i2c_transfer(dtof->client->adapter, msgs, num);

	if (ret == num)
		return 0;
	if (ret < 0)
		dev_err(dtof->dev, "I2C transfer failed: %d\n", ret);
	else
		dev_err(dtof->dev, "short I2C transfer: %d/%d\n", ret, num);

	return -EIO;
}

static int ai11ba_write_word_xfer(struct ai11ba_device *dtof, u8 reg,
				  u16 value, bool bus_locked)
{
	u8 data[] = { reg, value >> 8, value };
	struct i2c_msg msg = {
		.addr = dtof->client->addr,
		.len = sizeof(data),
		.buf = data,
	};

	return ai11ba_i2c_transfer(dtof, &msg, 1, bus_locked);
}

static int ai11ba_write_word(struct ai11ba_device *dtof, u8 reg, u16 value)
{
	return ai11ba_write_word_xfer(dtof, reg, value, false);
}

static int ai11ba_write_word_locked(struct ai11ba_device *dtof, u8 reg,
				    u16 value)
{
	return ai11ba_write_word_xfer(dtof, reg, value, true);
}

static int __maybe_unused ai11ba_write_block(struct ai11ba_device *dtof,
					     u8 reg, const u8 *data, u8 len)
{
	struct i2c_msg msg = {
		.addr = dtof->client->addr,
		.len = len + 1,
	};
	u8 *tx;
	int ret;

	tx = kmalloc(msg.len, GFP_KERNEL);
	if (!tx)
		return -ENOMEM;

	tx[0] = reg;
	memcpy(tx + 1, data, len);
	msg.buf = tx;
	ret = ai11ba_i2c_transfer(dtof, &msg, 1, false);
	kfree(tx);

	return ret;
}

static int ai11ba_read_word_xfer(struct ai11ba_device *dtof, u8 reg,
				 u16 *value, bool bus_locked)
{
	u8 address = reg;
	u8 raw[2] = { 0 };
	struct i2c_msg msgs[] = {
		{
			.addr = dtof->client->addr,
			.len = sizeof(address),
			.buf = &address,
		},
		{
			.addr = dtof->client->addr,
			.flags = I2C_M_RD,
			.len = sizeof(raw),
			.buf = raw,
		},
	};
	int ret;

	ret = ai11ba_i2c_transfer(dtof, msgs, ARRAY_SIZE(msgs), bus_locked);
	if (!ret)
		*value = raw[0] << 8 | raw[1];

	return ret;
}

static int ai11ba_read_word(struct ai11ba_device *dtof, u8 reg, u16 *value)
{
	return ai11ba_read_word_xfer(dtof, reg, value, false);
}

static int ai11ba_read_word_locked(struct ai11ba_device *dtof, u8 reg,
				   u16 *value)
{
	return ai11ba_read_word_xfer(dtof, reg, value, true);
}

static int __maybe_unused ai11ba_read_block(struct ai11ba_device *dtof,
					    u8 reg, u8 *data, u8 len)
{
	u8 address = reg;
	struct i2c_msg msgs[] = {
		{
			.addr = dtof->client->addr,
			.len = sizeof(address),
			.buf = &address,
		},
		{
			.addr = dtof->client->addr,
			.flags = I2C_M_RD,
			.len = len,
			.buf = data,
		},
	};

	return ai11ba_i2c_transfer(dtof, msgs, ARRAY_SIZE(msgs), false);
}

static int ai11ba_read_ram(struct ai11ba_device *dtof, u16 *data, u16 offset,
			   u16 len)
{
	u8 address[] = { AI11BA_REG_RAM_ADDRESS, offset >> 8, offset };
	u8 data_command = AI11BA_REG_RAM_DATA;
	struct i2c_msg msgs[] = {
		{
			.addr = dtof->client->addr,
			.len = sizeof(address),
			.buf = address,
		},
		{
			.addr = dtof->client->addr,
			.len = sizeof(data_command),
			.buf = &data_command,
		},
		{
			.addr = dtof->client->addr,
			.flags = I2C_M_RD,
			.len = len * sizeof(*data),
			.buf = (u8 *)data,
		},
	};
	int ret;
	u16 i;
	u8 *raw = (u8 *)data;

	if (!len)
		return 0;

	ret = ai11ba_i2c_transfer(dtof, msgs, ARRAY_SIZE(msgs), false);
	if (ret)
		return ret;

	for (i = 0; i < len; i++)
		data[i] = raw[i * 2] << 8 | raw[i * 2 + 1];

	return 0;
}

static int ai11ba_rw_batch(struct ai11ba_device *dtof,
			   struct dtof_rw_reg_batch *batch)
{
	struct i2c_msg *msgs;
	u8 *write_bufs;
	unsigned int msg_count = 0;
	unsigned int i;
	int ret = 0;

	if (batch->len > DTOF_BATCH_MAX_TRANSFERS)
		return -EINVAL;

	msgs = kcalloc(AI11BA_BATCH_MAX_MSGS, sizeof(*msgs), GFP_KERNEL);
	write_bufs = kcalloc(DTOF_BATCH_MAX_TRANSFERS,
			     AI11BA_BATCH_WRITE_BYTES, GFP_KERNEL);
	if (!msgs || !write_bufs) {
		ret = -ENOMEM;
		goto out;
	}

	for (i = 0; i < batch->len; i++) {
		struct dtof_registers *entry = &batch->reg_data[i];
		u8 *tx = write_bufs + i * AI11BA_BATCH_WRITE_BYTES;
		unsigned int word;

		if (entry->len > DTOF_BATCH_MAX_WORDS) {
			ret = -EINVAL;
			goto out;
		}

		if (entry->is_write) {
			tx[0] = entry->start_addr;
			for (word = 0; word < entry->len; word++) {
				tx[1 + word * 2] = entry->buf[word] >> 8;
				tx[2 + word * 2] = entry->buf[word];
			}
			msgs[msg_count++] = (struct i2c_msg) {
				.addr = dtof->client->addr,
				.len = 1 + entry->len * sizeof(entry->buf[0]),
				.buf = tx,
			};
		} else {
			msgs[msg_count++] = (struct i2c_msg) {
				.addr = dtof->client->addr,
				.len = sizeof(entry->start_addr),
				.buf = &entry->start_addr,
			};
			msgs[msg_count++] = (struct i2c_msg) {
				.addr = dtof->client->addr,
				.flags = I2C_M_RD,
				.len = entry->len * sizeof(entry->buf[0]),
				.buf = (u8 *)entry->buf,
			};
		}
	}

	if (msg_count)
		ret = ai11ba_i2c_transfer(dtof, msgs, msg_count, false);
	if (ret)
		goto out;

	for (i = 0; i < batch->len; i++) {
		struct dtof_registers *entry = &batch->reg_data[i];
		unsigned int word;
		u8 *raw = (u8 *)entry->buf;

		if (entry->is_write)
			continue;
		for (word = 0; word < entry->len; word++)
			entry->buf[word] =
				raw[word * 2] << 8 | raw[word * 2 + 1];
	}

out:
	kfree(write_bufs);
	kfree(msgs);
	return ret;
}

static int ai11ba_write_verify_locked(struct ai11ba_device *dtof, u8 reg,
				      u16 value)
{
	u16 readback;
	int attempt;
	int ret = -EIO;

	for (attempt = 0; attempt < AI11BA_VERIFY_TRIES; attempt++) {
		ret = ai11ba_write_word_locked(dtof, reg, value);
		if (ret)
			continue;
		ret = ai11ba_read_word_locked(dtof, reg, &readback);
		if (!ret && readback == value)
			return 0;
	}

	dev_err(dtof->dev, "register verify failed: 0x%02x=0x%04x\n",
		reg, value);
	return -EIO;
}

static int write_reg_with_verify_unlock(struct ai11ba_device *dtof, u8 reg,
					u16 value);

static void ai11ba_set_reset(struct ai11ba_device *dtof, bool high)
{
	gpiod_set_raw_value_cansleep(dtof->reset_gpiod, high);
	dtof->reset_state = high;
	dtof->reset_count++;
	if (high)
		usleep_range(1000, 2000);
	else
		usleep_range(75, 100);
}

static int ai11ba_reset(struct ai11ba_device *dtof, bool high)
{
	int ret;
	int start_ret;

	if (!high) {
		ai11ba_set_reset(dtof, false);
		return 0;
	}

	i2c_lock_bus(dtof->client->adapter, I2C_LOCK_SEGMENT);
	ai11ba_set_reset(dtof, true);

	ret = write_reg_with_verify_unlock(dtof, AI11BA_RESET_UNLOCK_REG,
					   AI11BA_RESET_UNLOCK_VALUE);
	if (ret)
		goto unlock;

	ret = write_reg_with_verify_unlock(dtof, AI11BA_RESET_CONFIG_REG,
					   AI11BA_RESET_CONFIG_VALUE);
	if (ret)
		goto unlock;

	start_ret = ai11ba_write_word_locked(dtof, AI11BA_RESET_START_REG,
					     AI11BA_RESET_START_VALUE);
	if (start_ret) {
		dev_warn(dtof->dev, "failed to start sensor: %d\n", start_ret);
		ret = start_ret;
	}

unlock:
	i2c_unlock_bus(dtof->client->adapter, I2C_LOCK_SEGMENT);
	return ret;
}

/*
 * Stock firmware exposes the transport through a dtof_i2c_* operation table.
 * Keep the same entry points and semantics on top of the sanitized transport.
 */
struct dtof_transfer_function {
	int (*write_word)(struct ai11ba_device *dtof, u8 reg, u16 value);
	int (*write_word_unlock)(struct ai11ba_device *dtof, u8 reg, u16 value);
	int (*write_block)(struct ai11ba_device *dtof, u8 reg, const u8 *data,
			   u8 len);
	int (*read_word)(struct ai11ba_device *dtof, u8 reg, u16 *value);
	int (*read_word_unlock)(struct ai11ba_device *dtof, u8 reg, u16 *value);
	int (*read_block)(struct ai11ba_device *dtof, u8 reg, u8 *data, u8 len);
	int (*read_ram_burst)(struct ai11ba_device *dtof, u16 *data, u16 offset,
			      u16 len);
	int (*rw_batch)(struct ai11ba_device *dtof,
			struct dtof_rw_reg_batch *batch);
	int (*lock)(struct ai11ba_device *dtof);
	int (*unlock)(struct ai11ba_device *dtof);
};

static int dtof_i2c_lock(struct ai11ba_device *dtof)
{
	i2c_lock_bus(dtof->client->adapter, I2C_LOCK_SEGMENT);
	return 0;
}

static int dtof_i2c_unlock(struct ai11ba_device *dtof)
{
	i2c_unlock_bus(dtof->client->adapter, I2C_LOCK_SEGMENT);
	return 0;
}

static int dtof_i2c_write_word(struct ai11ba_device *dtof, u8 reg, u16 value)
{
	return ai11ba_write_word(dtof, reg, value);
}

static int dtof_i2c_write_word_unlock(struct ai11ba_device *dtof, u8 reg,
				      u16 value)
{
	return ai11ba_write_word_locked(dtof, reg, value);
}

static int dtof_i2c_write_block(struct ai11ba_device *dtof, u8 reg,
				const u8 *data, u8 len)
{
	return ai11ba_write_block(dtof, reg, data, len);
}

static int dtof_i2c_read_word(struct ai11ba_device *dtof, u8 reg, u16 *value)
{
	return ai11ba_read_word(dtof, reg, value);
}

static int dtof_i2c_read_word_unlock(struct ai11ba_device *dtof, u8 reg,
				     u16 *value)
{
	return ai11ba_read_word_locked(dtof, reg, value);
}

static int dtof_i2c_read_block(struct ai11ba_device *dtof, u8 reg, u8 *data,
			       u8 len)
{
	return ai11ba_read_block(dtof, reg, data, len);
}

static int dtof_i2c_read_ram_burst(struct ai11ba_device *dtof, u16 *data,
				   u16 offset, u16 len)
{
	return ai11ba_read_ram(dtof, data, offset, len);
}

static int dtof_i2c_rw_batch(struct ai11ba_device *dtof,
			     struct dtof_rw_reg_batch *batch)
{
	return ai11ba_rw_batch(dtof, batch);
}

static int write_reg_with_verify_unlock(struct ai11ba_device *dtof, u8 reg,
					u16 value)
{
	return ai11ba_write_verify_locked(dtof, reg, value);
}

static int dtof_reset(struct ai11ba_device *dtof, bool high)
{
	return ai11ba_reset(dtof, high);
}

static const struct dtof_transfer_function dtof_io_i2c = {
	.write_word = dtof_i2c_write_word,
	.write_word_unlock = dtof_i2c_write_word_unlock,
	.write_block = dtof_i2c_write_block,
	.read_word = dtof_i2c_read_word,
	.read_word_unlock = dtof_i2c_read_word_unlock,
	.read_block = dtof_i2c_read_block,
	.read_ram_burst = dtof_i2c_read_ram_burst,
	.rw_batch = dtof_i2c_rw_batch,
	.lock = dtof_i2c_lock,
	.unlock = dtof_i2c_unlock,
};

static long ai11ba_ioctl_read_reg(struct ai11ba_device *dtof,
				  void __user *argp)
{
	struct dtof_rw_register data;

	if (copy_from_user(&data, argp, sizeof(data)))
		return -EIO;
	if (ai11ba_read_word(dtof, data.reg_addr, &data.reg_val))
		return -EIO;
	if (copy_to_user(argp, &data, sizeof(data)))
		return -EIO;

	return 0;
}

static long ai11ba_ioctl_write_reg(struct ai11ba_device *dtof,
				   void __user *argp)
{
	struct dtof_rw_register data;

	if (copy_from_user(&data, argp, sizeof(data)))
		return -EIO;
	if (ai11ba_write_word(dtof, data.reg_addr, data.reg_val))
		return -EIO;

	return 0;
}

static long ai11ba_ioctl_read_ram(struct ai11ba_device *dtof,
				  void __user *argp)
{
	struct dtof_readram request;
	u16 *data;
	size_t bytes;
	long ret = -EIO;

	if (copy_from_user(&request, argp, sizeof(request)))
		return -EIO;
	if (!request.len)
		return 0;
	if (request.len > U16_MAX / sizeof(*data))
		return -EIO;

	bytes = request.len * sizeof(*data);
	data = kmalloc(bytes, GFP_KERNEL);
	if (!data)
		return -EIO;

	if (ai11ba_read_ram(dtof, data, request.offset, request.len))
		goto out;
	if (copy_to_user(u64_to_user_ptr(request.buf), data, bytes))
		goto out;
	ret = 0;

out:
	kfree(data);
	return ret;
}

static long ai11ba_ioctl_batch(struct ai11ba_device *dtof,
			       void __user *argp)
{
	struct dtof_rw_reg_batch *batch;
	long ret = -EIO;

	batch = memdup_user(argp, sizeof(*batch));
	if (IS_ERR(batch))
		return -EIO;

	if (ai11ba_rw_batch(dtof, batch))
		goto out;
	if (copy_to_user(argp, batch, sizeof(*batch)))
		goto out;
	ret = 0;

out:
	kfree(batch);
	return ret;
}

static long ai11ba_unlocked_ioctl(struct file *file, unsigned int cmd,
				  unsigned long arg)
{
	struct ai11ba_device *dtof = file->private_data;
	void __user *argp = (void __user *)arg;
	struct dtof_state state;
	u32 reset;
	long ret;

	if (!dtof)
		return -ENODEV;

	mutex_lock(&dtof->ioctl_lock);
	switch (cmd) {
	case DTOF_IOCTL_READ_REG:
		ret = ai11ba_ioctl_read_reg(dtof, argp);
		break;
	case DTOF_IOCTL_WRITE_REG:
		ret = ai11ba_ioctl_write_reg(dtof, argp);
		break;
	case DTOF_IOCTL_READ_RAM:
		ret = ai11ba_ioctl_read_ram(dtof, argp);
		break;
	case DTOF_IOCTL_RESET:
		if (copy_from_user(&reset, argp, sizeof(reset))) {
			ret = -EIO;
			break;
		}
		ret = ai11ba_reset(dtof, reset != 0) ? -EIO : 0;
		break;
	case DTOF_IOCTL_POWER_COMPAT:
		/* Validate the argument without changing the power state. */
		ret = copy_from_user(&reset, argp, sizeof(reset)) ? -EIO : 0;
		break;
	case DTOF_IOCTL_RW_BATCH:
		ret = ai11ba_ioctl_batch(dtof, argp);
		break;
	case DTOF_IOCTL_GET_STATE:
		state.reset_state = dtof->reset_state;
		state.reset_count = dtof->reset_count;
		ret = copy_to_user(argp, &state, sizeof(state)) ? -EIO : 0;
		break;
	default:
		ret = -ENOIOCTLCMD;
		break;
	}
	mutex_unlock(&dtof->ioctl_lock);

	return ret;
}

static int dtof_open(struct inode *inode, struct file *file)
{
	struct miscdevice *misc = file->private_data;
	struct ai11ba_device *dtof;

	if (!misc)
		return -ENODEV;
	dtof = container_of(misc, struct ai11ba_device, miscdev);
	file->private_data = dtof;

	return nonseekable_open(inode, file);
}

static int dtof_release(struct inode *inode, struct file *file)
{
	file->private_data = NULL;
	return 0;
}

static long dtof_unlocked_ioctl(struct file *file, unsigned int cmd,
				unsigned long arg)
{
	return ai11ba_unlocked_ioctl(file, cmd, arg);
}

static const struct file_operations dtof_fops = {
	.owner = THIS_MODULE,
	.open = dtof_open,
	.release = dtof_release,
	.unlocked_ioctl = dtof_unlocked_ioctl,
};

static ssize_t version_show(struct device *dev,
			    struct device_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%s\n", AI11BA_DRIVER_VERSION);
}
static DEVICE_ATTR_RO(version);

static struct attribute *my_drv_attrs[] = {
	&dev_attr_version.attr,
	NULL,
};

static const struct attribute_group my_drv_attrs_group = {
	.attrs = my_drv_attrs,
};

static void dtof_unregister_meizu_link(struct ai11ba_device *dtof)
{
#if IS_REACHABLE(CONFIG_MEIZU_SYS)
	if (dtof->meizu_link_registered)
		meizu_sysfslink_remove_name(AI11BA_SYSFS_LINK_NAME);
#endif
	dtof->meizu_link_registered = false;
}

static void dtof_register_meizu_link(struct ai11ba_device *dtof)
{
#if IS_REACHABLE(CONFIG_MEIZU_SYS)
	if (!meizu_sysfslink_register_name(dtof->dev, AI11BA_SYSFS_LINK_NAME))
		dtof->meizu_link_registered = true;
#endif
}

static int dtof_parse_dt(struct ai11ba_device *dtof)
{
	int reset_gpio;

	if (!dtof->dev->of_node) {
		dev_err(dtof->dev, "dt of_node NULL\n");
		return -EINVAL;
	}

	reset_gpio = of_get_named_gpio(dtof->dev->of_node, "reset-gpio", 0);
	if (reset_gpio == -EPROBE_DEFER)
		return reset_gpio;
	if (!gpio_is_valid(reset_gpio)) {
		dev_err(dtof->dev, "config reset gpio invalid %d\n",
			reset_gpio);
		return -EINVAL;
	}
	dtof->reset_gpio = reset_gpio;

	dev_info(dtof->dev, "DTOF - probe,i2c_addr from DTS:0x%02x\n",
		 dtof->client->addr);
	return 0;
}

static int dtof_request_resource(struct ai11ba_device *dtof)
{
	int ret;

	ret = dtof_parse_dt(dtof);
	if (ret)
		return ret;

	ret = gpio_request(dtof->reset_gpio, "ai11ba-reset");
	if (ret) {
		dev_err(dtof->dev, "unable to request reset gpio [%d]\n",
			dtof->reset_gpio);
		return ret;
	}

	dtof->reset_gpiod = gpio_to_desc(dtof->reset_gpio);
	if (!dtof->reset_gpiod) {
		ret = -EINVAL;
		goto free_gpio;
	}
	ret = gpiod_direction_output_raw(dtof->reset_gpiod, 0);
	if (ret) {
		dev_err(dtof->dev, "unable to set direction for gpio [%d]\n",
			dtof->reset_gpio);
		goto free_gpio;
	}

	ret = sysfs_create_group(&dtof->dev->kobj, &my_drv_attrs_group);
	if (ret) {
		dev_err(dtof->dev, "Error creating sysfs attribute group.\n");
		goto free_gpio;
	}
	dtof->sysfs_registered = true;
	dtof_register_meizu_link(dtof);

	return 0;

free_gpio:
	gpio_free(dtof->reset_gpio);
	dtof->reset_gpiod = NULL;
	return ret;
}

static void dtof_release_resource(struct ai11ba_device *dtof)
{
	dtof_unregister_meizu_link(dtof);
	if (dtof->sysfs_registered) {
		sysfs_remove_group(&dtof->dev->kobj, &my_drv_attrs_group);
		dtof->sysfs_registered = false;
	}
	if (dtof->reset_gpiod) {
		gpio_free(dtof->reset_gpio);
		dtof->reset_gpiod = NULL;
	}
}

static int ai11ba_identify(struct ai11ba_device *dtof)
{
	u16 chip_id = 0;
	int attempt;

	for (attempt = 0; attempt < AI11BA_PROBE_TRIES; attempt++) {
		ai11ba_reset(dtof, false);
		/* Probe the ID even if reset programming fails. */
		ai11ba_reset(dtof, true);
		if (!ai11ba_read_word(dtof, AI11BA_REG_CHIP_ID, &chip_id) &&
		    (chip_id == AI11BA_CHIP_ID_A118 ||
		     chip_id == AI11BA_CHIP_ID_A11B))
			return 0;
	}

	dev_err(dtof->dev, "read chip id failed: 0x%04x\n", chip_id);
	return -ENODEV;
}

static int dtof_common_probe(struct ai11ba_device *dtof)
{
	int ret;

	dev_info(dtof->dev, "dtof_common_probe enter !\n");

	ret = ai11ba_identify(dtof);
	if (ret) {
		dev_err(dtof->dev, "dtof_common_probe err, err %d!\n", ret);
		return ret;
	}

	dtof->miscdev.minor = MISC_DYNAMIC_MINOR;
	dtof->miscdev.name = AI11BA_MISC_NAME;
	dtof->miscdev.fops = &dtof_fops;
	ret = misc_register(&dtof->miscdev);
	if (ret) {
		dev_err(dtof->dev, "dtof_device register failed\n");
		return ret;
	}
	dtof->misc_registered = true;

	dev_info(dtof->dev, "dtof_common_probe ok !\n");
	return 0;
}

static void dtof_common_remove(struct ai11ba_device *dtof)
{
	if (dtof->misc_registered) {
		misc_deregister(&dtof->miscdev);
		dtof->misc_registered = false;
	}
	dtof_reset(dtof, false);
	dev_info(dtof->dev, "dtof i2c driver is removed\n");
}

static int dtof_i2c_probe(struct i2c_client *client)
{
	struct ai11ba_device *dtof;
	int ret;

	if (!client)
		return -ENODEV;
	if (!i2c_check_functionality(client->adapter, I2C_FUNC_I2C)) {
		dev_err(&client->dev, "I2C check functionality failed.\n");
		return -ENXIO;
	}

	dtof = devm_kzalloc(&client->dev, sizeof(*dtof), GFP_KERNEL);
	if (!dtof)
		return -ENOMEM;

	dtof->dev = &client->dev;
	dtof->client = client;
	dtof->ops = &dtof_io_i2c;
	mutex_init(&dtof->ioctl_lock);
	i2c_set_clientdata(client, dtof);

	dev_info(dtof->dev, "dtof_i2c_probe enter ! driver ver: %s\n",
		 AI11BA_DRIVER_VERSION);

	ret = dtof_request_resource(dtof);
	if (ret)
		goto fail;

	ret = dtof_common_probe(dtof);
	if (ret)
		goto release;

	dtof_reset(dtof, false);
	s_module_load_state = 1;
	return 0;

release:
	dtof_reset(dtof, false);
	dtof_release_resource(dtof);
fail:
	if (ret != -EPROBE_DEFER)
		s_module_load_state = 2;
	return ret;
}

static void dtof_i2c_remove(struct i2c_client *client)
{
	struct ai11ba_device *dtof = i2c_get_clientdata(client);

	if (!dtof)
		return;
	mutex_lock(&dtof->ioctl_lock);
	dtof_common_remove(dtof);
	mutex_unlock(&dtof->ioctl_lock);
	dtof_release_resource(dtof);
	s_module_load_state = 0;
}

static const struct of_device_id ai11ba_of_match[] = {
	{ .compatible = "adaps,ai11ba_i2c" },
	{ .compatible = "dtof,ai11ba_i2c" },
	{ }
};
MODULE_DEVICE_TABLE(of, ai11ba_of_match);

static const struct i2c_device_id ai11ba_i2c_ids[] = {
	{ "ai11ba_i2c", 0 },
	{ "dtof", 0 },
	{ }
};
MODULE_DEVICE_TABLE(i2c, ai11ba_i2c_ids);

static struct i2c_driver ai11ba_driver = {
	.driver = {
		.name = "dtof_i2c",
		.of_match_table = ai11ba_of_match,
	},
	.probe_new = dtof_i2c_probe,
	.remove = dtof_i2c_remove,
	.id_table = ai11ba_i2c_ids,
};
module_i2c_driver(ai11ba_driver);

MODULE_DESCRIPTION("AI11BA dToF I2C driver");
MODULE_LICENSE("GPL v2");
MODULE_VERSION("2.1");
