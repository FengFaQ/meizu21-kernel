// SPDX-License-Identifier: GPL-2.0-only
/*
 * Open-source DW9784 OIS firmware-upgrade CCI backend.
 *
 * Every register, width, delay and error path below is transcribed from the
 * stock Flyme 12.6.0 camera.ko.  Addresses in comments are stock .text
 * offsets; the full instruction-level mapping is in
 * dw9784-program-disasm-evidence.md.
 *
 * Stock call chain that this file reproduces:
 *
 *   meizu_fw_upgrade_show            @0x163288
 *     -> dw9784_download_open_camera @0x165ccc
 *          -> dw9784_whoami_chk / chip id / checksum / fw version decisions
 *          -> dw9784_download_fw     @0x164bf0
 *               -> dw9784_flash_acess      @0x163bc4
 *               -> dw9784_fw_eflash_erase  @0x164528
 *               -> 10,240 x camera_i2c_write_bytes(0x8000+i, word)
 *               -> dw9784_pid_erase        @0x164a84
 *               ->   256 x camera_i2c_write_bytes(0x8000+i, word)
 *               -> dw9784_ois_reset        @0x163f18
 *               -> dw9784_checksum_fw_chk  @0x16421c
 *          -> failure: dw9784_shutdown_mode @0x163a1c (0xd000=0)
 *
 * The stock helpers operate on a single WORD register with WORD data:
 * camera_i2c_write_bytes() builds a one-entry struct
 * cam_sensor_i2c_reg_setting with size=1, addr_type=WORD, data_type=WORD
 * (@0x163aac-0x163b24); camera_io_dev_read() is always called with
 * addr_type=WORD, data_type=WORD and is_probing set for the download
 * handshakes.
 *
 * This translation unit adds no policy, no force path and no embedded
 * firmware.  The image always comes from mz_ois_fw_loader (request_firmware).
 */
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/slab.h>
#include <linux/types.h>

#include "cam_ois_dev.h"
#include "cam_sensor_io.h"

#include "mz_ois_fw_loader.h"

#include "mz_dw9784_upgrade_exec.h"
#include "mz_dw9784_cci_ops.h"

/* ------------------------------------------------------------------ regs */

#define MZ_DW9784_REG_D001	0xd001u	/* download enable / reset bit */
#define MZ_DW9784_REG_D002	0xd002u	/* local reset trigger */
#define MZ_DW9784_REG_D000	0xd000u	/* shutdown / restore */
#define MZ_DW9784_REG_DE01	0xde01u	/* download handshake */
#define MZ_DW9784_REG_DE03	0xde03u	/* erase sector select */
#define MZ_DW9784_REG_DE04	0xde04u	/* erase command */
#define MZ_DW9784_REG_FAFA	0xfafau	/* flash access key lo */
#define MZ_DW9784_REG_F053	0xf053u	/* flash access key hi */
#define MZ_DW9784_REG_FD00	0xfd00u	/* flash mode entry */
#define MZ_DW9784_REG_EBF1	0xebf1u	/* reset commit */
#define MZ_DW9784_REG_CHK_LO	0x700cu	/* checksum status low */
#define MZ_DW9784_REG_CHK_HI	0x700du	/* checksum status high */

#define MZ_DW9784_FLASH_ACCESS_LO_VALUE	0x98acu
#define MZ_DW9784_FLASH_ACCESS_HI_VALUE	0x70bdu
#define MZ_DW9784_FLASH_MODE_VALUE	0x5252u
#define MZ_DW9784_HANDSHAKE_READY	0x1000u
#define MZ_DW9784_RESET_COMMIT_VALUE	0x56fau
#define MZ_DW9784_ERASE_CMD		0x0002u
#define MZ_DW9784_PID_ERASE_CMD		0x0008u

/* Word data port: stock writes fw word i to 0x8000 + i. */
#define MZ_DW9784_DATA_PORT_BASE	0x8000u

