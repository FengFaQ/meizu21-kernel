/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * "sanity" sysfs attribute registration for the M2461 OIS controller
 * (cell-index 0, real CCI path).
 *
 * Stock meizu_ois_device_attrs entry: name "sanity", mode 0664.
 *
 * Registration follows the sibling ois_angle layer
 * (../01/src/cold07-ois-angle-attr/mz_ois_angle_attr.{c,h}):
 *   - resolve drvdata and accept only cell-index 0 (low 16 bits),
 *   - publish only on the real CCI_MASTER path,
 *   - record ownership only after device_create_file() succeeds,
 *   - remove only a recorded node, before the mutex/free teardown so
 *     device_remove_file() can drain active callbacks.
 *
 * The callback bodies live in the parallel leaves:
 *   store -> mz_ois_sanity_parse()   (mz_ois_sanity_parse.h)
 *   show  -> mz_ois_sanity_show_core() (mz_ois_sanity_show_core.h)
 * This layer owns only the device_attribute, the module-lifetime settings
 * state shared by the two callbacks, and the create/remove lifecycle.
 * It performs no device I/O itself.
 *
 * No EXPORT_SYMBOL: every symbol stays inside camera.ko.
 */
#ifndef _MZ_OIS_SANITY_ATTR_H_
#define _MZ_OIS_SANITY_ATTR_H_

#include <linux/types.h>

struct device;

/* Stock meizu_ois_device_attrs entry. */
#define MZ_OIS_SANITY_ATTR_NAME	"sanity"
#define MZ_OIS_SANITY_ATTR_MODE	0664

/*
 * Called from cam_ois_component_bind() after platform_set_drvdata() with the
 * DT cell-index selector (o_ctrl->soc_info.index).
 *
 * Resolves drvdata itself and publishes only when it is a valid controller,
 * the selector is cell-index 0 (low 16 bits), and the controller currently
 * uses the real CCI_MASTER path.  Best-effort: void, never unwinds the bind.
 * Ownership is recorded only after device_create_file() succeeds.
 */
void mz_ois_sanity_attr_bind(struct device *dev, unsigned int selector);

/*
 * Called at the top of cam_ois_component_unbind(), outside the platform
 * free path and without ois_mutex, so device_remove_file() can drain active
 * callbacks.  Removes only a node this layer recorded as created.
 */
void mz_ois_sanity_attr_unbind(struct device *dev);

#endif /* _MZ_OIS_SANITY_ATTR_H_ */
