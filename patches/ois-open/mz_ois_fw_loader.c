// SPDX-License-Identifier: GPL-2.0-only
/*
 * Open-source DW9784 OIS firmware loader.
 *
 * Replaces the generated `dw9784_fw.inc` include: the 20,992-byte factory
 * image is requested through the standard kernel firmware class instead of
 * being linked into the module.  No local filesystem path, no generated
 * include and no binary array live here.
 *
 * The caller is expected to hold whatever serialisation it needs for its own
 * controller, and to run mz_ois_fw_load() only from a sleepable context:
 * request_firmware() may sleep and read from the filesystem.
 *
 * See mz_ois_fw_loader.h for the frozen image and error contract.
 */

#include <linux/device.h>
#include <linux/errno.h>
#include <linux/firmware.h>
#include <linux/types.h>

#include "mz_ois_fw_loader.h"

#define MZ_OIS_FW_TOTAL_WORDS	(MZ_OIS_FW_TOTAL_BYTES / 2u)
#define MZ_OIS_FW_MAIN_WORDS	(MZ_OIS_FW_MAIN_BYTES / 2u)

static void mz_ois_fw_set_why(const char **why, const char *text)
{
	if (why)
		*why = text;
}

int mz_ois_fw_word_map(size_t index, size_t *offset, bool *secondary)
{
	if (!offset || !secondary)
		return -EINVAL;

	if (index >= MZ_OIS_FW_TOTAL_WORDS)
		return -ERANGE;

	*offset = index * 2u;
	*secondary = (index >= MZ_OIS_FW_MAIN_WORDS);
	return 0;
}

int mz_ois_fw_validate(const u8 *data, size_t len, const char **why)
{
	size_t offset;
	bool secondary;
	u16 version;
	int rc;

	if (len != MZ_OIS_FW_TOTAL_BYTES) {
		mz_ois_fw_set_why(why, "length != 20992");
		return -EBADMSG;
	}

	if (!data) {
		mz_ois_fw_set_why(why, "NULL image");
		return -EINVAL;
	}

	/* First word belongs to the main segment at offset zero. */
	rc = mz_ois_fw_word_map(0u, &offset, &secondary);
	if (rc || offset != 0u || secondary) {
		mz_ois_fw_set_why(why, "main segment start");
		return -EBADMSG;
	}

	/* Last main word ends exactly on the segment boundary. */
	rc = mz_ois_fw_word_map(MZ_OIS_FW_MAIN_WORDS - 1u, &offset, &secondary);
	if (rc || offset != MZ_OIS_FW_MAIN_BYTES - 2u || secondary) {
		mz_ois_fw_set_why(why, "main segment end");
		return -EBADMSG;
	}

	/* First secondary word starts exactly at byte 20480. */
	rc = mz_ois_fw_word_map(MZ_OIS_FW_MAIN_WORDS, &offset, &secondary);
	if (rc || offset != MZ_OIS_FW_MAIN_BYTES || !secondary) {
		mz_ois_fw_set_why(why, "secondary segment start");
		return -EBADMSG;
	}

	/* Last word ends exactly at the end of the image. */
	rc = mz_ois_fw_word_map(MZ_OIS_FW_TOTAL_WORDS - 1u, &offset, &secondary);
	if (rc || offset != MZ_OIS_FW_TOTAL_BYTES - 2u || !secondary) {
		mz_ois_fw_set_why(why, "secondary segment end");
		return -EBADMSG;
	}

	/* The stock transfer reads the key as two little-endian bytes. */
	version = (u16)data[MZ_OIS_FW_VERSION_OFFSET] |
		  (u16)((u16)data[MZ_OIS_FW_VERSION_OFFSET + 1u] << 8);
	if (version != MZ_OIS_FW_VERSION_KEY) {
		mz_ois_fw_set_why(why, "version key != 0x0402");
		return -EBADMSG;
	}

	mz_ois_fw_set_why(why, "ok");
	return 0;
}

int mz_ois_fw_load(struct device *dev, struct mz_ois_fw_blob *out,
		   const char **why)
{
	const struct firmware *fw = NULL;
	int rc;

	if (!out) {
		mz_ois_fw_set_why(why, "NULL output");
		return -EINVAL;
	}

	out->data = NULL;
	out->len = 0;
	out->fw = NULL;

	if (!dev) {
		mz_ois_fw_set_why(why, "NULL device");
		return -EINVAL;
	}

	rc = request_firmware(&fw, MZ_OIS_FW_NAME, dev);
	if (rc) {
		if (rc == -ENOENT) {
			mz_ois_fw_set_why(why, "firmware absent");
			return -ENOENT;
		}
		mz_ois_fw_set_why(why, "request_firmware failed");
		return -EIO;
	}

	if (!fw) {
		mz_ois_fw_set_why(why, "empty firmware handle");
		return -EIO;
	}

	rc = mz_ois_fw_validate(fw->data, fw->size, why);
	if (rc) {
		release_firmware(fw);
		return rc;
	}

	out->data = fw->data;
	out->len = fw->size;
	out->fw = fw;
	return 0;
}

void mz_ois_fw_release(struct mz_ois_fw_blob *blob)
{
	if (!blob)
		return;

	if (blob->fw)
		release_firmware(blob->fw);

	blob->data = NULL;
	blob->len = 0;
	blob->fw = NULL;
}
