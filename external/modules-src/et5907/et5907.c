// SPDX-License-Identifier: GPL-2.0
/*
 * Regulator device driver for ETEK ET5907 (7-channel LDO regulator)
 *
 * The vendor never published this source.  This file is a function-by-function
 * reconstruction from the shipped vendor_dlkm/et5907.ko binary; every routine
 * below is derived from the disassembly (see 07-verify/REBUILD-et5907.md for
 * the per-function evidence table).  Register map, sysfs command set, voltage
 * model and the (several) original-code quirks are reproduced as-is rather
 * than "fixed".
 *
 * Copyright (C) ETEK
 * Author: Sommer Jiang <jiangs@etek.com.cn>
 */

#include <linux/device.h>
#include <linux/gpio.h>
#include <linux/i2c.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_gpio.h>
#include <linux/regmap.h>
#include <linux/regulator/driver.h>
#include <linux/regulator/machine.h>
#include <linux/regulator/of_regulator.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/workqueue.h>

/* ------------------------------------------------------------------ */
/* register map (ROM: regmap_config reg_bits=8 val_bits=8 max=0x1e)    */
/* ------------------------------------------------------------------ */

#define ET5907_REG_CHIPID		0x00
#define ET5907_REG_VERID		0x01
#define ET5907_REG_LDO_ILIMIT		0x02
#define ET5907_REG_LDO_EN		0x03
#define ET5907_REG_LDO1_VSET		0x04
#define ET5907_REG_LDO2_VSET		0x05
#define ET5907_REG_LDO3_VSET		0x06
#define ET5907_REG_LDO4_VSET		0x07
#define ET5907_REG_LDO5_VSET		0x08
#define ET5907_REG_LDO6_VSET		0x09
#define ET5907_REG_LDO7_VSET		0x0a
#define ET5907_REG_LDO12_SEQ		0x0b
#define ET5907_REG_LDO34_SEQ		0x0c
#define ET5907_REG_LDO56_SEQ		0x0d
#define ET5907_REG_LDO7_SEQ		0x0e
#define ET5907_REG_SEQ_CTR		0x0f
#define ET5907_REG_LDO_DIS		0x10
#define ET5907_REG_RESET		0x11
#define ET5907_REG_I2C_ADDR		0x12
#define ET5907_REG_UVP_INT		0x15
#define ET5907_REG_OVP_INT		0x16
#define ET5907_REG_TSD_UVLO_INT		0x17
#define ET5907_REG_UVP_STAU		0x18
#define ET5907_REG_OCP_STAU		0x19
#define ET5907_REG_TSD_UVLO_STAU	0x1a
#define ET5907_REG_SUSD_STAU		0x1b
#define ET5907_REG_UVP_INTMA		0x1c
#define ET5907_REG_OCP_INTMA		0x1d
#define ET5907_REG_TSD_UVLO_INTMA	0x1e

#define ET5907_REG_MAX			0x1e
#define ET5907_MAX_REGULATORS		7

#define ET5907_CHIPID_VALUE		0x01
#define ET5907_RESET_MAGIC		0x0b

#define ET5907_LDO12_BASE_UV		600000
#define ET5907_LDO12_STEP_UV		6000
#define ET5907_LDO12_MAX_UV		1800000
#define ET5907_LDO12_N_VOLTAGES		200

#define ET5907_LDO37_BASE_UV		1200000
#define ET5907_LDO37_STEP_UV		10000
#define ET5907_LDO37_MAX_UV		3750000
#define ET5907_LDO37_N_VOLTAGES		255

enum et5907_chip_id {
	ET5907 = 0,
};

struct et5907_pdata {
	struct device_node *reg_node[ET5907_MAX_REGULATORS];
	struct regulator_init_data *init_data[ET5907_MAX_REGULATORS];
};

struct et5907_regulator {
	struct device *dev;
	struct regmap *regmap;
	struct et5907_pdata *pdata;
	struct regulator_dev *rdev[ET5907_MAX_REGULATORS];
	int num_regulator;
	int chip_irq;
	int chip_id;
	int reset_gpio;
	struct delayed_work irq_event_work;
	int irq_num;
};

