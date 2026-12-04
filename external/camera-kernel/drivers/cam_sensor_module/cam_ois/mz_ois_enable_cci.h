/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * CCI/io_master_info path for the "oisEnable" sysfs attribute.
 *
 * The helper is the show() body only.  The owning sysfs attribute keeps
 * ctrl alive and serializes callers; this header intentionally exposes no
 * register, no shared table and no lock.
 */
#ifndef MZ_OIS_ENABLE_CCI_H
#define MZ_OIS_ENABLE_CCI_H

#include <linux/types.h>

struct cam_ois_ctrl_t;

ssize_t mz_ois_enable_cci_show(struct cam_ois_ctrl_t *ctrl, char *buf);

#endif /* MZ_OIS_ENABLE_CCI_H */
