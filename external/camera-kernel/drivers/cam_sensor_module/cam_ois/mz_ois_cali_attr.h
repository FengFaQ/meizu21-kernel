/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * "cali" sysfs attribute registration for the M2461 OIS controller
 * (cell-index 0, real CCI path).
 *
 * Stock provenance (camera.ko bf00cb6a..., 6,201,496 B):
 *   device_attribute @ .data+0x7f8d0
 *     name  "cali"
 *     mode  0664
 *     show  ois_cali_show  @ .text+0x162144 (348 B)
 *     store ois_cali_store @ .text+0x1622a4 (520 B)
 *
 * The callback bodies stay in the recovered helpers:
 *   show  -> mz_ois_cali_status_read()    (src/cold07-cali-status/)
 *   store -> mz_ois_kernel_global_reset(), mz_dw9784_gyro_run(),
 *            mz_ois_cali_status_write()   (cold07 reset/gyro/transaction)
 * This layer owns only the device_attribute and its create/remove lifecycle.
 * No EXPORT_SYMBOL: every symbol stays inside camera.ko.
 */
#ifndef _MZ_OIS_CALI_ATTR_H_
#define _MZ_OIS_CALI_ATTR_H_

#include <linux/types.h>

struct device;
struct cam_ois_ctrl_t;

/* Stock meizu_ois_device_attrs entry at .data+0x7f8d0. */
#define MZ_OIS_CALI_ATTR_NAME	"cali"
#define MZ_OIS_CALI_ATTR_MODE	0664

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
int mz_ois_cali_attr_bind(struct device *dev,
			  struct cam_ois_ctrl_t *o_ctrl, u32 selector);

/*
 * Called at the top of cam_ois_component_unbind(), outside the platform
 * free path and without ois_mutex, so device_remove_file() can drain active
 * callbacks.  Removes only a node this layer recorded as created.
 */
void mz_ois_cali_attr_unbind(struct device *dev);

#endif /* _MZ_OIS_CALI_ATTR_H_ */