/* implementation order matches the vendor .text layout */
static int et5907_i2c_probe(struct i2c_client *client,
			    const struct i2c_device_id *id);
static struct et5907_pdata *et5907_regulator_parse_dt(struct device *dev);
static void et5907_init_sysfs(struct et5907_regulator *info);
static int et5907_regulator_init(struct et5907_regulator *info);
static int et5907_voltage_list(struct regulator_dev *rdev,
			       unsigned int index);
static int et5907_set_voltage(struct regulator_dev *rdev, int min_uV,
			      int max_uV, unsigned int *selector);
static int et5907_voltage_get(struct regulator_dev *rdev);
static int et5907_set_active_discharge(struct regulator_dev *rdev,
				       bool enable);
static int et5907_regulator_enable(struct regulator_dev *rdev);
static int et5907_regulator_disable(struct regulator_dev *rdev);
static int et5907_regulator_is_enabled(struct regulator_dev *rdev);

int Binary2Char(unsigned char *bin, int num, char *str, int size);
int Char2Binary(char *str, int len, unsigned char *bin, int size);
ssize_t et5907_reg_show(struct device *dev, struct device_attribute *attr,
			char *buf);
ssize_t et5907_reg_store(struct device *dev, struct device_attribute *attr,
			 const char *buf, size_t count);
ssize_t et5907_regulator_show(struct device *dev,
			      struct device_attribute *attr, char *buf);
ssize_t et5907_regulator_store(struct device *dev,
			       struct device_attribute *attr,
			       const char *buf, size_t count);
int getIdByReg(int reg, int value);

static int dbg_enable = 1;
module_param_named(dbg_level, dbg_enable, int, 0644);

static const struct i2c_device_id et5907_i2c_id[] = {
	{ "et5907", 0 },
	{ }
};

static const struct of_device_id et5907_dt_ids[] = {
	{ .compatible = "etek,et5907", .data = &et5907_i2c_id[0] },
	{ }
};

MODULE_DEVICE_TABLE(i2c, et5907_i2c_id);
MODULE_DEVICE_TABLE(of, et5907_dt_ids);

static struct i2c_driver et5907_regulator_driver = {
	.driver = {
		.name = "et5907",
		.of_match_table = et5907_dt_ids,
	},
	.probe = et5907_i2c_probe,
	.id_table = et5907_i2c_id,
};

static const struct regmap_config et5907_regmap_config = {
	.reg_bits = 8,
	.val_bits = 8,
	.max_register = ET5907_REG_MAX,
};

static const struct regulator_ops et5907_regulator_ops = {
	.list_voltage = et5907_voltage_list,
	.set_voltage = et5907_set_voltage,
	.get_voltage = et5907_voltage_get,
	.set_active_discharge = et5907_set_active_discharge,
	.enable = et5907_regulator_enable,
	.disable = et5907_regulator_disable,
	.is_enabled = et5907_regulator_is_enabled,
};

static struct of_regulator_match et5907_regulator_matches[] = {
	{ .name = "et07_ldo1" },
	{ .name = "et07_ldo2" },
	{ .name = "et07_ldo3" },
	{ .name = "et07_ldo4" },
	{ .name = "et07_ldo5" },
	{ .name = "et07_ldo6" },
	{ .name = "et07_ldo7" },
};

static struct device_attribute et5907_regulator_attrs[] = {
	__ATTR(et5907_regulator_info, 0664, et5907_reg_show, et5907_reg_store),
	__ATTR(et5907_regulator_set, 0664, et5907_regulator_show,
	       et5907_regulator_store),
};

/*
 * The vendor descriptors carry no n_voltages / vsel_reg / enable_reg: the
 * callbacks below hard-code ET5907_REG_LDO1_VSET + id and ET5907_REG_LDO_EN.
 */
