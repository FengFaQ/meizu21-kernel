// SPDX-License-Identifier: GPL-2.0
/*
 * mz_info - Meizu mobile phone hardware information
 *
 * Reconstructed from the vendor mz_info.ko (SM8650 / Flyme 12.6).
 * This is the main translation unit: the exported identification helpers,
 * the /proc/mz_info entries and the /bootinfo device-tree parsing.
 */
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/fs.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/of.h>
#include <linux/string.h>
#include <linux/errno.h>

static char sn[16];
static u32 bl_unlock;
static u32 sec;
static char chipid[64];
static u32 rf_id;
u32 nfc_rf_id;
u32 system_dp_exist;
static u32 hw_version;
static u32 project_id;
static u32 panelID;
u32 system_sec_stage;
static char psn[32];
static u32 sec_stage;
static char imei1[16];
static char imei2[16];
static char meid[16];
static char socid[12];
static char bl_version[16];
static char sw_version[16];
static u32 dp_exist;
static u32 ssr_flag;
static u32 rtx;
static char color[5];
static char ddr_manufacturer[16];

int star_unit_info_init(void);

const char *meizu_get_sn(void)
{
	return sn;
}
EXPORT_SYMBOL(meizu_get_sn);

int bootloader_is_unlock(void)
{
	return bl_unlock == 1 || bl_unlock == 2;
}
EXPORT_SYMBOL(bootloader_is_unlock);

int is_secure_chip(void)
{
	return sec == 1;
}
EXPORT_SYMBOL(is_secure_chip);

const char *meizu_get_chipid(void)
{
	return chipid;
}
EXPORT_SYMBOL(meizu_get_chipid);

u32 nfc_read_rf_id(void)
{
	nfc_rf_id = rf_id;
	return rf_id;
}
EXPORT_SYMBOL(nfc_read_rf_id);

bool is_minidump(void)
{
	return system_dp_exist == 0;
}
EXPORT_SYMBOL(is_minidump);

u32 meizu_get_hw_id(void)
{
	return hw_version;
}
EXPORT_SYMBOL(meizu_get_hw_id);

u32 meizu_get_project_id(void)
{
	return project_id;
}
EXPORT_SYMBOL(meizu_get_project_id);

void cs_set_lcd_id(unsigned int id)
{
	panelID = id;
}
EXPORT_SYMBOL(cs_set_lcd_id);

unsigned int cs_get_lcd_id(void)
{
	return panelID;
}
EXPORT_SYMBOL(cs_get_lcd_id);

bool is_white_lcd(void)
{
	return panelID & 1;
}
EXPORT_SYMBOL(is_white_lcd);

#define MZ_INFO_PROC(_name, _body)					\
	static int _name##_proc_show(struct seq_file *m, void *v);	\
	static int _name##_proc_open(struct inode *inode, struct file *file) \
	{								\
		return single_open(file, _name##_proc_show, pde_data(inode)); \
	}								\
	static const struct proc_ops _name##_proc_fops = {		\
		.proc_open	= _name##_proc_open,			\
		.proc_read	= seq_read,				\
		.proc_lseek	= seq_lseek,				\
		.proc_release	= single_release,			\
	};								\
	static int _name##_proc_show(struct seq_file *m, void *v) _body

MZ_INFO_PROC(psn, {
	seq_printf(m, "%s\n", psn);
	return 0;
})

MZ_INFO_PROC(sec, {
	seq_printf(m, "%s\n", sec ? "Secure Chip" : "Non-Secure Chip");
	return 0;
})

MZ_INFO_PROC(sec_stage, {
	seq_printf(m, "%s\n",
		   sec_stage == 1 ? "stage1" :
		   sec_stage == 2 ? "stage2" : "unkonwn");
	return 0;
})

MZ_INFO_PROC(sn, {
	seq_printf(m, "%s\n", sn);
	return 0;
})

MZ_INFO_PROC(imei1, {
	seq_printf(m, "%s\n", imei1);
	return 0;
})

MZ_INFO_PROC(imei2, {
	seq_printf(m, "%s\n", imei2);
	return 0;
})

