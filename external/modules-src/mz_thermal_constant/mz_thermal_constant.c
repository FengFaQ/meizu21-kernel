// SPDX-License-Identifier: GPL-2.0
/*
 * mz_thermal_constant.c — reconstructed from vendor_dlkm/mz_thermal_constant.ko
 *
 * Reconstruction basis: recovery line-for-line from disassembly. See
 * RECOVERY-NOTES.md for the address/insn evidence of every decision.
 */

#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/of.h>
#include <linux/of_device.h>
#include <linux/slab.h>
#include <linux/err.h>
#include <linux/thermal.h>

#include "mz_thermal_constant.h"

#define MZ_TC_TAG "mz_thermal_constant"

/*
 * .bss:0x0 (8 bytes, OBJECT "const_dev")
 * Single global device pointer; written in probe, read in get and by
 * nothing else (verified: only .text relocs to .bss are at 0x34/0x38,
 * 0x64, 0x8c, 0xa8, 0xec, 0x114 -- all inside thermal_const_probe/get).
 */
static struct thermal_const_device *const_dev;

/*
 * thermal_const_get — .text:0x134, size 28
 *
 *   134: adrp x8, .bss ; 138: ldr x8, [x8]        ; x8 = const_dev
 *   13c: cbz  x8, 0x148                          ; if (!const_dev) skip store
 *   140: ldr  w8, [x8, #0x8]                     ; const_dev->constant
 *   144: str  w8, [x1]                           ; *val = constant
 *   148: mov  w0, wzr ; 14c: ret                 ; return 0
 *
 * BTF FUNC_PROTO [7]: int (struct thermal_zone_device *, int *val). The tz
 * argument is never dereferenced (no use of x0 in the body).
 */
static int thermal_const_get(struct thermal_zone_device *tz, int *val)
{
	if (const_dev)
		*val = const_dev->constant;
	return 0;
}

/*
 * thermal_const_probe — .text:0x4, size 288 (72 insns)
 *
 * Register map recovered:
 *   x19 = pdev, x20 = &pdev->dev (0x18: add x20,x0,#0x10 => dev @0x10),
 *   x21 = pdev->dev.of_node (0x20: ldr x21,[x0,#0x2f8]),
 *   x22 = page of .bss (const_dev), w21 = constant default value.
 */