/* Stock fixed delays: __const_udelay(0x00418958) == 1000 us and
 * __const_udelay(0x01062560) == 4000 us (multiplier 4295 on arm64).
 */
#define MZ_DW9784_DELAY_US		1000u
#define MZ_DW9784_RESET_DELAY_US	4000u
#define MZ_DW9784_RESET_SETTLE_STEPS	25u
#define MZ_DW9784_ERASE_SETTLE_STEPS	10u
#define MZ_DW9784_HANDSHAKE_RETRIES	2u

/* Erase sectors used by dw9784_fw_eflash_erase: 0x00, 0x08, 0x10, 0x18,
 * 0x20, each followed by 0xde04 = 2 and 10 x 1000 us.
 */
static const u16 mz_dw9784_eflash_sectors[] = {
	0x0000u, 0x0008u, 0x0010u, 0x0018u, 0x0020u,
};

/* --------------------------------------------------------------- helpers */

static int mz_dw9784_cci_write(struct cam_ois_ctrl_t *ctrl, u16 reg,
			       u16 value)
{
	struct cam_sensor_i2c_reg_array regs = {
		.reg_addr = reg,
		.reg_data = value,
		.delay = 0,
		.data_mask = 0,
	};
	struct cam_sensor_i2c_reg_setting setting = {
		.reg_setting = &regs,
		.size = 1,
		.addr_type = CAMERA_SENSOR_I2C_TYPE_WORD,
		.data_type = CAMERA_SENSOR_I2C_TYPE_WORD,
		.delay = 0,
		.read_buff = NULL,
		.read_buff_len = 0,
	};
	int rc;

	rc = camera_io_dev_write(&ctrl->io_master_info, &setting);
	if (rc < 0)
		return rc;
	return rc ? -EIO : 0;
}

static int mz_dw9784_cci_read(struct cam_ois_ctrl_t *ctrl, u16 reg,
			      u32 *value, bool probing)
{
	u32 v = 0;
	int rc;

	rc = camera_io_dev_read(&ctrl->io_master_info, reg, &v,
				CAMERA_SENSOR_I2C_TYPE_WORD,
				CAMERA_SENSOR_I2C_TYPE_WORD, probing);
	if (rc < 0)
		return rc;
	if (rc > 0)
		return -EIO;

	*value = v;
	return 0;
}

/* dw9784_flash_acess @0x163bc4: 0xfafa=0x98ac, 1000 us, 0xf053=0x70bd,
 * 1000 us.  The stock helper is void and does not branch on error; this
 * version still performs both writes and returns the first failure so the
 * fail-closed layer above can report it.
 */
static int mz_dw9784_cci_flash_access(struct cam_ois_ctrl_t *ctrl)
{
	int first;
	int rc;

	first = mz_dw9784_cci_write(ctrl, MZ_DW9784_REG_FAFA,
				    MZ_DW9784_FLASH_ACCESS_LO_VALUE);
	udelay(MZ_DW9784_DELAY_US);

	rc = mz_dw9784_cci_write(ctrl, MZ_DW9784_REG_F053,
				 MZ_DW9784_FLASH_ACCESS_HI_VALUE);
	udelay(MZ_DW9784_DELAY_US);

	return first ? first : rc;
}

/* One erase sector: 0xde03=sector, 1000 us, 0xde04=2, 10 x 1000 us. */
static int mz_dw9784_cci_erase_sector(struct cam_ois_ctrl_t *ctrl,
				      u16 sector, u16 command)
{
	unsigned int i;
	int rc;

	rc = mz_dw9784_cci_write(ctrl, MZ_DW9784_REG_DE03, sector);
	if (rc)
		return rc;
	udelay(MZ_DW9784_DELAY_US);

	rc = mz_dw9784_cci_write(ctrl, MZ_DW9784_REG_DE04, command);
	if (rc)
		return rc;
	for (i = 0; i < MZ_DW9784_ERASE_SETTLE_STEPS; i++)
		udelay(MZ_DW9784_DELAY_US);

	return 0;
}

