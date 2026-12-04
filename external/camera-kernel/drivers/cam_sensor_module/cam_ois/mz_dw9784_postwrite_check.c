// SPDX-License-Identifier: GPL-2.0-only
/*
 * I54 cold07 kernel-side composition of the stock DW9784 normal post-write
 * check.
 *
 * The stock normal upgrade path performs the ordinary LOCAL sensor reset
 * and then, unconditionally, the checksum observation.  In the stock ELF the
 * reset leaf is void, so its result never gates the checksum read.  Both
 * halves already exist as reviewed leaves; this TU adds no new register
 * access, delay or policy:
 *
 *   mz_dw9784_local_postreset()  07/src/cold07-dw9784-local-postreset
 *                                fixed 0xd002/0xd001/0xebf1 sequence
 *   mz_dw9784_verify_programmed() 03/src/cold07-dw9784-postverify
 *                                read-only 0x700c/0x700d health decision
 *
 * The call order is fixed by the stock post-program body
 * (../07/out/cold07-fw-lifecycle/coordinator-postwrite-local-call-proof.tsv:
 * LOCAL dw9784_ois_reset at 0x165168, then dw9784_checksum_fw_chk at
 * 0x165170): the reset runs first and the checksum is always read after it,
 * even when the reset reports an error.
 *
 * The reset error is still preserved.  When the reset reports a negative
 * errno it takes priority over the verify result because a failed reset is
 * the more specific diagnostic; otherwise the verify result is returned.
 * Because the verify always runs, the post-write observation is never
 * skipped.
 *
 * The caller owns the controller reference and ctrl->ois_mutex across the
 * whole call, in process context, exactly as required by both callees.
 * This leaf takes no lock, holds no state, registers nothing, adds no
 * sysfs or public entry and is not exported.
 */
#include <linux/errno.h>

#include "cam_ois_dev.h"

#include "mz_dw9784_local_postreset.h"
#include "mz_dw9784_postverify.h"

#include "mz_dw9784_postwrite_check.h"

int mz_dw9784_postwrite_check(struct cam_ois_ctrl_t *ctrl)
{
	int reset_rc;
	int verify_rc;

	if (!ctrl)
		return -EINVAL;

	/* Stock order: the ordinary LOCAL reset comes first. */
	reset_rc = mz_dw9784_local_postreset(ctrl);

	/*
	 * The stock body always reads the checksum afterwards, even when the
	 * reset reported an error; never skip the observation.
	 */
	verify_rc = mz_dw9784_verify_programmed(ctrl);

	/* Keep the reset errno if the reset failed, else the verify result. */
	return reset_rc ? reset_rc : verify_rc;
}

/*
 * Opaque-context entry point for callers that hand back a void pointer.
 *
 * The implementation is exactly mz_dw9784_postwrite_check() called with the
 * same controller, so the lock and lifetime contract is inherited unchanged:
 * the caller owns a live controller reference and holds ctrl->ois_mutex for
 * the whole call, in process context, across both callees.  This wrapper
 * takes no lock of its own, holds no state and changes no ordering.
 */
int mz_dw9784_postwrite_verify_callback(void *context)
{
	return mz_dw9784_postwrite_check(context);
}
