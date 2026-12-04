/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * I54-06: kernel-side interface for the stock "cali_data" sysfs node.
 *
 * Stock provenance (read-only camera.ko bf00cb6a...):
 *   meizu_ois_device_attrs entry @ .data+0x7f8f0:
 *     name "cali_data" (.rodata.str1.1+0x21b51), mode 0x1b4 (0664)
 *     show 0x1624b0, size 0x90 (144 B)
 *     store 0x162544, size 0x94 (148 B)
 *
 * The show callback only formats the stock 4-byte signed eeprom_result with
 * "%d\n".  The store callback is a placeholder returning -EINVAL; it writes
 * no cache.  Neither callback starts calibration.
 *
 * eeprom_result is a GLOBAL 4-byte .data object in camera.ko (initial bytes
 * ffffffff = -1).  In the bounded stock image it has exactly one direct
 * access, the ldr at 0x1624ec inside ois_cali_data_show; there is no write
 * relocation and no exporter.  This layer owns the equivalent private s32
 * with the same pinned initial value and exposes one typed READ_ONCE of it.
 * No writer is installed and no runtime symbol lookup is performed.
 *
 * No EXPORT_SYMBOL; these symbols stay inside camera.ko.
 */
#ifndef _MZ_OIS_KERNEL_CALI_DATA_H_
#define _MZ_OIS_KERNEL_CALI_DATA_H_

#include <linux/types.h>

struct device;
struct device_attribute;
struct cam_ois_ctrl_t;

/* Stock meizu_ois_device_attrs entry @ .data+0x7f8f0. */
#define MZ_OIS_CALI_DATA_ATTR_NAME	"cali_data"
#define MZ_OIS_CALI_DATA_ATTR_MODE	0664

/* Stock show/store format string, .rodata.str1.1+0x1aa02. */
#define MZ_OIS_CALI_DATA_FORMAT		"%d\n"

/*
 * Typed read of the source-owned backing object.
 *
 * Returns the current value of the TU-private 4-byte signed "eeprom_result"
 * (initial -1, pinned from the stock camera.ko .data bytes ffffffff) with a
 * single READ_ONCE, matching the stock ois_cali_data_show load shape.  The
 * caller formats it with "%d\n".  This symbol stays internal to camera.ko.
 */
s32 mz_ois_cali_data_get_eeprom_result(void);

/*
 * Called from the real cam_ois_component_bind() after
 * platform_set_drvdata(pdev, o_ctrl), with the selector the stock bind passes
 * to meizu_create_ois_dev() (o_ctrl->soc_info.index at [x19+0x64]).
 *
 * Stock create publishes attributes only when selector & 0xffff == 0.  The
 * same filter is applied here.  Creation is best-effort: the return value is
 * for logging; a failure must not unwind the bind.
 */
int mz_ois_cali_data_connect_bind(struct device *dev,
				  struct cam_ois_ctrl_t *o_ctrl,
				  u32 selector);

/*
 * Called at the top of cam_ois_component_unbind(), before the vendor
 * cam_ois_shutdown()/kfree() sequence.  Removes only a node this layer
 * created; device_remove_file() drains still-active callbacks.
 */
void mz_ois_cali_data_connect_unbind(struct device *dev);

/* Stock device_attribute callbacks, exported only within the TU. */
ssize_t mz_ois_cali_data_show(struct device *dev, struct device_attribute *attr,
			      char *buf);
ssize_t mz_ois_cali_data_store(struct device *dev,
			       struct device_attribute *attr,
			       const char *buf, size_t count);

#endif /* _MZ_OIS_KERNEL_CALI_DATA_H_ */