MZ_INFO_PROC(meid, {
	seq_printf(m, "%s\n", meid);
	return 0;
})

MZ_INFO_PROC(socuid, {
	seq_printf(m, "%s", socid);
	seq_printf(m, "%053X\n", 0);
	return 0;
})

MZ_INFO_PROC(soc_version, {
	seq_printf(m, "%s\n", "SM8650");
	return 0;
})

MZ_INFO_PROC(bl_version, {
	seq_printf(m, "%s\n", bl_version);
	return 0;
})

MZ_INFO_PROC(sw_version, {
	seq_printf(m, "%s\n", sw_version);
	return 0;
})

MZ_INFO_PROC(model_name, {
	seq_printf(m, "%s\n", "m2461");
	return 0;
})

MZ_INFO_PROC(hw_version, {
	seq_printf(m, "0x%x\n", hw_version);
	return 0;
})

MZ_INFO_PROC(project_id, {
	seq_printf(m, "0x%02x\n", project_id);
	return 0;
})

MZ_INFO_PROC(is_mp, {
	seq_printf(m, "%d\n", hw_version > 14);
	return 0;
})

MZ_INFO_PROC(rf_id, {
	seq_printf(m, "0x%x\n", rf_id);
	return 0;
})

MZ_INFO_PROC(bl_unlock, {
	seq_printf(m, "%d\n", (int)bl_unlock);
	return 0;
})

MZ_INFO_PROC(dp_exist, {
	seq_printf(m, "%d\n", (int)dp_exist);
	return 0;
})

MZ_INFO_PROC(dp_type, {
	const char *type = dp_exist == 0 ? "minidump\n" : "unknown\n";

	if (dp_exist == 1)
		type = "fulldump\n";
	seq_puts(m, type);
	return 0;
})

MZ_INFO_PROC(ssr_flag, {
	seq_printf(m, "%d\n", (int)ssr_flag);
	return 0;
})

MZ_INFO_PROC(rtx, {
	seq_printf(m, "%d\n", (int)rtx);
	return 0;
})

MZ_INFO_PROC(colortype, {
	seq_printf(m, "%s\n", color);
	return 0;
})

MZ_INFO_PROC(chipid, {
	seq_printf(m, "%s\n", chipid);
	return 0;
})

MZ_INFO_PROC(lcd_id, {
	seq_printf(m, "0x%06x\n", panelID);
	return 0;
})

MZ_INFO_PROC(ddr_manufacturer, {
	seq_printf(m, "%s\n", ddr_manufacturer);
	return 0;
})

struct pentry {
	const char *name;
	const struct proc_ops *fops;
};

const struct pentry mz_info_entries[] = {
	{ "psn",		&psn_proc_fops },
	{ "sec",		&sec_proc_fops },
	{ "sec_stage",		&sec_stage_proc_fops },
	{ "sn",			&sn_proc_fops },
	{ "imei1",		&imei1_proc_fops },
	{ "imei2",		&imei2_proc_fops },
	{ "meid",		&meid_proc_fops },
	{ "socuid",		&socuid_proc_fops },
	{ "soc_version",	&soc_version_proc_fops },
	{ "bl_version",		&bl_version_proc_fops },
	{ "sw_version",		&sw_version_proc_fops },
	{ "model_name",		&model_name_proc_fops },
	{ "hw_version",		&hw_version_proc_fops },
	{ "project_id",		&project_id_proc_fops },
	{ "is_mp",		&is_mp_proc_fops },
	{ "rf_id",		&rf_id_proc_fops },
	{ "bl_unlock",		&bl_unlock_proc_fops },
	{ "dp_exist",		&dp_exist_proc_fops },
	{ "dp_type",		&dp_type_proc_fops },
	{ "ssr_flag",		&ssr_flag_proc_fops },
	{ "rtx",		&rtx_proc_fops },
	{ "colortype",		&colortype_proc_fops },
	{ "chipid",		&chipid_proc_fops },
	{ "lcd_id",		&lcd_id_proc_fops },
	{ "ddr_manufacturer",	&ddr_manufacturer_proc_fops },
};

