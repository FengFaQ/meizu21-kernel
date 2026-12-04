/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * I54-06: DW9784 OIS fw_upgrade result formatter (show-side only).
 *
 * The stock camera.ko attribute is:
 *   meizu_fw_upgrade_show  @ .text+0x163288, size 164
 *   meizu_fw_upgrade_store @ .text+0x163330, size 8
 *
 * show() forwards the return value of dw9784_download_open_camera() to the
 * message choice: 0 selects the 18-byte success text, non-zero selects the
 * 118-byte failure text.  This leaf reproduces only that decision and the
 * two constant byte strings; it never calls the download/upgrade path.
 *
 * The stock store() is a bare `mov x0, xzr; ret` (unconditional rc 0) and
 * consumes nothing.  There is deliberately no store entry point here: the
 * ownership of a future write-side belongs to whoever registers the
 * attribute, not to this leaf.
 *
 * The symbol stays inside camera.ko (no EXPORT_SYMBOL).
 */
#ifndef _MZ_OIS_FW_UPGRADE_RESULT_H_
#define _MZ_OIS_FW_UPGRADE_RESULT_H_

#include <linux/types.h>

/* Exact OEM byte lengths, excluding the trailing NUL. */
#define MZ_OIS_FW_UPGRADE_OK_LEN	18u
#define MZ_OIS_FW_UPGRADE_FAIL_LEN	118u

/*
 * Format the stock fw_upgrade show() result into @buf.
 *
 * @status: value the caller obtained from the stock open-camera/upgrade probe.
 *          Zero selects "download succese \n"; any non-zero value selects the
 *          "download fail,...\n" text.  This function does not produce the
 *          status and never invokes any upgrade routine.
 * @buf:    kernel sysfs show buffer.
 *
 * Returns the byte count written by sysfs_emit(), or -EINVAL for a NULL
 * buffer.  No hardware access, no registration and no locking is performed.
 */
ssize_t mz_ois_fw_upgrade_emit(int status, char *buf);

#endif /* _MZ_OIS_FW_UPGRADE_RESULT_H_ */
