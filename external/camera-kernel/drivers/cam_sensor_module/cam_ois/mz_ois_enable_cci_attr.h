/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * "oisEnable" sysfs attribute registration for the CCI/io_master_info path.
 *
 * Stock provenance (camera.ko):
 *   meizu_ois_device_attrs[9] @ .data+0x7f9d0
 *     name  "oisEnable"
 *     mode  0664
 *     show  oisEnable_show (.text+0x163598)
 *     store NULL
 *
 * The show body lives in mz_ois_enable_cci_show() (src/cold07-cci/), which
 * was built for arm64 against the real camera headers.  This layer owns only
 * the device_attribute and its create/remove lifecycle.  No wrapper, no new
 * entry point, no shared table, no EXPORT_SYMBOL.
 */
#ifndef _MZ_OIS_ENABLE_CCI_ATTR_H_
#define _MZ_OIS_ENABLE_CCI_ATTR_H_

#include <linux/types.h>

struct device;
struct cam_ois_ctrl_t;

/* Stock meizu_ois_device_attrs[9]. */
#define MZ_OIS_ENABLE_CCI_ATTR_NAME	"oisEnable"
#define MZ_OIS_ENABLE_CCI_ATTR_MODE	0664

/*
 * Called from the real cam_ois_component_bind() after platform_set_drvdata()
 * with the DT cell-index selector (o_ctrl->soc_info.index).
 *
 * Publishes only when:
 *   - dev_get_drvdata(dev) == o_ctrl,
 *   - the DT selector is cell-index 0,
 *   - the controller currently uses the real CCI_MASTER path.
 *
 * Creation is best-effort; the caller logs the return value and must not
 * unwind the bind on failure.  Ownership is recorded only after
 * device_create_file() succeeds.
 */
int mz_ois_enable_cci_bind(struct device *dev,
			   struct cam_ois_ctrl_t *o_ctrl, u32 selector);

/*
 * Called at the top of cam_ois_component_unbind(), outside the platform
 * free path and without ois_mutex, so device_remove_file() can drain active
 * callbacks.  Removes only a node this layer recorded as created.
 */
void mz_ois_enable_cci_unbind(struct device *dev);

#endif /* _MZ_OIS_ENABLE_CCI_ATTR_H_ */
