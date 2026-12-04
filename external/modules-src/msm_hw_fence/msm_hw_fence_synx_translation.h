/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * msm_hw_fence_synx_translation.h - synx <-> hw-fence translation layer.
 *
 * This header is required by msm_video: driver/vidc/src/msm_vidc_synx.c
 * includes it on line 6.  The prototypes and the session layout below are
 * recovered from the ROM msm_hw_fence.ko:
 *
 *   synx_hwfence_initialize @0xbcb8  returns kmalloc(0x10) with
 *                                    [u32 synx_id][u32 pad][void *client]
 *                                    (+0x0 synx_id  : str w3,[x21]
 *                                     +0x8 client   : str x23,[x21,#0x8])
 *   synx_hwfence_uninitialize @0xbf38 range-checks [x0] as synx_id
 *   synx_hwfence_create @0xc034      params->id from [x19] (synx_id)
 *   synx_hwfence_signal @0xc354      ms msm_hw_fence_update_txq(handle,h,0,status)
 *   synx_hwfence_release @0xc254     msm_hw_fence_destroy_with_handle(handle,h)
 *   synx_hwfence_recover @0xc46c     msm_hw_fence_reset_client_by_id(id, 2)
 *   synx_hwfence_import @0xc540      walks synx_import_params fences
 *
 * The object is a `struct synx_session` so that msm_video's existing casts
 * ((struct synx_session *)session) keep working; the hw-fence driver stores the
 * synx client id in the session's `type` member and its own client handle in
 * `client`.
 */

#ifndef __MSM_HW_FENCE_SYNX_TRANSLATION_H
#define __MSM_HW_FENCE_SYNX_TRANSLATION_H

#include <linux/types.h>
#include <synx_api.h>

/* synx client ids the hw-fence driver knows how to translate.
 * _get_hw_fence_client_id() @0xbe9c accepts [0x400, 0x4c5] for the DPU block
 * and [0x540, 0x740) for the video/NSP block, everything else is rejected with
 * -EINVAL.  The enum values themselves come from synx_api.h.
 */
#define MSM_HW_FENCE_SYNX_ID_MIN	0x400
#define MSM_HW_FENCE_SYNX_ID_MAX	0x740

/**
 * synx_hwfence_initialize() - create a hw-fence backed synx session.
 * @params: synx initialization params.  @params->id selects the hw-fence
 *          client, @params->ptr receives the queue descriptor.
 *
 * Return: struct synx_session * on success, ERR_PTR() style negative value
 *         cast to a pointer on failure (matches the ROM, which returns
 *         `x21 = -ENODEV` / `-ENOMEM` / `-EINVAL` in the failure arms).
 */
struct synx_session *synx_hwfence_initialize(struct synx_initialization_params *params);

/**
 * synx_hwfence_uninitialize() - destroy a hw-fence backed synx session.
 * Return: 0 on success or negative errno.
 */
int synx_hwfence_uninitialize(struct synx_session *session);

/**
 * synx_hwfence_create() - create a hw-fence for a synx object.
 * Return: 0 on success or negative errno.
 */
int synx_hwfence_create(struct synx_session *session, struct synx_create_params *params);

/**
 * synx_hwfence_release() - destroy the hw-fence behind a synx handle.
 * Return: 0 on success or negative errno.
 */
int synx_hwfence_release(struct synx_session *session, u32 h_synx);

/**
 * synx_hwfence_signal() - signal a hw-fence behind a synx handle.
 * Return: 0 on success or negative errno.
 */
int synx_hwfence_signal(struct synx_session *session, u32 h_synx,
			enum synx_signal_status status);

/**
 * synx_hwfence_recover() - reset every fence owned by a synx client.
 * Return: 0 on success or negative errno.
 */
int synx_hwfence_recover(enum synx_client_id synx_id);

/**
 * synx_hwfence_import() - import synx fences into the hw-fence table.
 * Return: 0 on success or negative errno.
 */
int synx_hwfence_import(struct synx_session *session, struct synx_import_params *params);

#endif /* __MSM_HW_FENCE_SYNX_TRANSLATION_H */