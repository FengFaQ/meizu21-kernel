/* SPDX-License-Identifier: GPL-2.0 */
/*
 * mz_mbattery_logger - Meizu battery/charger periodic logger.
 *
 * Reconstructed from the ROM .ko.  The enum below is the module's own
 * (ROM .BTF enum mbattery_plug_in_type) and lives in this header, not in
 * the .c file: genksyms only records a compound type's members when the
 * definition comes from an #include'd file, so the exported
 * mz_mbattery_logger_update_plug_in_status() CRC (0x703be445) can only be
 * reproduced with the enum defined here (same mechanism as mz_chg_manager).
 */
#ifndef _MZ_MBATTERY_LOGGER_H
#define _MZ_MBATTERY_LOGGER_H

/* charger input selector (ROM BTF enum mbattery_plug_in_type) */
enum mbattery_plug_in_type {
	USB_IN,
	WLS_IN,
	PLUG_TYPE_MAX
};

void mz_mbattery_logger_update_plug_in_status(enum mbattery_plug_in_type type,
					      int plug_in);

#endif /* _MZ_MBATTERY_LOGGER_H */
