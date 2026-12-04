// SPDX-License-Identifier: GPL-2.0
/*
 * Meizu PWM IR transmitter (pwm_ir) - vendor variant of mainline pwm-ir-tx.
 *
 * Reconstructed from the ROM vendor_dlkm module pwm_ir.ko
 * (Meizu 21 / M2461 / SM8650 / 6.1.25) disassembly; no source was published.
 * Unlike mainline, the vendor replaced the PWM subsystem with a plain clock
 * (devm_clk_get("gpio-pwm-clk")), two pinctrl states ("ir_active" /
 * "ir_sleep"), a clock duty-cycle helper resolved at runtime through
 * mzprobe.ko (clk_set_duty_cycle) and a sysfs "transmit" attribute.
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/platform_device.h>
#include <linux/of.h>
#include <linux/clk.h>
#include <linux/pinctrl/consumer.h>
#include <linux/slab.h>
#include <linux/delay.h>
#include <linux/ktime.h>
#include <linux/math.h>
#include <linux/mm.h>
#include <linux/mutex.h>
#include <linux/string.h>
#include <linux/device.h>
#include <media/rc-core.h>

#define DRIVER_NAME	"pwm-ir-tx"
#define DEVICE_NAME	"PWM IR Transmitter"

struct pwm_ir {
	struct mutex ir_lock;
	struct pinctrl *pinctrl;
	struct pinctrl_state *gpio_active;
	struct pinctrl_state *gpio_sleep;
	struct clk *pclk;
	unsigned int carrier;
	unsigned int duty_cycle;
};

extern unsigned long mzprobe_lookup_function(const char *name);

static int (*g_clk_set_duty_cycle)(struct clk *clk, unsigned int cycle,
				   unsigned int period);

/*
 * The ROM calls g_clk_set_duty_cycle with a bare `blr x8`, i.e. without the
 * kCFI `ldur w16,[x8,#-4] / cmp / brk #0x8228` check that clang inserts before
 * ordinary indirect calls.  __nocfi reproduces that: the function's own type
 * word ($d = 0x13ae9591) is still emitted, only the in-body check is dropped.
 */
static int __nocfi pwm_ir_tx(struct rc_dev *dev, unsigned int *txbuf,
		     unsigned int count);
static int pwm_ir_set_duty_cycle(struct rc_dev *dev, u32 duty_cycle);
static int pwm_ir_set_carrier(struct rc_dev *dev, u32 carrier);
static ssize_t ir_transmit_show(struct device *dev,
				struct device_attribute *attr, char *buf);
static ssize_t ir_transmit_store(struct device *dev,
				 struct device_attribute *attr,
				 const char *buf, size_t count);
static DEVICE_ATTR(transmit, 0664, ir_transmit_show, ir_transmit_store);

static int pwm_ir_probe(struct platform_device *pdev)
{
	struct pwm_ir *pwm_ir;
	struct rc_dev *rcdev;
	int ret;

	g_clk_set_duty_cycle = (void *)mzprobe_lookup_function("clk_set_duty_cycle");
	if (!g_clk_set_duty_cycle)
		return -EPERM;

	pwm_ir = devm_kmalloc(&pdev->dev, sizeof(*pwm_ir), GFP_KERNEL);
	if (!pwm_ir)
		return -ENOMEM;

	pwm_ir->carrier = 38000;
	pwm_ir->duty_cycle = 50;
	pwm_ir->pclk = devm_clk_get(&pdev->dev, "gpio-pwm-clk");
	if (!pwm_ir->pclk) {
		printk("pwm_tx clk fail");
		goto no_pinctrl;
	}

	pwm_ir->pinctrl = devm_pinctrl_get(&pdev->dev);
	if (!pwm_ir->pinctrl || IS_ERR(pwm_ir->pinctrl)) {
		printk("pwm_tx pin");
		goto no_pinctrl;
	}

	pwm_ir->gpio_active = pinctrl_lookup_state(pwm_ir->pinctrl, "ir_active");
	if (!pwm_ir->gpio_active || IS_ERR(pwm_ir->gpio_active)) {
		printk("pwm_tx active");
		goto no_pinctrl;
	}

	pwm_ir->gpio_sleep = pinctrl_lookup_state(pwm_ir->pinctrl, "ir_sleep");

no_pinctrl:
	rcdev = devm_rc_allocate_device(&pdev->dev, RC_DRIVER_IR_RAW_TX);
	if (!rcdev)
		return -ENOMEM;

	mutex_init(&pwm_ir-> ir_lock);

	rcdev->priv = pwm_ir;
	rcdev->driver_name = DRIVER_NAME;
	rcdev->device_name = DEVICE_NAME;
	rcdev->tx_ir = pwm_ir_tx;
	rcdev->s_tx_duty_cycle = pwm_ir_set_duty_cycle;
	rcdev->s_tx_carrier = pwm_ir_set_carrier;

	ret = devm_rc_register_device(&pdev->dev, rcdev);
	device_create_file(&rcdev->dev, &dev_attr_transmit);
	if (ret < 0)
		dev_err(&pdev->dev, "failed to register rc device\n");

	return ret;
}