static int thermal_const_probe(struct platform_device *pdev)
{
	struct device_node *np = pdev->dev.of_node;
	struct thermal_const_device *tcd;
	int ret;

	/*
	 * 0x28: w1 = #0x98 (152 = sizeof(struct thermal_const_device),
	 *        confirmed by BTF STRUCT[4] size=152)
	 * 0x2c: w2 = #0xdc0. GFP_KERNEL = 0xcc0 (_GFP_IO|_GFP_FS|_GFP_RECLAIM);
	 *       0xdc0 adds __GFP_ZERO (0x100) => this is devm_kzalloc().
	 */
	tcd = devm_kzalloc(&pdev->dev, sizeof(*tcd), GFP_KERNEL);
	const_dev = tcd;
	if (!tcd)                      /* 0x3c: cbz x0 -> 0xb8 */
		return -ENOMEM;         /* 0xb8: mov w0, #-0xc */

	/*
	 * 0x40: x2 = tcd + 0x8 => &tcd->constant (BTF member @64 bits)
	 * 0x44/0x48: x1 = "constant"   (rodata.str1.1+0x52)
	 * 0x50: w3 = 1, 0x54: x4 = 0  => nr=1, index=0
	 * NOTE: uses the local x0 (allocation result), not a .bss reload.
	 */
	ret = of_property_read_variable_u32_array(np, "constant", &tcd->constant,
						  1, 0);
	if (ret < 0) {                 /* 0x60: tbnz w0,#0x1f */
		/*
		 * 0xd0..0xe4: pr_err("%s:%s read constant fail\n",
		 *             "mz_thermal_constant", __func__)
		 * 0xec: ldr x2,[x22] -> RELOADS the global from .bss
		 * 0x58: w21 = 1 ; 0xf0: str w21,[x2,#0x8]  => default 1
		 */
		pr_err("%s:%s read constant fail\n", MZ_TC_TAG, __func__);
		const_dev->constant = 1;
	}

	/*
	 * From here on the ROM re-loads the global at every use
	 * (0x64, 0x8c, 0xa8, 0xec all do: ldr x?, [x22] ; .bss), which means the
	 * original source talked to `const_dev` directly rather than to a cached
	 * local. Reproduced verbatim so the codegen shape matches.
	 */
	const_dev->dev = &pdev->dev;   /* 0x7c: str x20,[x2] */
	/*
	 * 0x6c/0x70: x8 = .text+0x134 (thermal_const_get)
	 * 0x80: str x8,[x2,#0x28] -> ops + 0x10: get_temp slot
	 *       (ops @24 in struct, get_temp @16 in thermal_zone_device_ops)
	 */
	const_dev->ops.get_temp = thermal_const_get;

	/*
	 * 0x74: x0 = &pdev->dev, 0x78: w1 = 0 (id),
	 * x2 = const_dev (data), x3 = const_dev + 0x18 (&ops)
	 */
	const_dev->tz_dev = devm_thermal_of_zone_register(&pdev->dev, 0,
							  const_dev,
							  &const_dev->ops);
	if (IS_ERR(const_dev->tz_dev)) {  /* 0x90: cmn x0,#0xfff ; 0x98: b.hs */
		/*
		 * 0xf8..0x10c: pr_err("%s:%s thermal constatnt TZ register
		 * failed. err:%ld\n", tag, __func__, PTR_ERR(tz))
		 * x3 was saved at 0x88 (mov x3,x0) and used as the %ld arg.
		 */
		pr_err("%s:%s thermal constatnt TZ register failed. err:%ld\n",
		       MZ_TC_TAG, __func__, (long)const_dev->tz_dev);
		/* 0x118: ldr w0,[x8,#0x10] ; 0x11c: str xzr,[x8,#0x10] */
		ret = PTR_ERR(const_dev->tz_dev);
		const_dev->tz_dev = NULL;
		return ret;
	}

	/* 0x9c: x0 = tz, 0xa0: w1 = 5 (THERMAL_DEVICE_UP) */
	thermal_zone_device_update(const_dev->tz_dev, THERMAL_DEVICE_UP);

	/* 0xb0: str x8,[x19,#0xa8] => platform_set_drvdata(pdev, const_dev) */
	platform_set_drvdata(pdev, const_dev);
	return 0;
}

/*
 * thermal_const_remove — .text:0x128, size 8
 *   128: mov w0, wzr ; 12c: ret   => return 0, no side effects at all.
 * Bound through platform_driver.remove (INT return, not remove_new).
 */
static int thermal_const_remove(struct platform_device *pdev)
{
	return 0;
}

/*
 * thermal_const_match — .rodata (OBJECT, 400 bytes = 2 x of_device_id
 * sizeof = 32+32+128+8 = 200). Entry 0 carries only .compatible:
 *   .rodata+0x40 = "meizu,thermal-const"  (compatible @ +64)
 *   .data+0x58 (driver.driver.of_match_table) relocates to .rodata+0
 * Entry 1 is the all-zero terminator.
 */
static const struct of_device_id thermal_const_match[] = {
	{ .compatible = "meizu,thermal-const" },
	{ }
};
MODULE_DEVICE_TABLE(of, thermal_const_match);

/*
 * thermal_const_driver — .data:0x0, size 248
 *   .data+0x0  R_AARCH64_ABS64 .text+0x4    -> .probe
 *   .data+0x8  R_AARCH64_ABS64 .text+0x128  -> .remove
 *   .data+0x30 R_AARCH64_ABS64 .rodata.str1.1 -> .driver.name = "thermal_const"
 *   .data+0x58 R_AARCH64_ABS64 .rodata      -> .driver.of_match_table
 */
static struct platform_driver thermal_const_driver = {
	.probe = thermal_const_probe,
	.remove = thermal_const_remove,
	.driver = {
		.name = "thermal_const",
		.of_match_table = thermal_const_match,
	},
};

/* .init.text:0x4 (44 bytes): __platform_driver_register(&drv, THIS_MODULE) */
static int __init thermal_const_init(void)
{
	return platform_driver_register(&thermal_const_driver);
}

/* .exit.text:0x4 (36 bytes): platform_driver_unregister(&drv) */
static void __exit thermal_const_exit(void)
{
	platform_driver_unregister(&thermal_const_driver);
}

module_init(thermal_const_init);
module_exit(thermal_const_exit);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Meizu thermal constant driver");