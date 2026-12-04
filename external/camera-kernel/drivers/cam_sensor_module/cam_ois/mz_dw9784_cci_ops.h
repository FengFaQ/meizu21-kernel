/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Open-source DW9784 OIS firmware-upgrade CCI backend.
 *
 * This is the real hardware backend behind the published "fw_upgrade" sysfs
 * attribute.  It implements the five callbacks of struct mz_dw9784_upgrade_ops
 * with the exact CCI transactions recovered from the stock Flyme 12.6.0
 * camera.ko (see dw9784-program-disasm-evidence.md next to this file):
 *
 *   prepare  0xd001=0, flash-access handshake, 0xde01=0, wait ready
 *   program  0xfd00=0x5252, eflash erase, 10,240 word writes at 0x8000+i,
 *            0xde01=0x1000 handshake, PID erase, 256 word writes at 0x8000+i
 *   verify   LOCAL reset (0xd002=1 / 0xd001=1 / 0xebf1=0x56fa) then read
 *            0x700c/0x700d; bit 0 of the low byte of 0x700d means bad checksum
 *   restore  0xd000=0, 1000 us settle
 *   recover  rerun the LOCAL reset to return the chip to a known state
 *
 * All register accesses are WORD address / WORD data, one register per
 * transfer, exactly like the stock camera_i2c_write_bytes()/camera_io_dev_*
 * pair.  No 20,992-byte firmware array is compiled in: the image is obtained
 * through mz_ois_fw_loader's request_firmware("dw9784_ois.bin") path.
 *
 * Locking: the caller (mz_ois_owned_fw_attr_show / the upgrade executor)
 * holds ctrl->ois_mutex for the whole upgrade.  No callback here takes
 * ctrl->ois_mutex or sleeps longer than the stock udelay/request_firmware
 * sequence.
 *
 * No EXPORT_SYMBOL; the symbols stay inside camera.ko.
 */
#ifndef MZ_DW9784_CCI_OPS_H
#define MZ_DW9784_CCI_OPS_H

#include <linux/types.h>

struct cam_ois_ctrl_t;
struct mz_dw9784_upgrade_ops;

#ifndef MZ_DW9784_CCI_OPS_FW_MODULE_STATE_OFFSET
/*
 * Stock dw9784_download_fw() patches the last main-segment word
 * (image byte offset 0x4ffe) before programming.  The normal (non-forced)
 * path writes zero there; mz_dw9784_cci_load_firmware() reproduces that.
 */
#define MZ_DW9784_CCI_OPS_FW_MODULE_STATE_OFFSET	0x4ffeu
#endif

/* The complete, non-NULL five-callback ops table. */
extern const struct mz_dw9784_upgrade_ops mz_dw9784_cci_ops;

/*
 * Load and validate the open-source firmware image for @ctrl.
 *
 * Uses mz_ois_fw_load() (request_firmware "dw9784_ois.bin"), validates the
 * frozen 20,992-byte geometry, copies the blob into a kernel buffer and
 * zeroes the stock module-state word at byte 0x4ffe.  The caller frees
 * *image with kfree().  On failure *image is NULL and *length is zero.
 *
 * This is the loader-based replacement for mz_dw9784_stage_normal_transfer();
 * the upgrade executor calls it with the controller that is also its ops
 * context.
 *
 * Returns 0, -EINVAL, -ENOENT (firmware absent, fail closed), -EIO,
 * -EBADMSG or -ENOMEM.
 */
int mz_dw9784_cci_load_firmware(struct cam_ois_ctrl_t *ctrl, u8 **image,
				size_t *length);

#endif /* MZ_DW9784_CCI_OPS_H */