static int __nocfi pwm_ir_tx(struct rc_dev *dev, unsigned int *txbuf,
		     unsigned int count)
{
	struct pwm_ir *pwm_ir = dev->priv;
	struct clk *pclk = pwm_ir->pclk;
	unsigned int carrier = pwm_ir->carrier;
	unsigned int duty_cycle = pwm_ir->duty_cycle;
	unsigned int period;
	unsigned int cycle;
	ktime_t edge;
	long delta;
	int i;

	if (clk_set_rate(pclk, carrier)) {
		printk(KERN_ERR "pwm_ir rate fail\n");
		return 0;
	}

	period = DIV_ROUND_CLOSEST(NSEC_PER_SEC, carrier);
	cycle = DIV_ROUND_CLOSEST(period * duty_cycle, 100);
	if (g_clk_set_duty_cycle(pclk, cycle, period))
		printk(KERN_ERR "pwm_ir cycle fail\n");

	clk_prepare_enable(pclk);

	mutex_lock(&pwm_ir-> ir_lock);

	for (i = 0; i < count; i++) {
		edge = ktime_get();
		pinctrl_select_state(pwm_ir->pinctrl,
				     (i & 1) ? pwm_ir->gpio_sleep :
					       pwm_ir->gpio_active);
		delta = ktime_us_delta(ktime_add_us(edge, txbuf[i]),
				       ktime_get());
		if (delta > 0)
			udelay(delta);
	}

	mutex_unlock(&pwm_ir-> ir_lock);
	clk_disable_unprepare(pclk);

	return count;
}

static int pwm_ir_set_duty_cycle(struct rc_dev *dev, u32 duty_cycle)
{
	struct pwm_ir *pwm_ir = dev->priv;

	pwm_ir->duty_cycle = duty_cycle;

	return 0;
}

static int pwm_ir_set_carrier(struct rc_dev *dev, u32 carrier)
{
	struct pwm_ir *pwm_ir;

	if (!carrier)
		return -EINVAL;

	pwm_ir = dev->priv;

	if (carrier > 37000 && carrier < 39000)
		pwm_ir->carrier = 38000;
	else if (carrier == 36000)
		pwm_ir->carrier = 36000;
	else
		printk(KERN_ERR "pwm_ir not support carrier=%d", carrier);

	return 0;
}

static ssize_t ir_transmit_show(struct device *dev,
				struct device_attribute *attr, char *buf)
{
	struct rc_dev *rcdev = (struct rc_dev *)dev;
	struct pwm_ir *pwm_ir = rcdev->priv;

	return snprintf(buf, PAGE_SIZE,
			"carrier=%d,  cycle=%d ,device_name=%s \n",
			pwm_ir->carrier, pwm_ir->duty_cycle,
			rcdev->device_name);
}

static ssize_t ir_transmit_store(struct device *dev,
				 struct device_attribute *attr,
				 const char *buf, size_t count)
{
	struct rc_dev *rcdev = (struct rc_dev *)dev;
	struct pwm_ir *pwm_ir;
	unsigned int *txbuf;
	int carrier = 0;
	int i;

	sscanf(buf, " %d", &carrier);

	txbuf = kmalloc(272, GFP_KERNEL);
	if (!txbuf) {
		printk(KERN_ERR "pwm ir buffer\n");
		return 0;
	}

	txbuf[0] = 9000;
	txbuf[1] = 4500;
	for (i = 2; i < 68; i++) {
		if (!(i & 1))
			txbuf[i] = 560;
		else if (i >= 37 && i <= 51)
			txbuf[i] = 1680;
		else
			txbuf[i] = 560;
	}

	if (!carrier) {
		printk(KERN_ERR "pwm set carrier\n");
		return 0;
	}

	pwm_ir = rcdev->priv;
	if (carrier > 37000 && carrier < 39000)
		pwm_ir->carrier = 38000;
	else if (carrier == 36000)
		pwm_ir->carrier = 36000;
	else
		printk(KERN_ERR "pwm_ir not support carrier=%d", carrier);

	if (pwm_ir_tx(rcdev, txbuf, 68) < 0)
		goto err;
	msleep(600);
	if (pwm_ir_tx(rcdev, txbuf, 68) < 0)
		goto err;
	msleep(600);
	if (pwm_ir_tx(rcdev, txbuf, 68) < 0)
		goto err;
	msleep(600);

	kfree(txbuf);

	return count;

err:
	printk(KERN_ERR "pwm set tx\n");
	return 0;
}

static const struct of_device_id pwm_ir_of_match[] = {
	{ .compatible = "pwm-ir-tx", },
	{ },
};
MODULE_DEVICE_TABLE(of, pwm_ir_of_match);

static struct platform_driver pwm_ir_driver = {
	.probe = pwm_ir_probe,
	.driver = {
		.name	= DRIVER_NAME,
		.of_match_table = of_match_ptr(pwm_ir_of_match),
	},
};
module_platform_driver(pwm_ir_driver);

MODULE_DESCRIPTION("PWM IR Transmitter");
MODULE_AUTHOR("Sean Young <sean@mess.org>");
MODULE_LICENSE("GPL");
