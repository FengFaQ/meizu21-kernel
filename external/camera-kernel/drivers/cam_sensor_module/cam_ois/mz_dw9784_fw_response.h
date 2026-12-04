/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * I54 cold07: DW9784 OIS fw_upgrade response endpoint.
 *
 * This is the single show-side entry that joins the verified normal-upgrade
 * request with the verified result formatter:
 *
 *   mz_dw9784_request_normal_upgrade()  preflight -> plan -> execute
 *   mz_ois_fw_upgrade_emit()            zero/non-zero -> the two OEM texts
 *
 * It adds no policy: the request result is passed unchanged as the status
 * to the formatter.  There is no additional probing, no download, no flash,
 * no force path and no hardware instruction here, and no sysfs attribute is
 * registered.
 *
 * The caller owns the device active lifecycle and must hold ctrl->ois_mutex
 * for the whole call; the call may sleep.  This entry takes no lock of its
 * own and assumes nothing about the callee's locking.
 *
 * No EXPORT_SYMBOL; the symbol stays inside camera.ko.
 */
#ifndef _MZ_DW9784_FW_RESPONSE_H_
#define _MZ_DW9784_FW_RESPONSE_H_

#include <linux/types.h>

struct cam_ois_ctrl_t;
struct mz_dw9784_upgrade_ops;

/*
 * Run the normal upgrade request against ctrl and format its result into
 * the caller's sysfs show buffer @buf.
 *
 * Returns -EINVAL without entering the request when ctrl, ops or buf is
 * NULL, or when any of ops->prepare/program/verify/restore is NULL.
 * Otherwise returns exactly what mz_ois_fw_upgrade_emit() returns: the
 * byte count written on success, or -EINVAL for a bad buffer.  A zero
 * request result selects the success text; any non-zero result selects
 * the failure text.
 *
 * The caller is responsible for the device active lifecycle and holds
 * ctrl->ois_mutex across the call; the call may sleep.
 */
ssize_t mz_dw9784_fw_response(struct cam_ois_ctrl_t *ctrl,
			      const struct mz_dw9784_upgrade_ops *ops,
			      char *buf);

#endif /* _MZ_DW9784_FW_RESPONSE_H_ */
