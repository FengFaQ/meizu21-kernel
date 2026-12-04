/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * I54-06: kernel-side interface for the stock "ois_angle" sysfs node.
 *
 * Stock provenance (read-only camera.ko bf00cb6a..., see
 * out/cold03/ois-adj-angle-facts.tsv):
 *   meizu_ois_device_attrs entry @ .data+0x7f950:
 *     name "ois_angle" (.rodata.str1.1+0x68229), mode 0x1b4 (0664)
 *     show 0x162e90, size 0x18 (24 B)
 *     store 0x162eac, size 0x3d8 (984 B)
 *
 * The node only touches five fixed OIS registers.  There is no generic
 * register interface here: the addresses are compiled into the TU.
 *
 * These callbacks sit directly behind the stock device_attribute and take
 * the controller explicitly, so no drvdata lookup is repeated in this layer.
 *
 * No EXPORT_SYMBOL; these symbols stay inside camera.ko.
 */
#ifndef _MZ_OIS_ANGLE_H_
#define _MZ_OIS_ANGLE_H_

#include <linux/types.h>

struct cam_ois_ctrl_t;

/*
 * Stock show: copy the 15-byte literal "adj_angle 0~2 \n" and return 15.
 * No device, no I/O.
 */
ssize_t mz_ois_angle_show(char *buf);

/*
 * Stock store: parse "%d\n" into a zero-initialised int, reject
 * (unsigned)angle >= 20 with -EINVAL, read the three fixed registers
 * 0x8438/0x8447/0x8477 (WORD/WORD), build the two scaled WORD values, and
 * write 0x8438/0x84b8 and 0x8447/0x84c7 from one 16-byte kzalloc'd
 * descriptor.  A negative write result is logged and the remaining writes
 * still run.  The callback returns count after freeing the descriptor.
 */
ssize_t mz_ois_angle_store(struct cam_ois_ctrl_t *ctrl, const char *buf,
			   size_t count);

#endif /* _MZ_OIS_ANGLE_H_ */
