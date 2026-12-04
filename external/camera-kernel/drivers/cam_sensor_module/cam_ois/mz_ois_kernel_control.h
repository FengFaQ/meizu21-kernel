/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * I54-02 kernel-side OIS connection header.
 *
 * Declares the two hooks that the build-time patch inserts into the real
 * cam_ois platform component bind/unbind.  The controller pointer is the
 * per-device drvdata established by platform_set_drvdata() in
 * cam_ois_component_bind(); the callbacks resolve it again through
 * dev_get_drvdata(dev), exactly like the stock meizu_ois_enable_show/store
 * (stock loads [dev + 0x98]).
 *
 * No EXPORT_SYMBOL: these symbols stay inside camera.ko.
 */
#ifndef _MZ_OIS_KERNEL_CONTROL_H_
#define _MZ_OIS_KERNEL_CONTROL_H_

#include <linux/types.h>

struct device;
struct cam_ois_ctrl_t;

int mz_ois_kernel_connect_bind(struct device *dev,
			       struct cam_ois_ctrl_t *o_ctrl,
			       u32 selector);
void mz_ois_kernel_connect_unbind(struct device *dev);

void mz_ois_kernel_global_on(struct cam_ois_ctrl_t *o_ctrl);
void mz_ois_kernel_global_reset(struct cam_ois_ctrl_t *o_ctrl);
int mz_camera_i2c_write_bytes(struct cam_ois_ctrl_t *o_ctrl,
			      u32 addr_type, u32 data_type,
			      u32 reg_addr, u32 reg_data, u32 size);

#endif /* _MZ_OIS_KERNEL_CONTROL_H_ */