static int get_property_value(struct device_node *np, const char *name, u32 *val)
{
	if (of_property_read_variable_u32_array(np, name, val, 1, 0) < 0) {
		pr_err("[mz_bootinfo] %s: read property %s error.\n",
		       __func__, name);
		return -1;
	}
	return 0;
}

static int get_property_string(struct device_node *np, const char *name,
			       char *buffer)
{
	const char *str;

	if (of_property_read_string(np, name, &str) < 0) {
		pr_err("[mz_bootinfo] %s: read property %s error.\n",
		       __func__, name);
		return -1;
	}
	strcpy(buffer, str);
	return 0;
}

static int __init proc_mzinfo_init(void)
{
	struct device_node *np;
	struct proc_dir_entry *dir;
	u32 val = 0;
	int i;

	np = of_find_node_opts_by_path("/bootinfo", NULL);
	if (!np) {
		pr_err("[mz_bootinfo] %s: Can't find /bootinfo node from FDT.\n",
		       __func__);
		return -1;
	}

	if (get_property_value(np, "sec", &sec) < 0) {
		pr_err("[mz_bootinfo] %s: Can't read sec.\n", __func__);
		return -1;
	}
	if (get_property_value(np, "sec_stage", &sec_stage) < 0) {
		pr_err("[mz_bootinfo] %s: Can't read sec.\n", __func__);
		return -1;
	}
	if (get_property_string(np, "psn", psn) < 0)
		return -1;
	if (get_property_string(np, "sn", sn) < 0)
		return -1;
	if (get_property_string(np, "imei1", imei1) < 0)
		return -1;
	if (get_property_string(np, "imei2", imei2) < 0)
		return -1;
	if (get_property_string(np, "meid", meid) < 0)
		return -1;
	if (get_property_string(np, "socid", socid) < 0)
		return -1;
	if (get_property_value(np, "rf_id", &rf_id) < 0)
		return -1;
	if (get_property_value(np, "project_id", &project_id) < 0)
		return -1;
	if (get_property_value(np, "hw_version", &hw_version) < 0)
		return -1;
	if (get_property_value(np, "sw_version", &val) < 0)
		return -1;
	snprintf(sw_version, sizeof(sw_version), "0x%08X", val);
	if (get_property_value(np, "bl_unlock", &bl_unlock) < 0)
		return -1;
	if (get_property_value(np, "dp_exist", &dp_exist) < 0)
		return -1;
	system_dp_exist = dp_exist;
	if (get_property_value(np, "lock_flag", &rtx) < 0)
		return -1;
	if (get_property_string(np, "color", color) < 0)
		return -1;
	if (get_property_string(np, "bl_version", bl_version) < 0)
		strcpy(bl_version, "unknown");
	if (get_property_value(np, "dis_id", &panelID) < 0) {
		pr_err("[mz_bootinfo] Can't not find dis_id!\n");
		panelID = 0;
	}
	if (get_property_string(np, "ddr_manufacturer",
				ddr_manufacturer) < 0)
		strcpy(ddr_manufacturer, "Unkown");
	get_property_value(np, "ssr_flag", &ssr_flag);
	snprintf(chipid, sizeof(chipid), "%s%s%021X", psn, socid, 0);
	system_sec_stage = sec_stage;

	dir = proc_mkdir("mz_info", NULL);
	if (!dir) {
		pr_err("[mz_bootinfo] MZ_INFO: Failed to create /proc/ entry\n");
		return -ENOMEM;
	}

	for (i = 0; i < ARRAY_SIZE(mz_info_entries); i++) {
		if (!proc_create(mz_info_entries[i].name, 0444, dir,
				 mz_info_entries[i].fops)) {
			pr_err("[mz_bootinfo] MZ_INFO: Failed to create /proc/mz_info entry nodes\n");
			return -ENOMEM;
		}
	}

	star_unit_info_init();
	return 0;
}
module_init(proc_mzinfo_init);

MODULE_DESCRIPTION("Meizu Mobilephone Hardware Information");
MODULE_AUTHOR("<bsp@meizu.com>");
MODULE_LICENSE("GPL");