static struct regulator_desc et5907_regulator_desc[] = {
	{
		.name = "et07_ldo1",
		.id = 0,
		.ops = &et5907_regulator_ops,
		.owner = THIS_MODULE,
		.vsel_mask = 1 << 0,
	},
	{
		.name = "et07_ldo2",
		.id = 1,
		.ops = &et5907_regulator_ops,
		.owner = THIS_MODULE,
		.vsel_mask = 1 << 1,
	},
	{
		.name = "et07_ldo3",
		.id = 2,
		.ops = &et5907_regulator_ops,
		.owner = THIS_MODULE,
		.vsel_mask = 1 << 2,
	},
	{
		.name = "et07_ldo4",
		.id = 3,
		.ops = &et5907_regulator_ops,
		.owner = THIS_MODULE,
		.vsel_mask = 1 << 3,
	},
	{
		.name = "et07_ldo5",
		.id = 4,
		.ops = &et5907_regulator_ops,
		.owner = THIS_MODULE,
		.vsel_mask = 1 << 4,
	},
	{
		.name = "et07_ldo6",
		.id = 5,
		.ops = &et5907_regulator_ops,
		.owner = THIS_MODULE,
		.vsel_mask = 1 << 5,
	},
	{
		.name = "et07_ldo7",
		.id = 6,
		.ops = &et5907_regulator_ops,
		.owner = THIS_MODULE,
		.vsel_mask = 1 << 6,
	},
};

/* ------------------------------------------------------------------ */
/* byte <-> hex helpers (present in the vendor object, never called)   */
/* ------------------------------------------------------------------ */

int Binary2Char(unsigned char *bin, int num, char *str, int size)
{
	int i, count = 0;

	for (i = 0; i < num * 2; i += 2)
		count += sprintf(&str[i], "%02X", *bin++);

	if (count > size) {
		if (dbg_enable)
			printk(KERN_INFO "Binary2Char data large than array size");
		return 0;
	}

	return count;
}

int Char2Binary(char *str, int len, unsigned char *bin, int size)
{
	int i, num = (len & ~1) / 2;
	char tmp[3] = {0};
	int val;

	if (num > size) {
		if (dbg_enable)
			printk(KERN_INFO "Char2Binary data large than array size");
		return 0;
	}

	for (i = 0; i < num; i++) {
		memcpy(tmp, &str[i * 2], 2);
		sscanf(tmp, "%X", &val);
		bin[i] = val;
	}

	if (len & 1) {
		tmp[0] = str[num * 2];
		tmp[1] = 0;
		sscanf(tmp, "%X", &val);
		bin[num] = val;
		num++;
	}

	return num;
}

/* ------------------------------------------------------------------ */
/* sysfs                                                            */
/* ------------------------------------------------------------------ */

#define ET5907_SHOW_REG(_index, _name)					\
	do {								\
		if (dbg_enable)						\
			printk(KERN_INFO _name ": 0x%x\n", reg_buf[_index]); \
	} while (0)

ssize_t et5907_reg_show(struct device *dev, struct device_attribute *attr,
			char *buf)
{
	struct et5907_regulator *info = dev_get_drvdata(dev);
	u8 reg_buf[ET5907_REG_MAX + 1] = {0};
	int i, count = 0;

	regmap_bulk_read(info->regmap, 0, reg_buf, ET5907_REG_MAX + 1);

	ET5907_SHOW_REG(0x00, "CHIPID");
	ET5907_SHOW_REG(0x01, "VERID");
	ET5907_SHOW_REG(0x02, "LDO_ILIMIT");
	ET5907_SHOW_REG(0x03, "LDO_EN");
	ET5907_SHOW_REG(0x04, "LDO1_VSET");
	ET5907_SHOW_REG(0x05, "LDO2_VSET");
	ET5907_SHOW_REG(0x06, "LDO3_VSET");
	ET5907_SHOW_REG(0x07, "LDO4_VSET");
	ET5907_SHOW_REG(0x08, "LDO5_VSET");
	ET5907_SHOW_REG(0x09, "LDO6_VSET");
	ET5907_SHOW_REG(0x0a, "LDO7_VSET");
	ET5907_SHOW_REG(0x0b, "LDO12_SEQ");
	ET5907_SHOW_REG(0x0c, "LDO34_SEQ");
	ET5907_SHOW_REG(0x0d, "LDO56_SEQ");
	ET5907_SHOW_REG(0x0e, "LDO7_SEQ");
	ET5907_SHOW_REG(0x0f, "SEQ_CTR");
	ET5907_SHOW_REG(0x10, "LDO_DIS");
	ET5907_SHOW_REG(0x11, "RESET");
	ET5907_SHOW_REG(0x12, "I2C_ADDR");
	ET5907_SHOW_REG(0x15, "UVP_INT");
	ET5907_SHOW_REG(0x16, "OVP_INT");
	ET5907_SHOW_REG(0x17, "TSD_UVLO_INT");
	ET5907_SHOW_REG(0x18, "UVP_STAU");
	ET5907_SHOW_REG(0x19, "OCP_STAU");
	ET5907_SHOW_REG(0x1a, "TSD_UVLO_STAU");
	ET5907_SHOW_REG(0x1b, "SUSD_STAU");
	ET5907_SHOW_REG(0x1c, "UVP_INTMA");
	ET5907_SHOW_REG(0x1d, "OCP_INTMA");
	ET5907_SHOW_REG(0x1e, "TSD_UVLO_INTMA");

	for (i = 0; i < ET5907_REG_MAX; i++)
		count += sprintf(&buf[i * 2], "%02X", reg_buf[i]);

	if (count > 200) {
		if (dbg_enable)
			printk(KERN_INFO "Binary2Char data large than array size");
		count = 0;
	}

	if (count <= 0)
		return count;

	if (dbg_enable)
		printk(KERN_INFO "%s: learn buf = %s  \n", __func__, buf);

	return count;
}

