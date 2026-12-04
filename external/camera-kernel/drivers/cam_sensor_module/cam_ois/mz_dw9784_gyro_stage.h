/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * I54-07: kernel-side model of the first half of the stock DW9784 gyro
 * enable/calibration sequence.
 *
 * The public entry point performs only the register/timing part of the
 * stock sequence:
 *   - 0x71e5 read (WORD/WORD, probing) and optional 0x1e write,
 *   - 0x7012 = 6 followed by 1 ms,
 *   - wait for 0x6000,
 *   - 0x7011 = 1 followed by 100 x 1 ms,
 *   - wait for 0x6001.
 *
 * It deliberately does not arm the sensor, read back the measurement, or
 * publish a sysfs attribute.  A return value of 0 means the timing half
 * completed; the caller still has to read the result separately.
 *
 * Failure codes are reported out of band through the existing module-level
 * mz_ois_cali_exec_result (see mz_ois_reset_kernel.h), not through this
 * function's return value, except for the early read error and the two
 * wait failures.
 *
 * No EXPORT_SYMBOL: the symbol stays inside camera.ko.
 */
#ifndef _MZ_DW9784_GYRO_STAGE_H_
#define _MZ_DW9784_GYRO_STAGE_H_

struct cam_ois_ctrl_t;

/*
 * Run the register/timing first half of the DW9784 gyro sequence on the
 * live OIS controller @ctrl.
 *
 * return  0  sequence/timing completed (status is in mz_ois_cali_exec_result)
 * return rc  negative error from the initial 0x71e5 read
 * return -1  one of the two position waits failed
 *
 * @ctrl must be the live controller; its io_master_info is used for the
 * initial read and both waits.
 */
int mz_dw9784_gyro_prepare(struct cam_ois_ctrl_t *ctrl);

#endif /* _MZ_DW9784_GYRO_STAGE_H_ */
