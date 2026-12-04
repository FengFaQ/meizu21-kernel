/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * I54-07 kernel-side closure of the stock "ois_reset" sysfs attribute.
 *
 * This header is the small adaptation slice for the recovered
 * meizu_ois_reset_show/store pair (stock .text+0x16333c / .text+0x1633ac).
 * It does not describe the DW9784 reset sequence itself: the reset is the
 * already recovered GLOBAL dw9784_ois_reset contract exposed by
 *   ../../02/src/cold07/mz_ois_kernel_control.c
 * as mz_ois_kernel_global_reset().
 *
 * The two registration helpers are meant to be called from the same real
 * cam_ois_component_bind()/unbind() injection points that already call
 * mz_ois_kernel_connect_bind()/mz_ois_kernel_connect_unbind().  They keep
 * their own creation record, so unbind removes only a file this slice
 * created.  No EXPORT_SYMBOL: every symbol stays inside camera.ko.
 */
#ifndef _MZ_OIS_RESET_KERNEL_H_
#define _MZ_OIS_RESET_KERNEL_H_

#include <linux/types.h>

struct device;

/*
 * Model of the stock GLOBAL int cali_exec_result (.data+0x7f518, initial
 * 0xffffffff).  Production tree has no recovered shared object, so this is
 * the one module-visible signed status for the ois_reset attribute:
 *   -1 : state check failed (stock store writes -1)
 *    0 : last accepted reset completed (stock store writes 0)
 *   other : preserved across unrelated attribute accesses
 * "Visible" means readable by the show callback and by other code in this
 * build; it is not the vendor symbol and is not shared with the
 * not-yet-restored gyro/offset calibration paths.
 */
extern int mz_ois_cali_exec_result;

/* Create/remove the "ois_reset" (mode 0664) file on this device. */
int mz_ois_reset_attr_create(struct device *dev);
void mz_ois_reset_attr_remove(struct device *dev);

#endif /* _MZ_OIS_RESET_KERNEL_H_ */