ssize_t et5907_reg_store(struct device *dev, struct device_attribute *attr,
			 const char *buf, size_t count)
{
	struct et5907_regulator *info = dev_get_drvdata(dev);
	int val, reg;
	int ret;

	ret = sscanf(buf, "%x:%x", &reg, &val);

	if (dbg_enable)
		printk(KERN_INFO "REG%x: 0x%x\n", reg, val);

	if (ret != 2)
		return -EINVAL;

	ret = regmap_write(info->regmap, reg, val);
	if (ret < 0)
		return ret;

	return count;
}

ssize_t et5907_regulator_show(struct device *dev,
			      struct device_attribute *attr, char *buf)
{
	struct et5907_regulator *info = dev_get_drvdata(dev);
	int ret, value;

	ret = regmap_read(info->regmap, ET5907_REG_LDO_EN, &value);
	if (ret < 0)
		return ret;

	return 0;
}

ssize_t et5907_regulator_store(struct device *dev,
			       struct device_attribute *attr,
			       const char *buf, size_t count)
{
	struct et5907_regulator *info = dev_get_drvdata(dev);
	int val, addr;
	char cmd;
	int data;

	sscanf(buf, "%c:", &cmd);

	switch (cmd) {
	case 'd':
		if (sscanf(buf, "%c:%x:%x", &cmd, &addr, &val) != 3) {
			printk(KERN_ERR "erro! cmd format: echo d [addr]\n");
			return count;
		}
		printk(KERN_INFO "cmd : %c %x %x\n\n", cmd, addr, val);
		data = val & 0xff;
		regmap_update_bits(info->regmap, ET5907_REG_LDO12_SEQ,
				   (u8)addr, (u8)val);
		regmap_read(info->regmap, ET5907_REG_LDO12_SEQ, &data);
		printk(KERN_INFO "ET5907_REG_LDO12_SEQ: %x %x\n",
		       ET5907_REG_LDO12_SEQ, data);
		break;
	case 'r':
		if (sscanf(buf, "%c:%x", &cmd, &addr) != 2) {
			printk(KERN_ERR "erro! cmd format: echo r [addr]\n");
			return count;
		}
		printk(KERN_INFO "cmd : %c %x\n\n", cmd, addr);
		regmap_read(info->regmap, (u8)addr, &data);
		printk(KERN_INFO "%x %x\n", addr, data);
		break;
	case 'w':
		if (sscanf(buf, "%c:%x:%x", &cmd, &addr, &val) != 3) {
			printk(KERN_ERR "erro! cmd format: echo w [addr] [value]\n");
			return count;
		}
		printk(KERN_INFO "cmd : %c %x %x\n\n", cmd, addr, val);
		regmap_write(info->regmap, (u8)addr, (u8)val);
		regmap_read(info->regmap, (u8)addr, &data);
		printk(KERN_INFO "new: %x %x\n", (u8)addr, data);
		break;
	default:
		printk(KERN_ERR "Unknown command\n");
		break;
	}

	return count;
}

