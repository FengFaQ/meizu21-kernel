/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef MZ_DW9784_POSTVERIFY_H
#define MZ_DW9784_POSTVERIFY_H

/*
 * Concrete checksum reader for the normal firmware execution verify hook.
 * Context is a live cam_ois_ctrl_t. Caller has completed programming and
 * device reset, keeps the controller alive, and holds its OIS lock.
 */
int mz_dw9784_verify_programmed(void *context);

#endif
