// SPDX-License-Identifier: GPL-2.0
/*
 * boot_mode.ko — Meizu boot-mode provider (ROM-only module, rebuild).
 *
 * Exports get_boot_mode() (vendor CRC 0x8ff3f9d0) and, at init time, reads
 * the boot mode from the /bootinfo FDT node and writes a "version" blob
 * (platform / UTS version / PSN / SN / IMEI1 / IMEI2 / MEID) into the
 * mzversion_region reserved-memory area.
 */
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/io.h>
#include <linux/string.h>
#include <linux/utsname.h>

unsigned int boot_mode;

const unsigned int get_boot_mode(void)
{
	return boot_mode;
}
EXPORT_SYMBOL(get_boot_mode);

static __always_inline void __init mz_version_init(void)
{
	struct resource res;
	struct device_node *node;
	struct device_node *bootinfo;
	const char *str = NULL;
	unsigned int len;
	char *buf;

	memset(&res, 0, sizeof(res));
	node = of_find_node_opts_by_path("/reserved-memory", NULL);
	if (!node) {
		pr_err("[boot_mode] %s: failed to find reserved-memory node\n", __func__);
		return;
	}
	node = of_find_node_by_name(node, "mzversion_region");
	if (!node) {
		pr_err("[boot_mode] %s: Can't find mzversion_region node from FDT.\n", __func__);
		return;
	}
	if (of_address_to_resource(node, 0, &res)) {
		pr_err("[boot_mode] %s: failed to find data for mzversion memory\n", __func__);
		return;
	}

	len = res.end - res.start + 1;
	buf = memremap(res.start, len, MEMREMAP_WB);
	memset(buf, 0, len);

	strcat(buf, "PLATFORM: pineapple\n");
	strcat(buf, "LINUX_UTS_VERSION: ");
	strcat(buf, init_uts_ns.name.version);
	strcat(buf, "\n");

	bootinfo = of_find_node_opts_by_path("/bootinfo", NULL);
	if (!bootinfo) {
		pr_err("[boot_mode] %s: Can't find /bootinfo node from FDT.\n", __func__);
		strcat(buf, "Can't find /bootinfo node from FDT.\n");
		return;
	}

	strcat(buf, "PSN: ");
	if (of_property_read_string(bootinfo, "psn", &str) < 0)
		strcat(buf, "NA");
	else
		strcat(buf, str);

	strcat(buf, "\nSN: ");
	if (of_property_read_string(bootinfo, "sn", &str) < 0)
		strcat(buf, "NA");
	else
		strcat(buf, str);

	strcat(buf, "\nIMEI1: ");
	if (of_property_read_string(bootinfo, "imei1", &str) < 0)
		strcat(buf, "NA");
	else
		strcat(buf, str);

	strcat(buf, "\nIMEI2: ");
	if (of_property_read_string(bootinfo, "imei2", &str) < 0)
		strcat(buf, "NA");
	else
		strcat(buf, str);

	strcat(buf, "\nMEID: ");
	if (of_property_read_string(bootinfo, "meid", &str) < 0)
		strcat(buf, "NA");
	else
		strcat(buf, str);

	strcat(buf, "\n");
}

static int __init mz_boot_mode_init(void)
{
	struct device_node *node;
	int ret;

	node = of_find_node_opts_by_path("/bootinfo", NULL);
	if (!node) {
		pr_err("[boot_mode] %s: Can't find /bootinfo node from FDT.\n", __func__);
	} else {
		ret = of_property_read_u32_array(node, "boot_mode", &boot_mode, 1);
		if (ret < 0)
			pr_err("[boot_mode] %s: read property boot_mode error.\n", __func__);
	}

	mz_version_init();
	return 0;
}
module_init(mz_boot_mode_init);

MODULE_AUTHOR("<bsp@meizu.com>");
MODULE_LICENSE("GPL");