/* present in the vendor object, never called */
int getIdByReg(int reg, int value)
{
	switch (reg) {
	case ET5907_REG_LDO_EN:
	case ET5907_REG_UVP_INT:
	case ET5907_REG_OVP_INT:
		break;
	default:
		return -1;
	}

	if (value & (1 << 0))
		return 0;
	else if (value & (1 << 1))
		return 1;
	else if (value & (1 << 2))
		return 2;
	else if (value & (1 << 3))
		return 3;
	else if (value & (1 << 4))
		return 4;
	else if (value & (1 << 5))
		return 5;
	else if (value & (1 << 6))
		return 6;

	return -1;
}

/* ------------------------------------------------------------------ */
/* probe / DT                                                       */
/* ------------------------------------------------------------------ */

static int et5907_i2c_probe(struct i2c_client *client,
			    const struct i2c_device_id *id)
{
	struct et5907_regulator *info;
	int ret, val = 0;

	printk(KERN_ERR "et5907 platform_data\n");

	info = devm_kzalloc(&client->dev, sizeof(*info), GFP_KERNEL);
	if (!info)
		return -ENOMEM;

	info->dev = &client->dev;
	info->regmap = devm_regmap_init_i2c(client, &et5907_regmap_config);
	if (IS_ERR(info->regmap)) {
		ret = PTR_ERR(info->regmap);
		dev_err(&client->dev, "Failed to allocate register map: %d\n",
			ret);
		return ret;
	}

	info->pdata = client->dev.platform_data;
	i2c_set_clientdata(client, info);

	ret = regmap_read(info->regmap, ET5907_REG_CHIPID, &val);
	if (ret < 0) {
		dev_err(info->dev, "Failed to read DEVICE_ID reg: %d\n", ret);
		return ret;
	}

	if (val != ET5907_CHIPID_VALUE) {
		dev_err(info->dev, "Unsupported device id = 0x%x.\n", val);
		return -ENODEV;
	}

	info->chip_id = ET5907;

	if (!info->pdata)
		info->pdata = et5907_regulator_parse_dt(info->dev);

	if (IS_ERR(info->pdata)) {
		dev_err(info->dev, "No regulators defined for the platform\n");
		return PTR_ERR(info->pdata);
	}

	et5907_init_sysfs(info);

	ret = et5907_regulator_init(info);
	if (ret < 0) {
		dev_err(info->dev, "Failed to initialize regulator: %d\n", ret);
		return ret;
	}

	printk(KERN_ERR "et5907 platform_data\n");
	dev_info(info->dev, "initialize regulator success");

	return ret;
}

static struct et5907_pdata *et5907_regulator_parse_dt(struct device *dev)
{
	struct et5907_regulator *info = dev_get_drvdata(dev);
	struct et5907_pdata *pdata;
	struct device_node *node;
	int ret, i, index = 0;

	if (!dev->of_node) {
		printk(KERN_ERR "Error: et-changer np = NULL\n");
		return ERR_PTR(-ENODEV);
	}

	info->reset_gpio = of_get_named_gpio_flags(dev->of_node,
						   "et5907,reset", 0, NULL);
	ret = gpio_request(info->reset_gpio, "ET5907 RESET CONTRL");
	if (ret < 0) {
		printk(KERN_ERR "Error: failed to request RESET GPIO %d\n",
		       info->reset_gpio);
		return ERR_PTR(-ENODEV);
	}

	ret = gpiod_direction_output_raw(gpio_to_desc(info->reset_gpio), 1);
	if (ret < 0) {
		printk(KERN_ERR
		       "Error: failed to set RESET GPIO as output pin\n");
		return ERR_PTR(-ENODEV);
	}

	node = of_get_child_by_name(dev->of_node, "regulators");
	if (!node) {
		dev_err(dev, "regulator node not found\n");
		return ERR_PTR(-ENODEV);
	}

