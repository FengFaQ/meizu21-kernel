/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * I54-06 kernel-side implementation of the stock "ois_angle" sysfs node.
 *
 * Behaviour is taken from the proven facts in
 * out/cold03/ois-adj-angle-facts.tsv (A10-A22), not from a new disassembly:
 *   show:  copy the 15-byte literal "adj_angle 0~2 \n".
 *   store: parse "%d\n" into a zero-initialised int and ignore the sscanf
 *          result; reject (unsigned)angle >= 20 with -EINVAL; read the three
 *          fixed registers 0x8438/0x8447/0x8477 as WORD/WORD (CCI WORD
 *          source is proven zero-extended); allocate one 16-byte descriptor;
 *          write the two derived values to 0x8438/0x84b8 and 0x8447/0x84c7;
 *          log negative write results and keep going; free; return count.
 *
 * The stock break-down (A18-A20):
 *   q     = (uint16_t)(angle * r8477 / 10)
 *   v8438 = q ? min((uint64_t)(r8438 << 14) / q, 0x7fff) : 0
 *   v8447 = (uint16_t)((r8447 * q) >> 14)
 *
 * Only these five fixed addresses exist in this TU.  There is no generic
 * register helper, no calibration trigger and no hardware access beyond the
 * real camera_io_dev_read()/camera_io_dev_write() calls the stock node makes.
 *
 * No EXPORT_SYMBOL; these symbols stay inside camera.ko.
 */
#include <linux/device.h>
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/math64.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/sysfs.h>
#include <linux/types.h>

#include "cam_ois_dev.h"
#include "cam_sensor_io.h"

/* Real camera header: cam_print_log prototype and CAM_PRINT_BOTH/CAM_OIS. */
#include "cam_debug_util.h"
#include "mz_ois_angle.h"

/* Stock fixed registers (A16, A21). */
#define MZ_OIS_ANGLE_REG_8438	0x8438U
#define MZ_OIS_ANGLE_REG_8447	0x8447U
#define MZ_OIS_ANGLE_REG_8477	0x8477U
#define MZ_OIS_ANGLE_REG_84B8	0x84b8U
#define MZ_OIS_ANGLE_REG_84C7	0x84c7U

/* Stock show literal, .rodata.str1.1+0x327c8 (A10). */
#define MZ_OIS_ANGLE_SHOW_TEXT	"adj_angle 0~2 \n"

/* Stock sscanf format, .rodata.str1.1+0x1aa02 (A12). */
#define MZ_OIS_ANGLE_SCAN_FORMAT	"%d\n"

/* Stock exclusive upper bound: 20 accepted values, 0..19 (A15). */
#define MZ_OIS_ANGLE_MAX	20

/* The stock allocates exactly 16 bytes (kmalloc_trace(..., 16), A17). */
_Static_assert(sizeof(struct cam_sensor_i2c_reg_array) == 16,
	       "stock single-register descriptor must stay 16 bytes");

/*
 * The audited stock does not carry a decoded cam_print_log line immediate
 * for the write-failure sites.  Use 0 so the callsite name plus the event
 * text still identify the branch.
 */
#define MZ_OIS_ANGLE_LINE_EVENT	0

ssize_t mz_ois_angle_show(char *buf)
{
	if (!buf)
		return -EINVAL;

	/* sysfs_emit keeps the literal's own trailing newline (A11). */
	return sysfs_emit(buf, MZ_OIS_ANGLE_SHOW_TEXT);
}

