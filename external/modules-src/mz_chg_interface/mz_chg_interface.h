/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * mz_chg_interface.h - Meizu charger interface public ABI.
 *
 * Reconstructed from the ROM module mz_chg_interface.ko split BTF
 * (07-verify/REBUILD-mz_chg_interface.md):
 *   - enum discharging_voter (5 enumerators, no explicit values)
 *   - void mz_chg_discharging_vote(enum discharging_voter, bool)   (export)
 *   - void mz_chg_interface_register_cd(void)                      (export)
 *   - enum mz_battery_property_id  (305..310)
 *   - enum mz_usb_property_id      (285..289)
 *
 * The text below is load-bearing for the exported CRCs: genksyms hashes the
 * expanded declaration, it only expands compound types that come from an
 * included file, and the ROM header spelled the enumerators without explicit
 * values and with a trailing comma.  mz_chg_discharging_vote = 0xa2f5cb8c and
 * mz_chg_interface_register_cd = 0x3358eded are reproduced from this text
 * (verified through .<obj>.o.cmd #SYMVER, see the rebuild report).
 */
#ifndef _MZ_CHG_INTERFACE_H
#define _MZ_CHG_INTERFACE_H

#include <linux/types.h>
#include <linux/kobject.h>

enum discharging_voter {
	CMD_DISCHARGING,
	USB_CONNECTOR_HOT,
	USER_CHARGE_LIMIT,
	USER_WLS_CHARGE_LIMIT,
	DISCHARGING_VOTER_MAX,
};

void mz_chg_discharging_vote(enum discharging_voter voter, bool discharging);
void mz_chg_interface_register_cd(void);

/* Meizu private power_supply property ids (ROM BTF enums; indices 285..289 and
 * 305..310 are free in the upstream enum power_supply_property). */
enum mz_battery_property_id {
	MZ_BATT_PROP_MIN = 305,
	MZ_BATT_CMD_DISCHARGING = 305,
	MZ_BATT_WIRED_LEVEL = 306,
	MZ_BATT_MAX_FCC = 307,
	MZ_BATT_THERMAL_FCC = 308,
	MZ_BATT_DISCHARGE_CUR = 309,
	MZ_BATT_PROP_MAX = 310,
};

enum mz_usb_property_id {
	MZ_USB_PROP_MIN = 285,
	MZ_USB_TYPEC_ORIENTATION = 285,
	MZ_USB_PARTNER_TYPE = 286,
	MZ_USB_MOISTURE_DET_EN = 287,
	MZ_USB_MOISTURE_DET_STS = 288,
	MZ_USB_PROP_MAX = 289,
};

/*
 * meizu_sys sysfs helper ABI.  Byte-for-byte the same structs as
 * 05-modules/meizu_sys/meizu_sys.h (the authoritative reconstruction from the
 * ROM meizu-sys.ko BTF); duplicated here so this module builds stand-alone.
 */
struct mz_sysfs_attr;

struct mz_sysfs_directory {
	const char *dirname;
	struct kobject *dir;
	struct mz_sysfs_attr *attrs;
	size_t attrs_size;
	void *args;
};

struct mz_sysfs_attr {
	struct kobj_attribute kattr;
	struct mz_sysfs_directory *parent;
};

int mz_sysfs_create_directory(struct mz_sysfs_directory *directory, void *args);
int mz_sysfs_create_directory_specify_parent(struct mz_sysfs_directory *directory,
					     void *args, struct kobject *parent);
void mz_sysfs_destory_directory(struct mz_sysfs_directory *directory);

#endif /* _MZ_CHG_INTERFACE_H */
