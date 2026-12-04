/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Pure formatter for the stock `reg_data` sysfs show output.
 *
 * Stock provenance (read-only camera.ko bf00cb6a..., 6,201,496 B):
 *   attr entry : meizu_ois_device_attrs[8], .data+0x7f9b0,
 *                name "reg_data", mode 0664, show .text+0x1602a8
 *   show       : 0x1602a8..0x1604d4 (556 B)
 *     +0xe4    sprintf(buf + off,
 *                      "read success. reg_addr:0x%x, data:0x%x, 0x%x \n",
 *                      label, value, second_value)
 *     +0x1b4   sprintf(buf + off, "read fail. reg_addr:0x%x.\n", label)
 *
 * The real show reads a fixed register series through the controller's CCI
 * path and then formats each observation.  This layer only owns the second
 * half: it takes an observation that was already obtained elsewhere and
 * renders it.  It performs no I/O, holds no lock, touches no controller and
 * knows no register address.  There is deliberately no write/command path
 * and no registration hook here.
 *
 * Return contract:
 *   >= 0       number of characters written, excluding the trailing NUL
 *   -EINVAL    buf == NULL, or snprintf() refused the format
 *   -ENOSPC    capacity is too small for the complete line (including NUL)
 *
 * A negative read_result selects the failure text ("read fail. ..."); any
 * non-negative read_result selects the success text.  The failure text uses
 * only label; value and second_value are ignored in that case.
 */
#ifndef _MZ_OIS_REG_DATA_FORMAT_H_
#define _MZ_OIS_REG_DATA_FORMAT_H_

#include <linux/types.h>

/*
 * Render one stock `reg_data` show line.
 *
 * @buf:          destination buffer; must not be NULL
 * @capacity:     total bytes available in @buf, including the trailing NUL
 * @label:        register address/display label already observed
 * @read_result:  result of the observation; negative means read failed
 * @value:        observed value, used by the success text
 * @second_value: second observed value, used by the success text
 *
 * On success the buffer is NUL-terminated and the number of characters
 * written (excluding the NUL) is returned.
 */
int mz_ois_reg_data_format_line(char *buf, size_t capacity,
				unsigned int label, int read_result,
				unsigned int value, unsigned int second_value);

/*
 * One already-observed `reg_data` sample, as consumed by the aggregate report.
 * The fields map directly onto the arguments of mz_ois_reg_data_format_line().
 */
struct mz_ois_reg_data_observation {
	unsigned int label;
	int read_result;
	unsigned int value;
	unsigned int second_value;
};

/*
 * Render a fixed set of stock `reg_data` lines into one buffer.
 *
 * @buf:     destination buffer; must not be NULL
 * @capacity total bytes available in @buf, including the trailing NUL
 * @samples: observed samples; must not be NULL
 * @count:   number of samples; must be exactly 4
 *
 * The lines are rendered in array order by calling mz_ois_reg_data_format_line()
 * with the running offset and the remaining capacity.  A negative read_result
 * selects the failure text for that sample and does not stop the sequence.
 * Any error returned by mz_ois_reg_data_format_line() is returned unchanged.
 *
 * On success the buffer is NUL-terminated after the last line and the total
 * number of characters written (excluding the trailing NUL) is returned.
 */
int mz_ois_reg_data_format_report(char *buf, size_t capacity,
				  const struct mz_ois_reg_data_observation *samples,
				  size_t count);

#endif /* _MZ_OIS_REG_DATA_FORMAT_H_ */