ssize_t mz_ois_angle_store(struct cam_ois_ctrl_t *ctrl, const char *buf,
			   size_t count)
{
	struct cam_sensor_i2c_reg_array *reg_array;
	struct cam_sensor_i2c_reg_setting setting;
	u32 r8438 = 0;
	u32 r8447 = 0;
	u32 r8477 = 0;
	u32 v8438;
	u16 v8447;
	u16 q;
	int angle = 0;
	int rc;

	if (!ctrl || !buf)
		return -EINVAL;

	/* A13: zero-initialised target, sscanf result deliberately ignored. */
	(void)sscanf(buf, MZ_OIS_ANGLE_SCAN_FORMAT, &angle);

	/* A15: unsigned compare rejects every negative and 20 and above. */
	if ((unsigned int)angle >= MZ_OIS_ANGLE_MAX)
		return -EINVAL;

	/* A16: fixed read order, u32 output, WORD address, WORD data. */
	rc = camera_io_dev_read(&ctrl->io_master_info, MZ_OIS_ANGLE_REG_8438,
				&r8438, CAMERA_SENSOR_I2C_TYPE_WORD,
				CAMERA_SENSOR_I2C_TYPE_WORD, true);
	if (rc < 0)
		return rc;

	rc = camera_io_dev_read(&ctrl->io_master_info, MZ_OIS_ANGLE_REG_8447,
				&r8447, CAMERA_SENSOR_I2C_TYPE_WORD,
				CAMERA_SENSOR_I2C_TYPE_WORD, true);
	if (rc < 0)
		return rc;

	rc = camera_io_dev_read(&ctrl->io_master_info, MZ_OIS_ANGLE_REG_8477,
				&r8477, CAMERA_SENSOR_I2C_TYPE_WORD,
				CAMERA_SENSOR_I2C_TYPE_WORD, true);
	if (rc < 0)
		return rc;

	/* A18: truncated /10, observable above 0xffff. */
	q = (u16)(((u32)angle * r8477) / 10U);

	/* A19: 64-bit udiv; zero divisor yields 0; result clamps at 0x7fff. */
	if (q)
		v8438 = (u32)min_t(u64,
				   div_u64((u64)r8438 << 14, q), 0x7fff);
	else
		v8438 = 0;

	/* A20: both operands are <= 0xffff, so the 32-bit product fits. */
	v8447 = (u16)((r8447 * (u32)q) >> 14);

	/* A17: one 16-byte descriptor, reused for all four writes. */
	reg_array = kzalloc(sizeof(*reg_array), GFP_KERNEL);
	if (!reg_array)
		return -ENOMEM;

	/* Real descriptor fields: WORD/WORD, one entry, no delay. */
	setting.reg_setting = reg_array;
	setting.size = 1;
	setting.addr_type = CAMERA_SENSOR_I2C_TYPE_WORD;
	setting.data_type = CAMERA_SENSOR_I2C_TYPE_WORD;
	setting.delay = 0;
	setting.read_buff = NULL;
	setting.read_buff_len = 0;

	/* A21: 0x8438 <- v8438. */
	reg_array->reg_addr = MZ_OIS_ANGLE_REG_8438;
	reg_array->reg_data = v8438;
	reg_array->delay = 0;
	reg_array->data_mask = 0;
	rc = camera_io_dev_write(&ctrl->io_master_info, &setting);
	if (rc < 0)
		cam_print_log(CAM_PRINT_BOTH, CAM_OIS, CAM_TYPE_ERR,
			      "mz_ois_angle_store", MZ_OIS_ANGLE_LINE_EVENT,
			      "write reg 0x%x val 0x%x failed %d",
			      MZ_OIS_ANGLE_REG_8438, v8438, rc);

	/* A21: 0x84b8 <- v8438. */
	reg_array->reg_addr = MZ_OIS_ANGLE_REG_84B8;
	reg_array->reg_data = v8438;
	rc = camera_io_dev_write(&ctrl->io_master_info, &setting);
	if (rc < 0)
		cam_print_log(CAM_PRINT_BOTH, CAM_OIS, CAM_TYPE_ERR,
			      "mz_ois_angle_store", MZ_OIS_ANGLE_LINE_EVENT,
			      "write reg 0x%x val 0x%x failed %d",
			      MZ_OIS_ANGLE_REG_84B8, v8438, rc);

	/* A21: 0x8447 <- v8447. */
	reg_array->reg_addr = MZ_OIS_ANGLE_REG_8447;
	reg_array->reg_data = v8447;
	rc = camera_io_dev_write(&ctrl->io_master_info, &setting);
	if (rc < 0)
		cam_print_log(CAM_PRINT_BOTH, CAM_OIS, CAM_TYPE_ERR,
			      "mz_ois_angle_store", MZ_OIS_ANGLE_LINE_EVENT,
			      "write reg 0x%x val 0x%x failed %d",
			      MZ_OIS_ANGLE_REG_8447, v8447, rc);

	/* A21: 0x84c7 <- v8447. */
	reg_array->reg_addr = MZ_OIS_ANGLE_REG_84C7;
	reg_array->reg_data = v8447;
	rc = camera_io_dev_write(&ctrl->io_master_info, &setting);
	if (rc < 0)
		cam_print_log(CAM_PRINT_BOTH, CAM_OIS, CAM_TYPE_ERR,
			      "mz_ois_angle_store", MZ_OIS_ANGLE_LINE_EVENT,
			      "write reg 0x%x val 0x%x failed %d",
			      MZ_OIS_ANGLE_REG_84C7, v8447, rc);

	/* A22: free, then return the incoming count. */
	kfree(reg_array);
	return (ssize_t)count;
}
