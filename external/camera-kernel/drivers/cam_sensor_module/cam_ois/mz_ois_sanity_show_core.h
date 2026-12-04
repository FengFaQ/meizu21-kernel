/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * I54-06: production contract for the bounded sanity-show replay.
 *
 * Declaration only.  The definition lives in the replay translation unit;
 * this header carries no stub, starts no calibration, and performs no I/O.
 * The symbol stays inside camera.ko (no EXPORT_SYMBOL).
 *
 * Both struct types are forward-declared on purpose:
 *   - struct cam_ois_ctrl_t is owned by the camera sensor headers;
 *   - struct mz_ois_sanity_settings is private to the implementation.
 * Callers that need the settings layout include the implementation header,
 * not this one.  This keeps the link-time contract free of driver internals.
 */
#ifndef _MZ_OIS_SANITY_SHOW_CORE_H_
#define _MZ_OIS_SANITY_SHOW_CORE_H_

#include <linux/types.h>

struct cam_ois_ctrl_t;
struct mz_ois_sanity_settings;

/*
 * Bounded show-side replay: consumes the caller-supplied finite sample array
 * and read results, applies the stock default/count/threshold branches, and
 * formats PASS, FAIL or the read-error class into @buf.  No hardware access
 * and no sysfs registration is performed here.  Returns the kernel ssize_t
 * required by the show ABI.
 */
ssize_t mz_ois_sanity_show_core(struct cam_ois_ctrl_t *ctrl,
				const struct mz_ois_sanity_settings *settings,
				char *buf);

#endif /* _MZ_OIS_SANITY_SHOW_CORE_H_ */
