// SPDX-License-Identifier: GPL-2.0-only
/*
 * lra-f0-calibrate.c - ROM lra_f0_calibrate() 的等价实现
 *
 * ROM: /mods/vendor_dlkm/qcom-hv-haptics.ko  0xb6f4, size 5412 B
 * 反汇编: 取证卷 disasm/lra_f0_calibrate.txt（1667 行，含重定位）
 *
 * 该函数在 ROM 里是把「我方已有的一组 static helper」+「f0 计算/校验/落 SDAM」
 * 内联在一起的产物。我方源码里等价组合已存在于 haptics_start_lra_calibrate()
 * (src:4844)，因此本实现**只调用现有 helper**，不复制寄存器时序。
 *
 * 逐段对应关系（行号见 INTEGRATION.md §4）:
 *   0xb79c..0xb7d0  mutex_lock + FIFO 忙忽略          → 本文件 step 1/2
 *   0xb7d0..0xb8f0  enable_play(false) + 读 AUTORES/DRV_DUTY + detect → step 3-6
 *   0xb948..0xb960  mutex_unlock + usleep_range(200000,205000)     → step 8
 *   0xb964..0xb9a4  F0 = 1e6/period, 周期 > 8334us 判越界, 重试     → step 9-11
 *   0xcb44..0xcb78  打印 "F0 = %d Hz" / "F0 not within the standard range..." → step 12
 *   0xcb7c..0xcbe4  默认周期 5880us + nvmem 0x46 两字节小端写入      → step 13
 *   0xc9cc..0xcabc  auto brake: nvmem 0x42=3, 0xe6=1, 0xe5=1,
 *                   msleep(800), 轮询 nvmem[0x7e] ×10               → step 7
 *
 * UNKNOWN 标注处均取最保守实现（不写不确定的寄存器、不返回伪造成功）。
 */

#ifdef RT_STANDALONE_SYNTAX_CHECK
#include "rt-syntax-shim.h"
#else
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/types.h>
#include <linux/errno.h>
#include <linux/device.h>
#include <linux/mutex.h>
#include <linux/delay.h>
#include <linux/slab.h>
#include <linux/nvmem-consumer.h>
#include <linux/bitops.h>
#endif

#include "qcom-hv-haptics-realitytap.h"

/* 与主驱动 src:148/160 一致；本 TU 不共享主 .c 的宏，故在此重述 */
#define HAP_CFG_DRV_DUTY_CFG_REG	0x60
#define HAP_CFG_AUTORES_CFG_REG		0x63

/* ---- 由反汇编取出的常量 (FACT) ---- */
#define RT_F0_HZ_SCALE			1000000		/* 0x4240 + movk 0xf */
#define RT_F0_PERIOD_MAX_US		8334		/* 0xb750 w22=-0x1bb5 + 0xb978 cmp #0x4d9 */
#define RT_F0_DEFAULT_PERIOD_US		5880		/* 0xcb7c mov w3,#0x16f8 */
#define RT_F0_RETRY_LIMIT		6		/* 0xb9ac cmp w8,#0x6 */
#define RT_F0_RETRY_HARD_LIMIT		5		/* 0xb9a0 cmp w21,#0x4 (retry>4 → fallback) */
#define RT_STABILIZE_US_MIN		200000		/* 0x30d40 */
#define RT_STABILIZE_US_MAX		205000		/* 0x320c8 */
#define RT_IMPEDANCE_SETTLE_MS		50
#define RT_CL_TLRA_ERR_PCT		20		/* src:1066 CL_TLRA_ERROR_RANGE_PCT */

/* SDAM (hap_cfg nvmem) 偏移 —— FACT: 实参与 src:326-334 的宏一致 */
#define RT_SDAM_TLRA_MSB		0x46	/* HAP_STATUS_DATA_MSB_SDAM_OFFSET */
#define RT_SDAM_TLRA_LSB		0x47
#define RT_SDAM_PBS_ARG			0x42	/* PBS_ARG_REG (src:339) */
#define RT_SDAM_AUTOBRAKE_EN		0xE6
#define RT_SDAM_AUTOBRAKE_TRIG		0xE5
#define RT_SDAM_AUTOBRAKE_DONE		0x7E

/*
 * auto brake calibration 的完成确认（只读）。
 *
 * FACT: 0xc9cc..0xcabc 里真正驱动硬件的 4 次 nvmem 写是:
 *   nvmem[0x42]=3 (PBS_ARG) -> nvmem[0xe6]=1 -> nvmem[0xe5]=1 -> msleep(800)
 *   然后轮询 nvmem[0x7e] ×10，每次 usleep_range(20000,20001)，bit7 置位即完成。
 * 这些写操作已经完整包含在现有 helper haptics_start_auto_brake_calibration()
 * (src:4700，内部写 PBS_ARG_REG=0x42 等) 里；本文件不重复触发硬件，只做与 ROM
 * 同参数的只读轮询复核，避免二次启动 PBS 序列。
 */
