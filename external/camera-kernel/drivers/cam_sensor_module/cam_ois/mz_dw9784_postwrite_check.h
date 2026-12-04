/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * I54 cold07: ordinary post-write check for the stock DW9784 normal upgrade
 * path.
 *
 * This leaf is a pure composition of two already-landed, independently
 * reviewed leaves, in the order the stock camera.ko uses:
 *
 *   1. mz_dw9784_local_postreset(ctrl)   (07, LOCAL normal reset @0x163f18)
 *      -- the ordinary sensor reset the stock post-write path runs; the
 *         stock reset leaf is void, so its return never gates the checksum
 *         read;
 *   2. mz_dw9784_verify_programmed(ctrl) (03, read-only checksum verify)
 *      -- reads 0x700c/0x700d and reports health, and is always called.
 *
 * Both leaves are always called in that order.  If the reset returns a
 * negative errno it is returned in preference to the verify result, because
 * a failed reset is the more specific diagnostic; otherwise the verify
 * result is returned.  The checksum read is therefore never skipped, even
 * on a reset error.
 *
 * Caller contract (identical for both callees):
 *  - holds a live reference to the per-device controller (the drvdata set
 *    by cam_ois_component_bind());
 *  - holds ctrl->ois_mutex for the whole call, i.e. across BOTH leaves;
 *  - runs in process context.
 *
 * This leaf takes no lock of its own, probes and registers nothing, has no
 * sysfs or public entry, performs no write itself and is not exported.
 */
#ifndef _MZ_DW9784_POSTWRITE_CHECK_H_
#define _MZ_DW9784_POSTWRITE_CHECK_H_

struct cam_ois_ctrl_t;

/*
 * Run the stock normal post-write sequence: ordinary LOCAL reset, then the
 * read-only checksum verification, always both and always in that order.
 *
 * Returns -EINVAL for a NULL controller without touching either callee.
 * Otherwise returns the reset errno when the reset failed, or the verify
 * result when the reset succeeded (0 only when verification observed a
 * healthy status).  Both callees are contracted to return 0 or a negative
 * errno, so this leaf never reports success by itself.
 */
int mz_dw9784_postwrite_check(struct cam_ois_ctrl_t *ctrl);

/*
 * Opaque-context wrapper around mz_dw9784_postwrite_check().
 *
 * Lock and lifetime requirements are inherited unchanged from the wrapped
 * function: the caller must own a live controller reference and hold
 * ctrl->ois_mutex for the whole call, in process context, across both
 * callees.  No additional lock, state or ordering is added.
 */
int mz_dw9784_postwrite_verify_callback(void *context);

#endif /* _MZ_DW9784_POSTWRITE_CHECK_H_ */
