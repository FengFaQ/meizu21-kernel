/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * "ois_angle" sysfs attribute registration for the M2461 OIS controller
 * (cell-index 0, real CCI path).
 *
 * Stock provenance (camera.ko bf00cb6a..., 6,201,496 B):
 *   device_attribute @ .data+0x7f950
 *     name  "ois_angle"
 *     mode  0664
 *     show  0x162e90 (24 B)
 *     store 0x162eac (984 B)
 *
 * The callback bodies live in the I54-06 leaf:
 *   show/store -> mz_ois_angle_show()/mz_ois_angle_store()
 *                 (../06/src/cold07-ois-angle/mz_ois_angle.{c,h})
 * This layer owns only the device_attribute and its create/remove lifecycle.
 * No EXPORT_SYMBOL: every symbol stays inside camera.ko.
 */
#ifndef _MZ_OIS_ANGLE_ATTR_H_
#define _MZ_OIS_ANGLE_ATTR_H_

#include <linux/types.h>

struct device;

/* Stock meizu_ois_device_attrs entry at .data+0x7f950. */
#define MZ_OIS_ANGLE_ATTR_NAME	"ois_angle"
#define MZ_OIS_ANGLE_ATTR_MODE	0664

/*
 * Called from cam_ois_component_bind() after platform_set_drvdata() with the
 * DT cell-index selector (o_ctrl->soc_info.index).
 *
 * Resolves drvdata itself and publishes only when it is a valid controller,
 * the selector is cell-index 0 (low 16 bits), and the controller currently
 * uses the real CCI_MASTER path.  Best-effort: void, never unwinds the bind.
 * Ownership is recorded only after device_create_file() succeeds.
 */
void mz_ois_angle_attr_bind(struct device *dev, unsigned int selector);

/*
 * Called at the top of cam_ois_component_unbind(), outside the platform
 * free path and without ois_mutex, so device_remove_file() can drain active
 * callbacks.  Removes only a node this layer recorded as created.
 */
void mz_ois_angle_attr_unbind(struct device *dev);

#endif /* _MZ_OIS_ANGLE_ATTR_H_ */
