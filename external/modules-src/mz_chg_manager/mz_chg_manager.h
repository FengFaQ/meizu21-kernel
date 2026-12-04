/* SPDX-License-Identifier: GPL-2.0 */
/*
 * mz_chg_manager - Meizu charger manager interface.
 *
 * Reconstructed from the ROM .ko: the two enums are the module's own
 * (ROM .BTF enum chg_sta / enum chg_manager_plug_in_type) and live in a
 * header, not in the .c file - that is what makes genksyms record the
 * enumeration and fold it into the export CRC (see the rebuild report).
 */
#ifndef _MZ_CHG_MANAGER_H
#define _MZ_CHG_MANAGER_H

/* charge state reported on the mpower notifier chain (ROM BTF enum chg_sta) */
enum chg_sta {
	WIRE_CHARGING,
	WIRE_NCHARGING,
	WLS_CHARGING,
	WLS_NCHARGING
};

/* charger input selector (ROM BTF enum chg_manager_plug_in_type) */
enum chg_manager_plug_in_type {
	USB_PLUG_IN,
	WLS_PLUG_IN,
	PLUG_IN_TYPE_MAX
};

struct notifier_block;

int register_mpower_notifier(struct notifier_block *nb);
int unregister_mpower_notifier(struct notifier_block *nb);
void mz_chg_manager_update_plug_in_status(enum chg_manager_plug_in_type type,
					  int plug_in);

#endif /* _MZ_CHG_MANAGER_H */
