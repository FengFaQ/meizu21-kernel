/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * I54-02 build variant of the I54-06 stock "ois_xy" sysfs layer.
 *
 * Sources are 06/src/cold07/mz_ois_kernel_xy.{c,h} (read-only input).
 * This variant keeps the stock-verified show/store behaviour and adds only
 * two build-confirmed kernel conveniences:
 *   - sysfs_emit_at() for the bounded show output, and
 *   - TU-static show/store callbacks (they are never called outside the
 *     defining translation unit; only the bind/unbind hooks cross files).
 *
 * The bind/unbind hooks follow the same ownership and selector rules as the
 * 02 cold07 ois_enable layer, so 02 can call them next to
 * mz_ois_kernel_connect_bind()/mz_ois_kernel_connect_unbind() without
 * sharing a table.
 *
 * Stock provenance (read-only camera.ko bf00cb6a...):
 *   meizu_ois_device_attrs[0] @ .data+0x7f8b0:
 *     name "ois_xy", mode 0x1b4, show 0x161dbc, store 0x162138
 *   ois_xy_show  @ 0x161dbc size 0x378 (888 B)
 *   ois_xy_store @ 0x162138 size 8, body mov x0,x3 / ret
 *
 * No EXPORT_SYMBOL.  These symbols stay inside camera.ko.
 */
#ifndef _MZ_OIS_KERNEL_XY_H_
#define _MZ_OIS_KERNEL_XY_H_

#include <linux/types.h>

struct device;
struct cam_ois_ctrl_t;

/* Stock meizu_ois_device_attrs[0]. */
#define MZ_OIS_XY_ATTR_NAME	"ois_xy"
#define MZ_OIS_XY_ATTR_MODE	0664

/*
 * Called from the real cam_ois_component_bind() after
 * platform_set_drvdata(pdev, o_ctrl), with the selector the stock bind
 * passes to meizu_create_ois_dev() (o_ctrl->soc_info.index at [x19+0x64]).
 *
 * Stock create publishes attributes only when selector & 0xffff == 0.  The
 * same filter is applied here.  Creation is best-effort: the return value is
 * for logging; a failure must not unwind the bind.
 */
int mz_ois_xy_connect_bind(struct device *dev,
			   struct cam_ois_ctrl_t *o_ctrl,
			   u32 selector);

/*
 * Called at the top of cam_ois_component_unbind(), before the vendor
 * cam_ois_shutdown()/kfree() sequence.  Removes only a node this layer
 * created; device_remove_file() drains still-active callbacks.  Must not
 * take ois_mutex (a callback may hold it).
 */
void mz_ois_xy_connect_unbind(struct device *dev);

#endif /* _MZ_OIS_KERNEL_XY_H_ */
