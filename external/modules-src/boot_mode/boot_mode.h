/* SPDX-License-Identifier: GPL-2.0 */
/*
 * boot_mode.ko interface (vendor, ROM-only module).
 *
 * The enum is anonymous in the ROM's BTF, so the vendor header defines it
 * without a tag (note the vendor's BOOT_MODE_NOMAL typo, kept verbatim).
 * get_boot_mode() is exported by boot_mode.ko (vendor CRC 0x8ff3f9d0).
 */
#ifndef _MZ_BOOT_MODE_H
#define _MZ_BOOT_MODE_H

enum {
	BOOT_MODE_NONE = 0,
	BOOT_MODE_NOMAL,
	BOOT_MODE_RECOVERY,
	BOOT_MODE_CHARGE,
	BOOT_MODE_FFBM,
	BOOT_MODE_ALARM,
};

extern int get_boot_mode(void);

#endif /* _MZ_BOOT_MODE_H */