	ret = of_regulator_match(dev, node, et5907_regulator_matches,
				 ET5907_MAX_REGULATORS);
	if (ret < 0) {
		dev_err(dev, "Error parsing regulator init data: %d\n", ret);
		return ERR_PTR(-EINVAL);
	}

	pdata = devm_kzalloc(dev, sizeof(*pdata), GFP_KERNEL);
	if (!pdata)
		return ERR_PTR(-ENOMEM);

	for (i = 0; i < ET5907_MAX_REGULATORS; i++) {
		if (!et5907_regulator_matches[i].init_data)
			continue;

		pdata->init_data[index] = et5907_regulator_matches[i].init_data;
		pdata->reg_node[index] = et5907_regulator_matches[i].of_node;
		index++;
	}

	return pdata;
}

static void et5907_init_sysfs(struct et5907_regulator *info)
{
	int ret;

	ret = sysfs_create_file_ns(&info->dev->kobj,
				   &et5907_regulator_attrs[0].attr, NULL);
	if (ret)
		dev_err(info->dev, "create et5907 regulator node(%s) error\n",
			et5907_regulator_attrs[0].attr.name);

	ret = sysfs_create_file_ns(&info->dev->kobj,
				   &et5907_regulator_attrs[1].attr, NULL);
	if (ret)
		dev_err(info->dev, "create et5907 regulator node(%s) error\n",
			et5907_regulator_attrs[1].attr.name);
}

static int et5907_regulator_init(struct et5907_regulator *info)
{
	struct regulator_config config = { };
	int i, ret;

	ret = regmap_write(info->regmap, ET5907_REG_LDO_EN, 0);
	if (ret < 0) {
		dev_err(info->dev, "Failed to set ET5907_REG_LDO_EN reg: %d\n",
			ret);
		return ret;
	}

	ret = regmap_write(info->regmap, ET5907_REG_RESET,
			   ET5907_RESET_MAGIC);
	if (ret < 0) {
		dev_err(info->dev, "Failed to set ET5907_REG_RESET reg: %d\n",
			ret);
		return ret;
	}

	for (i = 0; i < ET5907_MAX_REGULATORS; i++) {
		config.driver_data = info;
		config.regmap = info->regmap;
		config.init_data = info->pdata->init_data[i];
		config.of_node = info->pdata->reg_node[i];
		config.dev = info->dev;

		info->rdev[i] = devm_regulator_register(info->dev,
							&et5907_regulator_desc[i],
							&config);
		if (IS_ERR(info->rdev[i])) {
			ret = PTR_ERR(info->rdev[i]);
			dev_err(info->dev,
				"Failed to register ET5907 regulator[ %s: %d]\n",
				et5907_regulator_desc[i].name, ret);
			return ret;
		}
	}

	return 0;
}

/* ------------------------------------------------------------------ */
/* regulator ops                                                    */
/* ------------------------------------------------------------------ */

static int et5907_voltage_list(struct regulator_dev *rdev, unsigned int index)
{
	unsigned int id = rdev_get_id(rdev);

	if (dbg_enable)
		printk(KERN_INFO "et5907_voltage_list id= %d index=%d", id,
		       index);

	return id < 2 ? ET5907_LDO12_N_VOLTAGES : ET5907_LDO37_N_VOLTAGES;
}

