/* SPDX-License-Identifier: GPL-2.0 */
/*
 * mz_soc_linearize - Meizu SoC (fuel gauge -> UI) linearize interface.
 *
 * The enum and the exported prototypes live in this header on purpose:
 * genksyms only records compound types that come in through #include, so a
 * definition written in the .c file degrades to {UNKNOWN} and the export CRC
 * cannot match the ROM (same lesson as mz_chg_manager).
 */
#ifndef _MZ_SOC_LINEARIZE_H
#define _MZ_SOC_LINEARIZE_H

#include <linux/types.h>

/* charger input selector (ROM .BTF enum chg_manager_plug_in_type) */
enum chg_manager_plug_in_type {
	USB_PLUG_IN,
	WLS_PLUG_IN,
	PLUG_IN_TYPE_MAX
};

u32 mz_battery_mapping(u32 mapping_soc);
u32 mz_soc_linearize_entry(u32 fg_soc);
void mz_soc_linearize_plug_in_status(enum chg_manager_plug_in_type type,
				     int plug_in);

#endif /* _MZ_SOC_LINEARIZE_H */
