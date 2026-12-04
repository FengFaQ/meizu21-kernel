/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Meizu 21 (M2461) camera private extensions.
 *
 * Reconstructed from the ROM camera.ko disassembly
 * (sha256 bf00cb6a38385c51ead95bf857198c12379b4ea06d24de6eb7894ba273ea70b5).
 * Call-site addresses and the per-symbol reconstruction rationale are in
 * 07-verify/REBUILD-camera-MEIZU-DELTAS.md.
 */

#ifndef _MEIZU_CAM_H_
#define _MEIZU_CAM_H_

#include <linux/types.h>

struct device;
struct camera_io_master;
struct cam_flash_ctrl;

/* cam_actuator_platform_component_bind(), ROM 0x1379bc / 0x1379c8 */
bool meizu_cam_boot_mode_blocks_actuator(void);

/* actuator sysfs + sysfslink, ROM 0x137e40..0x137f88 */
int meizu_cam_actuator_bind(struct device *dev, struct camera_io_master *io,
			    u32 index);

/* flash cooling device + sysfs + sysfslink, ROM 0x182d88..0x182e64 */
int meizu_cam_flash_bind(struct device *dev, struct cam_flash_ctrl *fctrl,
			 u32 index);

/* sensor OTP read attribute + sysfslink, ROM 0x16b6f0..0x16b744 */
int meizu_cam_sensor_bind(struct device *dev, struct camera_io_master *io,
			  u32 index);

/* eeprom device attributes + sysfslink, ROM 0x15a9b4..0x15aa54 */
int meizu_cam_eeprom_bind(struct device *dev, struct camera_io_master *io,
			  u32 index);
void meizu_cam_eeprom_unbind(struct device *dev, u32 index);

/* ois device + sysfslink, ROM 0x161968..0x161980 */
int meizu_cam_ois_bind(struct device *dev, u32 index);

/* meizu_private:sdf_partition_rw based camera calibration partition access,
 * ROM read_data_form_partition() 0x18b040 / set_data_to_partition() 0x18b484.
 */
int meizu_cam_partition_read(u32 index, void *buf, size_t len);
int meizu_cam_partition_write(u32 index, const void *buf, size_t len);

#endif /* _MEIZU_CAM_H_ */