/* dw9784_fw_eflash_erase @0x164528: five sectors 0x00/0x08/0x10/0x18/0x20,
 * every one with 0xde04 = 2 and a 10,000 us settle. */
static int mz_dw9784_cci_eflash_erase(struct cam_ois_ctrl_t *ctrl)
{
	unsigned int i;
	int rc;

	for (i = 0; i < ARRAY_SIZE(mz_dw9784_eflash_sectors); i++) {
		rc = mz_dw9784_cci_erase_sector(
			ctrl, mz_dw9784_eflash_sectors[i],
			MZ_DW9784_ERASE_CMD);
		if (rc)
			return rc;
	}

	return 0;
}

/* dw9784_pid_erase @0x164a84: 0xde03 = 0, 1000 us, 0xde04 = 8,
 * 10 x 1000 us. */
static int mz_dw9784_cci_pid_erase(struct cam_ois_ctrl_t *ctrl)
{
	return mz_dw9784_cci_erase_sector(ctrl, 0x0000u,
					  MZ_DW9784_PID_ERASE_CMD);
}

/* Read @reg until it equals @expected, re-issuing @retry_reg=@retry_value
 * once.  dw9784_download_fw @0x164f5c-0x1650dc: first check, on mismatch
 * re-write 0xde01=0x1000, wait 1000 us, check again, then fail (stock 6).
 */
static int mz_dw9784_cci_wait_value(struct cam_ois_ctrl_t *ctrl, u16 reg,
				    u32 expected, u16 retry_reg,
				    u16 retry_value)
{
	unsigned int attempt;
	u32 value = 0;
	int rc;

	for (attempt = 0; attempt < MZ_DW9784_HANDSHAKE_RETRIES; attempt++) {
		rc = mz_dw9784_cci_read(ctrl, reg, &value, true);
		if (rc)
			return rc;
		if (value == expected)
			return 0;

		/* Only the stock retry step re-writes the handshake. */
		if (attempt + 1u >= MZ_DW9784_HANDSHAKE_RETRIES)
			break;

		rc = mz_dw9784_cci_write(ctrl, retry_reg, retry_value);
		if (rc)
			return rc;
		udelay(MZ_DW9784_DELAY_US);
		value = 0;
	}

	return -ETIMEDOUT;
}

/* Write the whole image: main segment [0,20480) then secondary
 * [20480,20992), each word little-endian to 0x8000 + word index. */
static int mz_dw9784_cci_write_words(struct cam_ois_ctrl_t *ctrl,
				     const u8 *image, size_t byte_offset,
				     size_t bytes)
{
	size_t i;
	int rc;

	for (i = 0; i < bytes / 2u; i++) {
		size_t off = byte_offset + i * 2u;
		u16 word = (u16)image[off] | ((u16)image[off + 1u] << 8);

		rc = mz_dw9784_cci_write(ctrl,
					 (u16)(MZ_DW9784_DATA_PORT_BASE + i),
					 word);
		if (rc)
			return rc;
	}

	return 0;
}

/* ------------------------------------------------------------ callbacks */

/*
 * prepare: dw9784_download_fw prologue @0x164c38-0x164e5c.
 *
 *   camera_i2c_write_bytes(0xd001, 0)
 *   dw9784_flash_acess()
 *   camera_i2c_write_bytes(0xde01, 0)
 *   1000 us
 *   camera_io_dev_read(0xde01, WORD/WORD, probing=1) must be 0;
 *   on a non-zero value the stock body re-writes 0xde01=0, waits 1000 us
 *   and reads once more, then fails with stock code 6.
 */
