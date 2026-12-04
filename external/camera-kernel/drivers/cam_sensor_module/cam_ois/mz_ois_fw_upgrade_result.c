// SPDX-License-Identifier: GPL-2.0-only
/*
 * I54-06: DW9784 OIS fw_upgrade result formatter (show-side only).
 *
 * Recovered from camera.ko:
 *   meizu_fw_upgrade_show @ .text+0x163288 (164 bytes)
 *     - calls dw9784_download_open_camera();
 *     - cbz w0 -> success branch, non-zero -> failure branch;
 *     - success copies 18 bytes from .rodata.str1.1+0x390ec and sets the
 *       return length to 0x12;
 *     - failure copies 118 bytes from .rodata.str1.1+0x4cd16 and sets the
 *       return length to 0x76.
 *   meizu_fw_upgrade_store @ .text+0x163330 (8 bytes)
 *     - `mov x0, xzr; ret`, i.e. a no-op that always returns 0.
 *
 * The two literals below are byte-for-byte the stock .rodata contents,
 * including the OEM spelling "succese".  Only the message choice is
 * reproduced: no download call, no I2C, no chip access, no firmware read.
 *
 * The store() no-op is not wrapped here.  Its future ownership belongs to
 * whoever registers the attribute; this leaf must not fabricate a write
 * path, fake success, or register a node.
 */
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/sysfs.h>
#include <linux/types.h>

#include "mz_ois_fw_upgrade_result.h"

/* .rodata.str1.1+0x390ec: "download succese \n" (18 bytes, NUL excluded). */
static const char mz_ois_fw_upgrade_ok_msg[] = "download succese \n";

/*
 * .rodata.str1.1+0x4cd16: 118 bytes, NUL excluded.  The line breaks below
 * are C literal concatenation only; they do not add separators.
 */
static const char mz_ois_fw_upgrade_fail_msg[] =
	"download fail,Please try again. If multiple attempts have not been successful, "
	"please contact the camera bsp engineer\n";

/*
 * Compile-time proof that the literals match the stock byte counts.
 * A mismatch yields a negative array size and fails the build.
 */
typedef char mz_ois_fw_upgrade_ok_len_check[
	(sizeof(mz_ois_fw_upgrade_ok_msg) - 1u == MZ_OIS_FW_UPGRADE_OK_LEN) ? 1 : -1];
typedef char mz_ois_fw_upgrade_fail_len_check[
	(sizeof(mz_ois_fw_upgrade_fail_msg) - 1u == MZ_OIS_FW_UPGRADE_FAIL_LEN) ? 1 : -1];

ssize_t mz_ois_fw_upgrade_emit(int status, char *buf)
{
	if (!buf)
		return -EINVAL;

	/*
	 * Stock show() branches on the open-camera result: zero is success,
	 * every non-zero value is failure.  sysfs_emit() supplies the real
	 * kernel formatting and truncation semantics.
	 */
	if (status != 0)
		return sysfs_emit(buf, "%s", mz_ois_fw_upgrade_fail_msg);

	return sysfs_emit(buf, "%s", mz_ois_fw_upgrade_ok_msg);
}
