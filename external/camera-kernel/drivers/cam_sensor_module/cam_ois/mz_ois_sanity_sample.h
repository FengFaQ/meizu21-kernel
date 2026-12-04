/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * I54-06: fixed-sample OIS reader recovered from the stock sanity loop.
 *
 * Stock provenance (read-only camera.ko, sanity_show):
 *   out/reworkCold07VerifyFourAndCaliState/objdump-operands.log
 *     0x162bbc: camera_io_dev_read(..., 0x843f, WORD, WORD, true)
 *     0x162bd8: tbnz w0,#31 -> fail
 *     0x162be4: camera_io_dev_read(..., 0x84bf, WORD, WORD, true)
 *     0x162bfc: tbnz w0,#31 -> fail
 *     0x162c00: ldursh w8,[x29,#-0x14]   ; y = (s16)slot
 *     0x162c04: sxth   w9,w25            ; x = (s16)slot
 *
 * Only these two fixed addresses exist in this leaf.  There is no generic
 * register interface, no persistence, no write and no attribute registration.
 *
 * The caller must validate its own inputs and hold ctrl->ois_mutex for the
 * duration of the call; this leaf takes no lock of its own.
 *
 * No EXPORT_SYMBOL; the symbol stays inside camera.ko.
 */
#ifndef _MZ_OIS_SANITY_SAMPLE_H_
#define _MZ_OIS_SANITY_SAMPLE_H_

#include <linux/types.h>

struct cam_ois_ctrl_t;

/*
 * Read the two fixed axis samples (0x843f then 0x84bf, WORD/WORD, probing).
 * Returns the first negative camera_io_dev_read() result immediately; on
 * complete success stores both sign-extended low halves and returns 0.
 */
int mz_ois_sanity_read_sample(struct cam_ois_ctrl_t *ctrl, s16 *x, s16 *y);

#endif /* _MZ_OIS_SANITY_SAMPLE_H_ */
