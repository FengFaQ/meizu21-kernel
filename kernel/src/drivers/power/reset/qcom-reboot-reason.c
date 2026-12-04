// SPDX-License-Identifier: GPL-2.0-only
/* Copyright (c) 2019, 2021 The Linux Foundation. All rights reserved.
 *
 * Meizu-private panic recording extension.
 *
 * Reconstructed from:
 *   /Volumes/机械/设备树/reverse/extracted/vendor_ramdisk_full/lib/modules/
 *       qcom-reboot-reason.ko
 *   sha256 be01b97ee6750cc369c2cac434a94aee7e22587fa9fca90bdb017db31fa07520
 *
 * Every increment over the 111-line upstream driver is annotated with the ROM
 * address (section + offset) that proves it.  Symbol/offset mapping is recorded
 * in 07-verify/REBUILD-qcom_reboot_reason.md.
 */

#include <linux/err.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/io.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/module.h>
#include <linux/reboot.h>
#include <linux/pm.h>
#include <linux/of_address.h>
#include <linux/nvmem-consumer.h>
#include <linux/notifier.h>
#include <linux/panic.h>
#include <linux/panic_notifier.h>
#include <linux/types.h>

struct qcom_reboot_reason {
	struct device *dev;
	struct notifier_block reboot_nb;
	struct nvmem_cell *nvmem_cell;
	/* ROM: struct is 0x40 bytes (probe allocates 0x40 at .text+0x24);
	 * panic_nb lives at +0x28, priority at +0x38 (.text+0x90/0x8c).
	 */
	struct notifier_block panic_nb;
};

struct poweroff_reason {
	const char *cmd;
	unsigned char pon_reason;
};

/* ROM: .data+0x178, 96 bytes = 6 entries of 16 bytes (5 + terminator).
 * Entry layout proven by .text+0x21c (`ldr w2, [entry + 0x8]` -> strncmp
 * length) and .text+0x3bc (`add x1, entry, #0xc` -> nvmem_cell_write byte).
 * Field names below are inferred; layout/size are exact.
 */
struct mz_poweroff_reason {
	const char *cmd;
	unsigned int len;
	unsigned char pon_reason;
};

/* ROM: .data+0xf8, 128 bytes = 8 entries of 16 bytes (7 + terminator).
 * Upstream 6 entries plus {"ffbm", 0x41} (.rela.data +0x158 ->
 * .rodata.str1.1+0x70 "ffbm", reason byte 0x41 at .data+0x160).
 */
static struct poweroff_reason reasons[] = {
	{ "recovery",			0x01 },
	{ "bootloader",			0x02 },
	{ "rtc",			0x03 },
	{ "dm-verity device corrupted",	0x04 },
	{ "dm-verity enforcing",	0x05 },
	{ "keys clear",			0x06 },
	{ "ffbm",			0x41 },
	{}
};

/* ROM: .data+0x178; strings/len/pon_reason recovered from .rela.data and the
 * .data bytes:
 *   +0x178 .rodata.str1.1+0x88 "oem-"          len 4  pon 0x17
 *   +0x188 .rodata.str1.1+0x14a "edl"          len 3  pon 0x1a
 *   +0x198 .rodata.str1.1+0x70 "ffbm"          len 4  pon 0x41
 *   +0x1a8 .rodata.str1.1+0xb4 "exit-ffbm"     len 9  pon 0x42
 *   +0x1b8 .rodata.str1.1+0x8d "userrequested" len 13 pon 0x1c
 *   +0x1c8 terminator (all zero)
 */
static struct mz_poweroff_reason mz_reasons[] = {
	{ "oem-",		4,  0x17 },
	{ "edl",		3,  0x1a },
	{ "ffbm",		4,  0x41 },
	{ "exit-ffbm",		9,  0x42 },
	{ "userrequested",	13, 0x1c },
	{}
};

/* ROM: .bss+0x00 and .bss+0x08, 8-byte OBJECT GLOBAL, exported in
 * __ksymtab_gpl (CRC 0x2b2b75ef / 0x0dc99d25).  The indirect calls at
 * .text+0x464/0x494/0x4c4 use the kCFI hash 0x7f318e9b, which clang emits
 * for `_Bool (void)`; they return true to trigger the panic below.
 */
bool (*get_fastboot_panic)(void);
EXPORT_SYMBOL_GPL(get_fastboot_panic);

bool (*get_recovery_panic)(void);
EXPORT_SYMBOL_GPL(get_recovery_panic);

/* ROM: .bss+0x10, 1 byte.  Set by the panic notifier and read by the reboot
 * notifier (.text+0x134 ldrb / .text+0x2fc branch, .text+0x550 strb).
 */
static bool in_panic;