static int rt_autobrake_wait_done(struct haptics_chip *chip)
{
	struct nvmem_device *nvmem = rt_chip_hap_cfg_nvmem(chip);
	u8 val;
	int i, rc;

	if (!nvmem)
		return -ENODEV;

	for (i = 0; i < 10; i++) {
		rc = nvmem_device_read(nvmem, RT_SDAM_AUTOBRAKE_DONE, 1, &val);
		if (rc < 0) {
			dev_err(rt_chip_dev(chip), "read auto brake cal done flag failed, rc=%d\n", rc);
			return rc;
		}
		if (val & BIT(7))
			return 0;
		usleep_range(20000, 20001);
	}

	return -ETIMEDOUT;
}

/*
 * 把校准出的 LRA 周期写进 HAP_SDAM。
 * FACT: 0xcb7c..0xcbe4 —— nvmem 0x46, 长度 2, 小端 (val[0]=period&0xff,
 *       val[1]=(period>>8)&0xff)；失败打印 "write f0 to HAP_SDAM fail, rc=%d"。
 */
static int rt_write_f0_to_sdam(struct haptics_chip *chip, u32 period_us)
{
	struct nvmem_device *nvmem = rt_chip_hap_cfg_nvmem(chip);
	u8 val[2];
	int rc;

	if (!nvmem) {
		dev_dbg(rt_chip_dev(chip), "nvmem for hap_cfg is not defined\n");
		return -ENODEV;
	}

	val[0] = (u8)(period_us & 0xFF);
	val[1] = (u8)((period_us >> 8) & 0xFF);

	rc = nvmem_device_write(nvmem, RT_SDAM_TLRA_MSB, 2, val);
	if (rc < 0)
		dev_err(rt_chip_dev(chip), "write f0 to HAP_SDAM fail, rc=%d\n", rc);

	return rc;
}

/*
 * 周期换算后的偏差复核（ROM 尾部 0xc7ac..0xc84c 的 20% 判定 + _dev_warn）。
 * 我方 helper haptics_get_closeloop_lra_period() 在 detect 阶段已做过同样判定
 * 并把 cl_t_lra_us 回退成开环值（src:1213），这里仅在 helper 未回退时补告警，
 * 避免重复打印。
 */
static void rt_f0_verify_period(struct haptics_chip *chip, u32 measured_us)
{
	u32 ol = rt_chip_t_lra_us(chip);
	u32 cl = rt_chip_cl_t_lra_us(chip);
	u32 diff;

	if (!ol || !measured_us)
		return;

	diff = (ol > measured_us) ? (ol - measured_us) : (measured_us - ol);
	if (diff * 100 / ol <= RT_CL_TLRA_ERR_PCT)
		return;

	if (cl == measured_us) {
		dev_warn(rt_chip_dev(chip),
			 "The calibrated period (%d us) has large variation, use open-loop LRA period (%d us) instead\n",
			 measured_us, ol);
		rt_chip_set_cl_t_lra_us(chip, ol);
	}
}

