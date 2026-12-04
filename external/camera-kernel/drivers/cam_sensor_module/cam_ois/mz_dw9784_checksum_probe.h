/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * I54 cold07: fixed DW9784 firmware checksum observation probe, recovered
 * from the stock camera.ko precheck dw9784_checksum_fw_chk @0x16421c.
 *
 * Evidence (read-only camera.ko, sha256 bf00cb6a...):
 *   05/out/reworkCold07FirmwareQmiVbat01/checksum-fw-chk-disasm.log
 *
 * The stock precheck reads the observation word 0x700c and the status word
 * 0x700d with WORD address, WORD data and is_probing = true, attempting both
 * reads even when the first fails.  Its later bit-0 branch is a health
 * decision and is deliberately not reproduced here: this leaf only reports
 * the two raw words.
 *
 * The caller validates its own inputs and holds ctrl->ois_mutex for the
 * duration of the call; this leaf takes no lock of its own.
 *
 * No EXPORT_SYMBOL; the symbol stays inside camera.ko.
 */
#ifndef _MZ_DW9784_CHECKSUM_PROBE_H_
#define _MZ_DW9784_CHECKSUM_PROBE_H_

#include <linux/types.h>

struct cam_ois_ctrl_t;

/* Raw fixed-register observation pair; no derived health or status meaning. */
struct mz_dw9784_checksum_sample {
	u16 value;	/* 0x700c observation word */
	u16 status;	/* 0x700d status word */
};

/*
 * Read 0x700c then 0x700d (WORD/WORD, probing), attempting both reads as the
 * stock precheck does.  Returns the first negative camera_io_dev_read()
 * result and leaves @sample untouched; on complete success stores both low
 * 16 bits and returns 0.
 */
int mz_dw9784_read_checksum_status(struct cam_ois_ctrl_t *ctrl,
				   struct mz_dw9784_checksum_sample *sample);

#endif /* _MZ_DW9784_CHECKSUM_PROBE_H_ */
