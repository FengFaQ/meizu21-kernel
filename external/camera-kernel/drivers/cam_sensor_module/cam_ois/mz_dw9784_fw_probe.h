/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * I54 cold07: fixed DW9784 identity/firmware probe, recovered from the
 * stock camera.ko prechecks.
 *
 * Stock provenance (read-only camera.ko):
 *   out/cold07-fw-qmi-vbat01/10-chip_id_chk.dis  (dw9784_chip_id_chk)
 *   out/cold07-fw-qmi-vbat01/11-fw_ver_chk.dis   (dw9784_fw_ver_chk)
 *
 * dw9784_chip_id_chk reads 0x7000 with WORD address, WORD data and
 * is_probing = true.  dw9784_fw_ver_chk reads 0x7001 and then 0x7002 the
 * same way, attempts both fixed reads, and returns the 0x7001 slot.
 *
 * The stock functions log a negative read and still use the value that the
 * slot happened to hold.  These kernel precheck primitives preserve the
 * error instead: the first negative camera_io_dev_read() result is returned
 * and no identity/version is published.  A caller must stop device selection
 * or firmware upgrade on any negative result.
 *
 * Only these three fixed addresses exist in this leaf.  There is no generic
 * register interface and no write operation.
 *
 * The caller validates its own inputs and holds ctrl->ois_mutex for the
 * duration of the call; this leaf takes no lock of its own.
 *
 * No EXPORT_SYMBOL; the symbols stay inside camera.ko.
 */
#ifndef _MZ_DW9784_FW_PROBE_H_
#define _MZ_DW9784_FW_PROBE_H_

#include <linux/types.h>

struct cam_ois_ctrl_t;

/*
 * Read the fixed chip-id register 0x7000 (WORD/WORD, probing).
 * Returns the first negative camera_io_dev_read() result; on success stores
 * the low 16 bits and returns 0.
 */
int mz_dw9784_read_chip_id(struct cam_ois_ctrl_t *ctrl, u16 *id);

/*
 * Read the fixed firmware version registers 0x7001 then 0x7002
 * (WORD/WORD, probing), attempting both reads as the stock precheck does.
 * Returns the first negative result and publishes nothing; on complete
 * success stores both low 16 bits and returns 0.
 */
int mz_dw9784_read_fw_versions(struct cam_ois_ctrl_t *ctrl, u16 *primary,
			       u16 *secondary);

#endif /* _MZ_DW9784_FW_PROBE_H_ */