int lra_f0_calibrate(struct haptics_chip *chip)
{
	struct device *dev = rt_chip_dev(chip);
	struct mutex *lock = rt_chip_play_lock(chip);
	u32 period, f0;
	u8 val;
	int retry = 0;
	int rc;
	bool fallback = false;

	if (!dev || !lock)
		return -ENODEV;

again:
	mutex_lock(lock);

	/* --- step 1/2: FIFO 正在播放则忽略（0xb850 "In FIFO playing, ignore calibration"） --- */
	if (rt_chip_fifo_busy(chip)) {
		dev_err(dev, "In FIFO playing, ignore calibration\n");
		rc = -EBUSY;
		goto unlock;
	}

	/* --- step 3: hw_type（0xb8?? "unsupported HW type: %d"） --- */
	rc = rt_chip_check_hw_type(chip);
	if (rc < 0) {
		dev_err(dev, "unsupported HW type: %d\n", -rc);
		goto unlock;
	}

	/* --- step 4: PBS 节点（0xb?? "PBS device is not defined"） --- */
	if (!rt_chip_pbs_ready(chip)) {
		dev_err(dev, "PBS device is not defined\n");
		rc = -ENODEV;
		goto unlock;
	}

	/* --- step 5: 停播（0xb7c4 "Stop playing failed"） --- */
	rc = haptics_enable_play(chip, false);
	if (rc < 0) {
		dev_err(dev, "Stop playing failed, rc=%d\n", rc);
		goto unlock;
	}

	/* --- step 6a: 读 AUTORES_CFG / DRV_DUTY_CFG（0xb838/0xb8b8） --- */
	rc = haptics_read(chip, rt_chip_cfg_addr_base(chip),
			  HAP_CFG_AUTORES_CFG_REG, &val, 1);
	if (rc < 0) {
		dev_err(dev, "Read AUTORES_CFG failed, rc=%d\n", rc);
		goto unlock;
	}

	rc = haptics_read(chip, rt_chip_cfg_addr_base(chip),
			  HAP_CFG_DRV_DUTY_CFG_REG, &val, 1);
	if (rc < 0) {
		dev_err(dev, "Read DRV_DUTY_CFG failed, rc=%d\n", rc);
		goto unlock;
	}

	/* --- step 6b: 频率检测（0xb8d8 "Detect LRA frequency failed"） --- */
	rt_chip_set_in_calibration(chip, true);
	rc = haptics_detect_lra_frequency(chip);
	if (rc < 0) {
		dev_err(dev, "Detect LRA frequency failed, rc=%d\n", rc);
		goto unlock;
	}

	/* --- step 7: 阻抗（0xb9?? "Detect LRA impedance failed"） --- */
	if (rt_chip_measure_impedance(chip))
		rc = haptics_measure_realtime_lra_impedance(chip);
	else
		rc = haptics_detect_lra_impedance(chip);
	if (rc < 0) {
		dev_err(dev, "Detect LRA impedance failed, rc=%d\n", rc);
		goto unlock;
	}

	msleep(RT_IMPEDANCE_SETTLE_MS);

	/* --- step 8: auto brake calibration（含 PBS 握手） --- */
	rc = haptics_start_auto_brake_calibration(chip);
	if (rc < 0) {
		dev_err(dev, "Run auto brake calibration failed, rc=%d\n", rc);
		goto unlock;
	}

	/* FACT: 0xca88..0xcac4 —— 只读轮询 done 标志，失败仅告警不中断标定 */
	if (rt_autobrake_wait_done(chip) < 0)
		dev_dbg(dev, "auto brake calibration done flag not observed\n");

	mutex_unlock(lock);

	/* FACT: 0xb94c usleep_range(200000,205000)，在锁外 */
	usleep_range(RT_STABILIZE_US_MIN, RT_STABILIZE_US_MAX);

	/* --- step 9: 取周期并算 F0（0xb964..0xb970） --- */
	period = rt_chip_cl_t_lra_us(chip);
	if (!period) {
		rc = -EINVAL;
		goto out;
	}
	f0 = RT_F0_HZ_SCALE / period;

	/* --- step 10/11: 越界重试（0xb974..0xb9ac） --- */
	if (period > RT_F0_PERIOD_MAX_US) {
		dev_info(dev, "F0 = %d Hz, F0 out of range, recalibration! retry = %d\n",
			 f0, retry);
		retry++;
		if (retry > RT_F0_RETRY_HARD_LIMIT)
			fallback = true;
		if (retry < RT_F0_RETRY_LIMIT && !fallback) {
			mutex_lock(lock);
			haptics_clear_fault(chip);
			rt_chip_set_in_calibration(chip, false);
			mutex_unlock(lock);
			goto again;
		}
	}

	dev_info(dev, "F0 = %d Hz\n", f0);

	/* --- step 12: 越界且重试用尽 → 用默认周期（0xcb60..0xcb78） --- */
	if (fallback) {
		dev_info(dev, "F0 not within the standard range, set default f0 value!\n");
		period = RT_F0_DEFAULT_PERIOD_US;
		rt_chip_set_cl_t_lra_us(chip, period);
	}

	/* --- step 13: 写入 HAP_SDAM（0xcb84..0xcbe4） --- */
	dev_dbg(dev, "start write motor f0 to HAP_SDAM, chip->config.cl_t_lra_us = %d\n",
		period);
	rc = rt_write_f0_to_sdam(chip, period);
	if (rc < 0 && rc != -ENODEV)
		goto out;

	/* --- step 14: 偏差复核 + _dev_warn（0xc7ac..0xc84c / src:1213） --- */
	rt_f0_verify_period(chip, period);

	rc = 0;
	goto out;

/* 持锁期间的错误出口：此处锁仍被持有 */
unlock:
	rt_chip_set_in_calibration(chip, false);
	mutex_unlock(lock);
	return rc;

out:
	rt_chip_set_in_calibration(chip, false);
	mutex_lock(lock);
	haptics_clear_fault(chip);
	mutex_unlock(lock);
	return rc;
}