static int mz_dw9784_cci_prepare(void *context)
{
	struct cam_ois_ctrl_t *ctrl = context;
	int rc;

	if (!ctrl)
		return -EINVAL;

	rc = mz_dw9784_cci_write(ctrl, MZ_DW9784_REG_D001, 0);
	if (rc)
		return rc;

	rc = mz_dw9784_cci_flash_access(ctrl);
	if (rc)
		return rc;

	rc = mz_dw9784_cci_write(ctrl, MZ_DW9784_REG_DE01, 0);
	if (rc)
		return rc;
	udelay(MZ_DW9784_DELAY_US);

	return mz_dw9784_cci_wait_value(ctrl, MZ_DW9784_REG_DE01, 0,
					MZ_DW9784_REG_DE01, 0);
}

/*
 * program: dw9784_download_fw body @0x164e60-0x165214.
 *
 *   0xfd00 = 0x5252, 1000 us
 *   dw9784_fw_eflash_erase()
 *   10,240 words: image[0..20480) -> 0x8000 + word
 *   0xde01 = 0x1000, 1000 us, wait for 0x1000 (one retry)
 *   dw9784_pid_erase()
 *     256 words: image[20480..20992) -> 0x8000 + word
 */
static int mz_dw9784_cci_program(void *context, const u8 *image,
				 size_t length)
{
	struct cam_ois_ctrl_t *ctrl = context;
	int rc;

	if (!ctrl || !image)
		return -EINVAL;
	if (length != MZ_OIS_FW_TOTAL_BYTES)
		return -EBADMSG;

	/* Refuse to program an image that does not match the frozen contract. */
	rc = mz_ois_fw_validate(image, length, NULL);
	if (rc)
		return rc;

	rc = mz_dw9784_cci_write(ctrl, MZ_DW9784_REG_FD00,
				 MZ_DW9784_FLASH_MODE_VALUE);
	if (rc)
		return rc;
	udelay(MZ_DW9784_DELAY_US);

	rc = mz_dw9784_cci_eflash_erase(ctrl);
	if (rc)
		return rc;

	rc = mz_dw9784_cci_write_words(ctrl, image, 0,
				       MZ_OIS_FW_MAIN_BYTES);
	if (rc)
		return rc;

	rc = mz_dw9784_cci_write(ctrl, MZ_DW9784_REG_DE01,
				 MZ_DW9784_HANDSHAKE_READY);
	if (rc)
		return rc;
	udelay(MZ_DW9784_DELAY_US);

	rc = mz_dw9784_cci_wait_value(ctrl, MZ_DW9784_REG_DE01,
				      MZ_DW9784_HANDSHAKE_READY,
				      MZ_DW9784_REG_DE01,
				      MZ_DW9784_HANDSHAKE_READY);
	if (rc)
		return rc;

	rc = mz_dw9784_cci_pid_erase(ctrl);
	if (rc)
		return rc;

	return mz_dw9784_cci_write_words(ctrl, image, MZ_OIS_FW_MAIN_BYTES,
					 MZ_OIS_FW_SECONDARY_BYTES);
}

/* dw9784_ois_reset @0x163f18 (the LOCAL post-write reset): 0xd002=1,
 * 4000 us, 0xd001=1, 25 x 1000 us, 0xebf1=0x56fa.  Stock finishes the
 * fixed sequence even after a write error; keep the first error. */
static int mz_dw9784_cci_reset(struct cam_ois_ctrl_t *ctrl)
{
	unsigned int i;
	int first;
	int rc;

	first = mz_dw9784_cci_write(ctrl, MZ_DW9784_REG_D002, 1);
	udelay(MZ_DW9784_RESET_DELAY_US);

	rc = mz_dw9784_cci_write(ctrl, MZ_DW9784_REG_D001, 1);
	if (rc && !first)
		first = rc;
	for (i = 0; i < MZ_DW9784_RESET_SETTLE_STEPS; i++)
		udelay(MZ_DW9784_DELAY_US);

	rc = mz_dw9784_cci_write(ctrl, MZ_DW9784_REG_EBF1,
				 MZ_DW9784_RESET_COMMIT_VALUE);
	if (rc && !first)
		first = rc;

	return first;
}

