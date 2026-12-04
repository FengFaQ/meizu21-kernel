/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * I54-02 stock OIS calibration-status show body.
 *
 * Stock provenance (read-only camera.ko bf00cb6a..., 6,201,496 B):
 *   ois_cali_show @ .text+0x162144 (348 bytes)
 *   relocations:
 *     0x162158/0x162164  debug_mdl / debug_priority   (log gating only)
 *     0x162188           vzalloc
 *     0x16218c/0x1621b0  GLOBAL cali_exec_result (.data+0x7f518)
 *     0x1621a4           read_data_form_partition @0x18b040
 *     0x1621b4           vfree
 *     0x162218           .rodata.str1.1+0x1aa02 == "%d\n"
 *     0x162228           sprintf
 *
 * This is the pure show body only.  It is NOT the I54-06 "cali_data"
 * self-store attribute (ois_cali_data_show/store) and does not touch it.
 * It is also not registered as a device_attribute here: this slice hands
 * over only a typed helper for a later bind/integration step.
 *
 * The shared result storage is the already-linked GLOBAL
 *
 *     int mz_ois_cali_exec_result;
 *
 * defined exactly once in 02/src/cold07-reset/mz_ois_reset_kernel.c (the
 * recovered stock .data+0x7f518).  This slice references that same object
 * through mz_ois_reset_kernel.h; it does not define a second copy.
 */
#ifndef _MZ_OIS_CALI_STATUS_READ_H_
#define _MZ_OIS_CALI_STATUS_READ_H_

#include <linux/types.h>

struct cam_ois_ctrl_t;

/* Stock ois_cali_show allocation and read geometry. */
#define MZ_OIS_CALI_STATUS_ALLOC_SIZE	0x201U	/* mov w0, #0x201; vzalloc */
#define MZ_OIS_CALI_STATUS_PART_LEN	0x200U	/* mov w2, #0x200           */
#define MZ_OIS_CALI_STATUS_RESULT_OFFSET 0x2cU	/* ldrb w8, [x20, #0x2c]    */

/*
 * Typed stock show body.
 *
 * o_ctrl is the bound controller; the stock callback resolves the same
 * pointer from dev_get_drvdata(dev) ([dev+0x98]) and rejects NULL/IS_ERR
 * with -EINVAL.  A valid controller triggers one vzalloc(0x201); when the
 * allocation succeeds the calibration payload is read through the dedicated
 * mz_ois_cali_slot_read(buffer, MZ_OIS_CALI_DATA_SIZE) helper.  That helper
 * fixes the payload to data slot 10, matching read_data_form_partition
 * @0x18b040, which adds 0xa to the camera index before sd_partition_rw().
 * The generic meizu_cam_partition_read(0, ...) takes a raw slot and would
 * read the camera metadata slot, so it must not be called here.  The u8 at
 * buffer offset 0x2c is published to the shared GLOBAL result, the buffer
 * is vfree()d, and the current result is formatted into buf as "%d\n".
 *
 * A failed allocation is non-fatal: the previous shared result is kept and
 * emitted.  The partition-read return code is intentionally not tested,
 * matching the stock body.  No ois_mutex, no register access and no write
 * path are involved.
 */
ssize_t mz_ois_cali_status_read(struct cam_ois_ctrl_t *o_ctrl, char *buf);

#endif /* _MZ_OIS_CALI_STATUS_READ_H_ */