static int qcom_reboot_reason_reboot(struct notifier_block *this,
				     unsigned long event, void *ptr)
{
	char *cmd = ptr;
	struct qcom_reboot_reason *reboot = container_of(this,
		struct qcom_reboot_reason, reboot_nb);
	struct poweroff_reason *reason;
	struct mz_poweroff_reason *mz_reason;
	bool match = false;
	unsigned char pon_reason;

	/* ROM .text+0x12c..0x13c: if (in_panic) -> .text+0x2fc */
	if (in_panic) {
		pon_reason = 0x1b;	/* ROM .text+0x2fc mov w8, #0x1b */
		nvmem_cell_write(reboot->nvmem_cell, &pon_reason, 1);
		pr_info("%s: panic restart!!!\n", __func__);
		return NOTIFY_OK;
	}

	/* ROM .text+0x148: if (!cmd) -> .text+0x320 */
	if (!cmd) {
		pon_reason = 0x19;	/* ROM .text+0x320 mov w8, #0x19 */
		nvmem_cell_write(reboot->nvmem_cell, &pon_reason, 1);
		pr_info("%s: normal restart!!!\n", __func__);
		return NOTIFY_OK;
	}

	for (reason = reasons; reason->cmd; reason++) {
		if (!strcmp(cmd, reason->cmd)) {
			nvmem_cell_write(reboot->nvmem_cell,
					 &reason->pon_reason,
					 sizeof(reason->pon_reason));
			pr_info("%s: normal restart(%s)!!!\n", __func__, cmd);

			/* ROM .text+0x43c: both hooks must be installed, then
			 * per-reason trigger:
			 *   0x01 -> get_recovery_panic, panic("enter recovery: trigger dump")
			 *   0x02 -> get_fastboot_panic, panic("enter fastboot: trigger dump")
			 *   0x04 -> get_fastboot_panic, panic("enter dm-verity device corrupted: trigger dump")
			 */
			if (get_fastboot_panic && get_recovery_panic) {
				if (reason->pon_reason == 0x01 &&
				    get_recovery_panic())
					panic("enter recovery: trigger dump");
				if (reason->pon_reason == 0x02 &&
				    get_fastboot_panic())
					panic("enter fastboot: trigger dump");
				if (reason->pon_reason == 0x04 &&
				    get_fastboot_panic())
					panic("enter dm-verity device corrupted: trigger dump");
			}
			match = true;
			break;
		}
	}

	/* ROM .text+0x204..0x2c0: prefix match over mz_reasons. */
	for (mz_reason = mz_reasons; mz_reason->cmd; mz_reason++) {
		if (!strncmp(cmd, mz_reason->cmd, mz_reason->len)) {
			/* ROM .text+0x3b8: write entry->pon_reason */
			nvmem_cell_write(reboot->nvmem_cell,
					 &mz_reason->pon_reason, 1);
			pr_info("%s: normal restart(%s)!!!\n", __func__, cmd);
			return NOTIFY_OK;
		}
	}

	/* ROM .text+0x350: no reason matched -> 0x18 (24). */
	if (!match) {
		pon_reason = 0x18;	/* ROM .text+0x350 mov w8, #0x18 */
		nvmem_cell_write(reboot->nvmem_cell, &pon_reason, 1);
		pr_info("%s: normal restart(%s)!!!\n", __func__, cmd);
	}

	return NOTIFY_OK;
}

/* ROM: .text+0x51c, 128 bytes.  container_of(this, ..., panic_nb) makes the
 * nvmem_cell load `ldur x0, [x0, #-8]` (.text+0x54c) since panic_nb is at
 * +0x28 and nvmem_cell at +0x20.
 */
static int qcom_reboot_reason_panic(struct notifier_block *this,
				    unsigned long event, void *ptr)
{
	struct qcom_reboot_reason *reboot = container_of(this,
		struct qcom_reboot_reason, panic_nb);
	unsigned char pon_reason = 0x1b;	/* ROM .text+0x548 */

	in_panic = true;			/* ROM .text+0x550 */
	nvmem_cell_write(reboot->nvmem_cell, &pon_reason, 1);
	pr_info("%s: panic restart!!!\n", __func__);
	return NOTIFY_OK;
}

static int qcom_reboot_reason_probe(struct platform_device *pdev)
{
	struct qcom_reboot_reason *reboot;

	reboot = devm_kzalloc(&pdev->dev, sizeof(*reboot), GFP_KERNEL);
	if (!reboot)
		return -ENOMEM;

	reboot->dev = &pdev->dev;

	reboot->nvmem_cell = nvmem_cell_get(reboot->dev, "restart_reason");

	if (IS_ERR(reboot->nvmem_cell))
		return PTR_ERR(reboot->nvmem_cell);

	reboot->reboot_nb.notifier_call = qcom_reboot_reason_reboot;
	reboot->reboot_nb.priority = 255;
	register_reboot_notifier(&reboot->reboot_nb);

	/* ROM .text+0x74..0x94: register the panic notifier at priority
	 * INT_MAX (0x7fffffff) on panic_notifier_list.
	 */
	reboot->panic_nb.notifier_call = qcom_reboot_reason_panic;
	reboot->panic_nb.priority = INT_MAX;
	atomic_notifier_chain_register(&panic_notifier_list,
				       &reboot->panic_nb);

	platform_set_drvdata(pdev, reboot);

	return 0;
}

static int qcom_reboot_reason_remove(struct platform_device *pdev)
{
	struct qcom_reboot_reason *reboot = platform_get_drvdata(pdev);

	unregister_reboot_notifier(&reboot->reboot_nb);
	/* ROM .text+0xdc..0xe8 */
	atomic_notifier_chain_unregister(&panic_notifier_list,
					 &reboot->panic_nb);

	return 0;
}

static const struct of_device_id of_qcom_reboot_reason_match[] = {
	{ .compatible = "qcom,reboot-reason", },
	{},
};
MODULE_DEVICE_TABLE(of, of_qcom_reboot_reason_match);

static struct platform_driver qcom_reboot_reason_driver = {
	.probe = qcom_reboot_reason_probe,
	.remove = qcom_reboot_reason_remove,
	.driver = {
		.name = "qcom-reboot-reason",
		.of_match_table = of_match_ptr(of_qcom_reboot_reason_match),
	},
};

module_platform_driver(qcom_reboot_reason_driver);

MODULE_DESCRIPTION("MSM Reboot Reason Driver");
MODULE_LICENSE("GPL v2");