/* verify: dw9784_ois_reset @0x163f18 then dw9784_checksum_fw_chk @0x16421c.
 * The checksum check always reads both 0x700c and 0x700d (WORD/WORD,
 * probing=1) and returns -EBADMSG when bit 0 of the 0x700d low byte is set
 * (stock returns 5).  The reset error is reported only if the checksum is
 * clean, so the observation is never skipped. */
static int mz_dw9784_cci_verify(void *context)
{
	struct cam_ois_ctrl_t *ctrl = context;
	u32 low = 0;
	u32 high = 0;
	int reset_rc;
	int rc;

	if (!ctrl)
		return -EINVAL;

	reset_rc = mz_dw9784_cci_reset(ctrl);

	rc = mz_dw9784_cci_read(ctrl, MZ_DW9784_REG_CHK_LO, &low, true);
	if (rc)
		return rc;
	rc = mz_dw9784_cci_read(ctrl, MZ_DW9784_REG_CHK_HI, &high, true);
	if (rc)
		return rc;

	if (high & 1u)
		return -EBADMSG;

	return reset_rc;
}

/* restore: dw9784_shutdown_mode @0x163a1c / the failure tail of
 * dw9784_download_open_camera @0x166004: 0xd000=0 then 1000 us. */
static int mz_dw9784_cci_restore(void *context)
{
	struct cam_ois_ctrl_t *ctrl = context;
	int rc;

	if (!ctrl)
		return -EINVAL;

	rc = mz_dw9784_cci_write(ctrl, MZ_DW9784_REG_D000, 0);
	udelay(MZ_DW9784_DELAY_US);
	return rc;
}

/* recover_failed_attempt: the stock recovery action after a failed download
 * is the ordinary LOCAL reset (the same leaf @0x163f18 that the post-write
 * verify runs).  Errors are deliberately ignored: the caller still reports
 * the original program/verify errno and then runs restore(). */
static void mz_dw9784_cci_recover(void *context, int status)
{
	(void)status;

	if (!context)
		return;

	(void)mz_dw9784_cci_reset(context);
}

const struct mz_dw9784_upgrade_ops mz_dw9784_cci_ops = {
	.prepare = mz_dw9784_cci_prepare,
	.program = mz_dw9784_cci_program,
	.verify = mz_dw9784_cci_verify,
	.restore = mz_dw9784_cci_restore,
	.recover_failed_attempt = mz_dw9784_cci_recover,
};

/* ------------------------------------------------------------- loader */

int mz_dw9784_cci_load_firmware(struct cam_ois_ctrl_t *ctrl, u8 **image,
				size_t *length)
{
	struct mz_ois_fw_blob blob;
	const char *why = NULL;
	u8 *copy;
	int rc;

	if (!ctrl || !image || !length)
		return -EINVAL;

	*image = NULL;
	*length = 0;

	if (!ctrl->pdev)
		return -EINVAL;

	rc = mz_ois_fw_load(&ctrl->pdev->dev, &blob, &why);
	if (rc)
		return rc;

	copy = kmemdup(blob.data, blob.len, GFP_KERNEL);
	mz_ois_fw_release(&blob);
	if (!copy)
		return -ENOMEM;

	/* Stock stage: the normal (non-forced) path clears the module-state
	 * word at image byte 0x4ffe before programming. */
	copy[MZ_DW9784_CCI_OPS_FW_MODULE_STATE_OFFSET] = 0;
	copy[MZ_DW9784_CCI_OPS_FW_MODULE_STATE_OFFSET + 1u] = 0;

	*image = copy;
	*length = MZ_OIS_FW_TOTAL_BYTES;
	return 0;
}
