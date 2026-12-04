// SPDX-License-Identifier: GPL-2.0-only
#include <linux/errno.h>
#include <linux/slab.h>

#include "mz_dw9784_cci_ops.h"
#include "mz_dw9784_upgrade_exec.h"

int mz_dw9784_execute_normal_upgrade(enum mz_dw9784_upgrade_action action,
				    const struct mz_dw9784_upgrade_ops *ops,
				    void *context)
{
	u8 *image;
	size_t length;
	int ret, restore_ret;

	if (action == MZ_DW9784_UPGRADE_SKIP)
		return 0;

	if (action != MZ_DW9784_UPGRADE_PROGRAM_VERIFY || !ops || !context ||
	    !ops->prepare || !ops->program || !ops->verify || !ops->restore)
		return -EINVAL;

	/* I54-WaveB: the image comes from the kernel firmware class through
	 * mz_ois_fw_loader (request_firmware("dw9784_ois.bin")); no 20,992-byte
	 * private firmware array is compiled into the module.
	 */
	ret = mz_dw9784_cci_load_firmware((struct cam_ois_ctrl_t *)context,
					  &image, &length);
	if (ret)
		return ret;

	ret = ops->prepare(context);
	if (ret)
		goto out;

	ret = ops->program(context, image, length);
	if (!ret)
		ret = ops->verify(context);

	/* Failure-only backend hook; generic restore still follows. */
	if (ret && ops->recover_failed_attempt)
		ops->recover_failed_attempt(context, ret > 0 ? -EIO : ret);

	restore_ret = ops->restore(context);
	if (!ret)
		ret = restore_ret;

out:
	kfree(image);
	return ret > 0 ? -EIO : ret;
}
