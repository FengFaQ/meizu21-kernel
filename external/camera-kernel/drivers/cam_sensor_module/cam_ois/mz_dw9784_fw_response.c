// SPDX-License-Identifier: GPL-2.0-only
/*
 * I54 cold07: DW9784 OIS fw_upgrade response endpoint.
 *
 * Joins the verified normal-upgrade request with the verified show-side
 * result formatter.  There is no policy here: the request result is the
 * formatter status, and every bad input is a fail-closed -EINVAL before
 * any work is attempted.
 *
 * The caller owns the device active lifecycle and holds ctrl->ois_mutex
 * for the duration; this entry takes no lock of its own and performs no
 * registration.
 *
 * No EXPORT_SYMBOL; the symbol stays inside camera.ko.
 */
#include <linux/errno.h>
#include <linux/types.h>

#include "mz_dw9784_fw_response.h"
#include "mz_dw9784_upgrade_request.h"
#include "mz_ois_fw_upgrade_result.h"

ssize_t mz_dw9784_fw_response(struct cam_ois_ctrl_t *ctrl,
			      const struct mz_dw9784_upgrade_ops *ops,
			      char *buf)
{
	if (!ctrl || !ops || !buf ||
	    !ops->prepare || !ops->program || !ops->verify || !ops->restore)
		return -EINVAL;

	return mz_ois_fw_upgrade_emit(
		mz_dw9784_request_normal_upgrade(ctrl, ops), buf);
}