static int et5907_set_voltage(struct regulator_dev *rdev, int min_uV,
			      int max_uV, unsigned int *selector)
{
	struct et5907_regulator *info = rdev_get_drvdata(rdev);
	unsigned int id = rdev_get_id(rdev);
	unsigned int mask = rdev->desc->vsel_mask;
	unsigned int uV, step;
	int ret;

	if (dbg_enable)
		printk(KERN_INFO
		       "et5907_reg_set_voltage id= %d min_uV=%d max_uV=%d mask=%d",
		       id, min_uV, max_uV, mask);

	if (!info) {
		dev_err(rdev_get_dev(rdev), "regulator info null pointer\n");
		return -EINVAL;
	}

	if (min_uV != max_uV) {
		dev_err(rdev_get_dev(rdev), "Wrong input value\n");
		return -EINVAL;
	}

	if (id < 2) {
		if (min_uV < ET5907_LDO12_BASE_UV ||
		    min_uV > ET5907_LDO12_MAX_UV) {
			dev_err(rdev_get_dev(rdev),
				"min_uV or max_uV out of range\n");
			return -EINVAL;
		}
		uV = ET5907_LDO12_BASE_UV;
		step = ET5907_LDO12_STEP_UV;
	} else {
		if (min_uV < ET5907_LDO37_BASE_UV ||
		    min_uV > ET5907_LDO37_MAX_UV) {
			dev_err(rdev_get_dev(rdev),
				"min_uV or max_uV out of range\n");
			return -EINVAL;
		}
		uV = ET5907_LDO37_BASE_UV;
		step = ET5907_LDO37_STEP_UV;
	}

	ret = regmap_write(rdev->regmap, ET5907_REG_LDO1_VSET + id,
			   (min_uV - uV) / step);
	if (ret < 0) {
		dev_err(info->dev, "Failed to et5907_set_voltage: %d\n", ret);
		return ret;
	}

	return regmap_update_bits(rdev->regmap, ET5907_REG_LDO_EN, mask, mask);
}

static int et5907_voltage_get(struct regulator_dev *rdev)
{
	struct et5907_regulator *info = rdev_get_drvdata(rdev);
	unsigned int id = rdev_get_id(rdev);
	int value, ret;

	ret = regmap_read(rdev->regmap, ET5907_REG_LDO1_VSET + id, &value);
	if (ret < 0) {
		dev_err(info->dev, "Failed to et5907_voltage_get: %d\n", ret);
		return -EINVAL;
	}

	if (id < 2)
		return ET5907_LDO12_BASE_UV + value * ET5907_LDO12_STEP_UV;

	return ET5907_LDO37_BASE_UV + value * ET5907_LDO37_STEP_UV;
}

static int et5907_set_active_discharge(struct regulator_dev *rdev, bool enable)
{
	unsigned int mask = rdev->desc->vsel_mask;

	return regmap_update_bits(rdev->regmap, ET5907_REG_LDO_DIS, mask,
				  enable ? mask : 0);
}

static int et5907_regulator_enable(struct regulator_dev *rdev)
{
	struct et5907_regulator *info = rdev_get_drvdata(rdev);

	printk(KERN_INFO "et5907_regulator_enable  id= %d\n", rdev_get_id(rdev));

	if (!info) {
		dev_err(rdev_get_dev(rdev), "regulator info null pointer\n");
		return -EINVAL;
	}

	return regmap_update_bits(rdev->regmap, ET5907_REG_LDO_EN,
				  rdev->desc->vsel_mask,
				  rdev->desc->vsel_mask);
}

static int et5907_regulator_disable(struct regulator_dev *rdev)
{
	struct et5907_regulator *info = rdev_get_drvdata(rdev);

	printk(KERN_INFO "et5907_regulator_disable  id= %d\n",
	       rdev_get_id(rdev));

	if (!info) {
		dev_err(rdev_get_dev(rdev), "regulator info null pointer\n");
		return -EINVAL;
	}

	return regmap_update_bits(rdev->regmap, ET5907_REG_LDO_EN,
				  rdev->desc->vsel_mask, 0);
}

static int et5907_regulator_is_enabled(struct regulator_dev *rdev)
{
	struct et5907_regulator *info = rdev_get_drvdata(rdev);
	int id = rdev_get_id(rdev);
	int ret, value;

	if (dbg_enable)
		printk(KERN_INFO "et5907_regulator_is_enabled id= %d", id);

	if (!info) {
		dev_err(rdev_get_dev(rdev), "regulator info null pointer\n");
		return -EINVAL;
	}

	ret = regmap_read(rdev->regmap, ET5907_REG_LDO_EN, &value);
	if (dbg_enable)
		printk(KERN_INFO "ET5907_REG_LDO_EN(0x03)  = %d", value);

	return 1;
}

module_i2c_driver(et5907_regulator_driver);

MODULE_DESCRIPTION("Regulator device driver for ETEK ET5907");
MODULE_AUTHOR("Sommer Jiang <jiangs@etek.com.cn>");
MODULE_LICENSE("GPL");
