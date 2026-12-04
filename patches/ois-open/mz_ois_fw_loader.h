/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Open-source DW9784 OIS firmware loader.
 *
 * This is the drop-in replacement for the generated `dw9784_fw.inc` include.
 * Instead of compiling the 20,992-byte factory image into camera.ko, the
 * driver asks the standard kernel firmware class for "dw9784_ois.bin" at use
 * time.  The repository therefore carries only this loader; the firmware
 * blob is OEM copyrighted data and is installed by the user (see the
 * integration notes shipped next to this file).
 *
 * Image contract (frozen from the stock normal-transfer path):
 *
 *   total       20,992 bytes
 *   main        byte range [0, 20480)       10,240 little-endian u16 words
 *   secondary   byte range [20480, 20992)      256 little-endian u16 words
 *   version     u16 little-endian at byte 20,986, must equal 0x0402
 *
 * Error contract:
 *
 *   -EINVAL   NULL dev / NULL out / NULL image passed to validate()
 *   -ENOENT   firmware class has no "dw9784_ois.bin" (fail closed)
 *   -EIO      request_firmware() failed for any other reason
 *   -EBADMSG  wrong length, wrong segment geometry, or wrong version key
 *    0        success; out->data/len/fw are valid until release
 */
#ifndef _MZ_OIS_FW_LOADER_H_
#define _MZ_OIS_FW_LOADER_H_

#include <linux/types.h>

struct device;
struct firmware;

#define MZ_OIS_FW_NAME			"dw9784_ois.bin"

#define MZ_OIS_FW_TOTAL_BYTES		20992u
#define MZ_OIS_FW_MAIN_BYTES		20480u
#define MZ_OIS_FW_SECONDARY_BYTES	512u

#define MZ_OIS_FW_VERSION_OFFSET	20986u
#define MZ_OIS_FW_VERSION_KEY		0x0402u

#if (MZ_OIS_FW_MAIN_BYTES + MZ_OIS_FW_SECONDARY_BYTES) != MZ_OIS_FW_TOTAL_BYTES
#error "DW9784 firmware segment constants do not add up"
#endif
#if MZ_OIS_FW_VERSION_OFFSET < MZ_OIS_FW_MAIN_BYTES
#error "DW9784 version key must live in the secondary segment"
#endif
#if (MZ_OIS_FW_VERSION_OFFSET + 2u) > MZ_OIS_FW_TOTAL_BYTES
#error "DW9784 version key runs past the image"
#endif

/*
 * A loaded firmware image.  @fw is non-NULL only for the request_firmware()
 * path and is the handle handed back to release_firmware().  @data points
 * into @fw, so it must not outlive release.
 */
struct mz_ois_fw_blob {
	const u8 *data;
	size_t len;
	const struct firmware *fw;
};

/*
 * Map one little-endian u16 word index to its byte offset inside the image
 * and to the segment selector.  Pure arithmetic; no I/O, no allocation.
 *
 * Returns 0, -EINVAL for a NULL output pointer, or -ERANGE when @index is
 * past the last word (index >= 10,496).
 */
int mz_ois_fw_word_map(size_t index, size_t *offset, bool *secondary);

/*
 * Validate an already-loaded image against the frozen contract.
 *
 * Checks, in this order: exact length, the [0,20480)+[20480,20992) segment
 * boundary seen through mz_ois_fw_word_map(), and the 0x0402 version key.
 * Never modifies @data.  On failure @why, when non-NULL, names the check
 * that rejected the image.
 *
 * Returns 0, -EBADMSG for a structurally invalid image, or -EINVAL when
 * @data is NULL after the length check has already passed.
 */
int mz_ois_fw_validate(const u8 *data, size_t len, const char **why);

/*
 * Request, validate and publish "dw9784_ois.bin".
 *
 * On success @out holds the blob and the caller must eventually call
 * mz_ois_fw_release().  On any error @out is left zeroed; a failed
 * validation releases the kernel handle before returning.
 *
 * Returns 0, -EINVAL, -ENOENT, -EIO or -EBADMSG as described above.
 */
int mz_ois_fw_load(struct device *dev, struct mz_ois_fw_blob *out,
		   const char **why);

/*
 * Release a blob obtained from mz_ois_fw_load() and zero the structure.
 * Safe on NULL and safe to call twice.
 */
void mz_ois_fw_release(struct mz_ois_fw_blob *blob);

#endif /* _MZ_OIS_FW_LOADER_H_ */
