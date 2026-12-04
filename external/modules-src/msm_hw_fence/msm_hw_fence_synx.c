// SPDX-License-Identifier: GPL-2.0-only
/*
 * msm_hw_fence_synx.c - the synx translation layer.
 *
 * Reconstructed from the ROM msm_hw_fence.ko .text ranges cited per function.
 * The session object is a 0x10-byte allocation laid out exactly like
 * struct synx_session { u32 type; void *client; } so that msm_video's casts
 * keep working; see msm_hw_fence_synx_translation.h.
 */

#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/types.h>
#include <linux/dma-fence.h>
#include <linux/soc/qcom/msm_hw_fence.h>
#include <synx_api.h>

#include "msm_hw_fence_priv.h"
#include "msm_hw_fence_synx_translation.h"

/* the allocator used by the ROM for the session object: order-0 GFP_KERNEL */
#define HW_FENCE_SYNX_SESSION_SIZE	0x10

/*
 * The byte table at ROM .rodata+0x1010 (0xc6 entries, indexed by id-0x400),
 * read out of the image byte for byte:
 *   idx 0x00       -> 0x1a   (0x400)
 *   idx 0x01..0x4f -> 0x04   (0x401..0x44f)
 *   idx 0x50..0xbf -> 0x00   (0x450..0x4bf)
 *   idx 0xc0..0xc5 -> 0x02   (0x4c0..0x4c5)
 * The ROM dispatches with `ldrb w11,[x9,x8]; add x10,x10,x11,lsl#2; br x10`
 * from base 0xbec8, i.e. value v jumps to 0xbec8 + 4*v:
 *   v=0 -> 0xbec8 sub w0,w4,#0x431
 *   v=2 -> 0xbed0 sub w0,w4,#0x4be
 *   v=4 -> 0xbed8 the second range check (id-0x540 < 0x200)
 *   anything else (0x1a lands on the final `ret`) -> the 1 preloaded into w0
 *   at 0xbeb4.
 */
static const u8 _hw_fence_synx_id_map[0xc6] = {
	[0x00] = 0x1a,
	[0x01 ... 0x4f] = 0x04,
	[0x50 ... 0xbf] = 0x00,
	[0xc0 ... 0xc5] = 0x02,
};

/*
 * _get_hw_fence_client_id() -- ROM .text 0xbe9c, 152 bytes.
 *
 *   0xbea0  if ((u32)(synx_id - 0x400) > 0xc5) goto range2
 *   0xbeb4  w0 = 1 (default row result)
 *   0xbebc  br table[synx_id - 0x400]
 *   0xbec8  return synx_id - 0x431          (0x450..0x4bf)
 *   0xbed0  return synx_id - 0x4be          (0x4c0..0x4c5)
 *   0xbed8  range2: if ((u32)(synx_id - 0x540) < 0x200) return synx_id - 0x4b1
 *   0xbeec  log "Unsupported hw-fence client for synx_id:%d", return 0x28f
 *
 * `noinline` keeps the ROM's out-of-line LOCAL symbol (0xbe9c, 152 B); it used
 * to be folded into every caller.
 */
static noinline u32 _get_hw_fence_client_id(u32 synx_id)
{
	if ((u32)(synx_id - 0x400) <= 0xc5) {
		switch (_hw_fence_synx_id_map[synx_id - 0x400]) {
		case 0x00:
			return synx_id - 0x431;
		case 0x02:
			return synx_id - 0x4be;
		case 0x04:
			break;			/* fall into the second window */
		default:
			return 1;
		}
	}

	if ((u32)(synx_id - 0x540) < 0x200)
		return synx_id - 0x4b1;

	hwf_err(" Unsupported hw-fence client for synx_id:%d", synx_id);
	return HW_FENCE_INVALID_ID;
}

/*
 * synx_hwfence_initialize() -- ROM .text 0xbcb8, 484 bytes.
 *
 *   0xbcd0  if (!hw_fence_driver_enable) -> -ENODEV
 *   0xbcf8  if (!params || IS_ERR(params) || !params->ptr ||
 *              params->ptr >= (void*)-PAGE_SIZE) -> log "invalid params", -EINVAL
 *   0xbd08  id = _get_hw_fence_client_id(params->id)
 *   0xbd14  if ((params->id - 0x400) > 0xbff || id == 0x28f) -> "invalid synx_id", -EINVAL
 *   0xbd38  session = kmalloc(0x10)
 *   0xbd50  handle = msm_hw_fence_register(id, params->ptr)
 *   0xbd58  if (!handle || IS_ERR(handle)) -> kfree(session), log, return handle
 *   0xbd70  session->client = handle; session->type = params->id
 */
struct synx_session *synx_hwfence_initialize(struct synx_initialization_params *params)
{
	struct synx_session *session;
	void *handle;
	u32 id;

	if (!hw_fence_driver_enable)
		return (void *)-ENODEV;

	if (!params || IS_ERR(params) || !params->ptr || IS_ERR(params->ptr)) {
		hwf_err(" invalid params:0x%pK params->ptr:0x%pK", params,
			params ? params->ptr : NULL);
		return (void *)-EINVAL;
	}

	id = _get_hw_fence_client_id(params->id);
	if ((u32)(params->id - 0x400) > 0xbff || id == HW_FENCE_INVALID_ID) {
		hwf_err(" Initializing session for invalid synx_id:%d", params->id);
		return (void *)-EINVAL;
	}

	session = kzalloc(HW_FENCE_SYNX_SESSION_SIZE, GFP_KERNEL);
	if (!session)
		return (void *)-ENOMEM;

	handle = msm_hw_fence_register((enum hw_fence_client_id)id,
				       (struct msm_hw_fence_mem_addr *)params->ptr);
	if (!handle || IS_ERR(handle)) {
		kfree(session);
		hwf_err(" failed to initialize synx_id:%d ret:%d",
			params->id, (int)(long)handle);
		return handle;
	}

	session->type = params->id;
	session->client = handle;

	hwf_dbg(HW_FENCE_DBG_MASK_DBG,
		"[dbg]initialized session synx_id:%d hw_fence_id:%d\n",
		session->type, id);

	return session;
}

/*
 * synx_hwfence_uninitialize() -- ROM .text 0xbf38, 248 bytes.
 *   0xbf4c  !session || IS_ERR -> "invalid session", -EINVAL
 *   0xbf68  if ((session->type - 0x400) >= 0xc00) -> "invalid session", -EINVAL
 *   0xbf78  ret = msm_hw_fence_deregister(session->client)
 *   0xbf84  if (ret) -> "Failed to deregister", return ret
 *   0xbf88  kfree(session)
 */
int synx_hwfence_uninitialize(struct synx_session *session)
{
	int ret;

	if (!session || IS_ERR(session) ||
	    (u32)(session->type - 0x400) >= 0xc00) {
		hwf_err(" invalid session:0x%pK synx_id:%d", session,
			session ? (int)session->type : -1);
		return -EINVAL;
	}

	ret = msm_hw_fence_deregister(session->client);
	if (ret) {
		hwf_err(" Failed to deregister synx_id:%d ret:%d",
			session->type, ret);
		return ret;
	}

	kfree(session);

	return 0;
}

/*
 * synx_hwfence_create() -- ROM .text 0xc034, 540 bytes.
 *   0xc054  !session || IS_ERR || (type-0x400) > 0xbff || !params ||
 *              IS_ERR(params) -> "invalid session", -EINVAL
 *   0xc0a0  h_synx = params->h_synx (+0x8), flags = params->flags (+0x18),
 *              fence = params->fence (+0x10)
 *   0xc0a8  !h_synx || IS_ERR(h_synx) || flags > 0x10 ||
 *              (flags & 0xc) != 4 || !fence || IS_ERR(fence)
 *              -> "invalid create params", -EINVAL
 *   0xc0e4  builds a msm_hw_fence_create_params on the stack:
 *              name = params->name, handle = &stack_u64, fence = params->fence,
 *              flags = params->flags
 *   0xc0e8  msm_hw_fence_create(client, &stack_params)
 *   0xc0f4  if the handle does not fit in 32 bits -> "would overflow h_synx"
 *              then msm_hw_fence_destroy_with_handle() and -EINVAL
 *   0xc0fc  *params->h_synx = handle (u32)
 */
int synx_hwfence_create(struct synx_session *session, struct synx_create_params *params)
{
	struct msm_hw_fence_create_params cp = {0};
	u64 handle = 0;
	int ret;

	if (!session || IS_ERR(session) ||
	    (u32)(session->type - 0x400) > 0xbff || !params || IS_ERR(params)) {
		hwf_err(" invalid session:0x%pK synx_id:%d params:0x%pK",
			session, session ? (int)session->type : -1, params);
		return -EINVAL;
	}

	if (!params->h_synx || IS_ERR(params->h_synx) ||
	    params->flags > 0x10 || (params->flags & 0xc) != 0x4 ||
	    !params->fence || IS_ERR(params->fence)) {
		hwf_err(" synx_id:%d invalid create params h_synx:0x%pK flags:0x%x fence:0x%pK",
			session->type, params->h_synx, params->flags,
			params->fence);
		return -EINVAL;
	}

	cp.name = params->name;
	cp.handle = &handle;
	cp.fence = params->fence;
	cp.flags = params->flags;

	ret = msm_hw_fence_create(session->client, &cp);
	if (ret) {
		hwf_err(" synx_id:%d failed create fence:0x%pK flags:0x%x ret:%d",
			session->type, params->fence, params->flags, ret);
		return ret;
	}

	if ((handle >> 32) != 0) {
		hwf_err(" synx_id:%d fence handle:%llu would overflow h_synx",
			session->type, handle);
		msm_hw_fence_destroy_with_handle(session->client, handle);
		return -EINVAL;
	}

	*params->h_synx = (u32)handle;

	return 0;
}

/*
 * synx_hwfence_release() -- ROM .text 0xc254, 252 bytes.
 *   0xc26c  !session || IS_ERR || (type-0x400) >= 0xc00 -> -EINVAL
 *   0xc2a0  msm_hw_fence_destroy_with_handle(session->client, h_synx)
 */
int synx_hwfence_release(struct synx_session *session, u32 h_synx)
{
	int ret;

	if (!session || IS_ERR(session) ||
	    (u32)(session->type - 0x400) >= 0xc00) {
		hwf_err(" invalid session:0x%pK synx_id:%d", session,
			session ? (int)session->type : -1);
		return -EINVAL;
	}

	ret = msm_hw_fence_destroy_with_handle(session->client, h_synx);
	if (ret)
		hwf_err(" synx_id:%d failed to destroy fence h_synx:%u ret:%d",
			session->type, h_synx, ret);

	return ret;
}

/*
 * synx_hwfence_signal() -- ROM .text 0xc354, 276 bytes.
 *   0xc36c  !session || IS_ERR || (type-0x400) >= 0xc00 -> -EINVAL
 *   0xc3a0  msm_hw_fence_update_txq(session->client, h_synx, 0, status)
 */
int synx_hwfence_signal(struct synx_session *session, u32 h_synx,
			enum synx_signal_status status)
{
	int ret;

	if (!session || IS_ERR(session) ||
	    (u32)(session->type - 0x400) >= 0xc00) {
		hwf_err(" invalid session:0x%pK synx_id:%d", session,
			session ? (int)session->type : -1);
		return -EINVAL;
	}

	ret = msm_hw_fence_update_txq(session->client, h_synx, 0, status);
	if (ret)
		hwf_err(" synx_id:%d failed to signal fence h_synx:%u status:%d ret:%d",
			session->type, h_synx, status, ret);

	return ret;
}

/*
 * synx_hwfence_recover() -- ROM .text 0xc46c, 208 bytes.
 *   0xc488  if ((id - 0x400) >= 0xc00) -> "invalid synx_id", -EINVAL
 *   0xc498  id = _get_hw_fence_client_id(id)
 *   0xc49c  msm_hw_fence_reset_client_by_id(id, MSM_HW_FENCE_RESET_WITHOUT_DESTROY)
 *           (w1 = 2 at 0xc49c)
 */
int synx_hwfence_recover(enum synx_client_id synx_id)
{
	u32 id;
	int ret;

	if ((u32)(synx_id - 0x400) >= 0xc00) {
		hwf_err(" invalid synx_id:%d", synx_id);
		return -EINVAL;
	}

	id = _get_hw_fence_client_id(synx_id);
	ret = msm_hw_fence_reset_client_by_id((enum hw_fence_client_id)id, 0x2);
	if (ret)
		hwf_err(" synx_id:%d failed to recover ret:%d", synx_id, ret);

	return ret;
}

/*
 * One descriptor of the synx import array, exactly as the ROM reads it:
 *   +0x00 u64 *handle   (out: the hw-fence handle, stored as u32 at 0xc844)
 *   +0x08 u32  flags    (only bits 2..3 are inspected: `and w8,w8,#0xc`)
 *   +0x10 struct dma_fence *fence
 */
struct hw_fence_synx_import_desc {
	u64 *handle;			/* +0x00 */
	u32 flags;			/* +0x08 */
	u32 pad;
	struct dma_fence *fence;	/* +0x10 */
};

/*
 * synx_hwfence_import_indv() -- ROM .text 0xc78c, 496 bytes.
 *
 *   0xc7c4  !session || IS_ERR(session)                     -> invalid
 *   0xc7d0  !desc || IS_ERR(desc)                           -> invalid
 *   0xc7dc  !desc->handle || IS_ERR(desc->handle)           -> invalid
 *   0xc7ec  (desc->flags & 0xc) != 8                        -> invalid
 *   0xc800  !desc->fence || IS_ERR(desc->fence)             -> invalid
 *   0xc828  ret = msm_hw_fence_wait_update_v2(session.client, &desc->fence,
 *                    &h_synx, NULL, 1, true)
 *   0xc82c  ret -> "failed to import fence:0x%pK flags:0x%x ret:%d", return ret
 *   0xc834  h_synx >> 32 != 0 -> "fence handle:%llu would overflow new_h_synx",
 *           re-call with reg=false (undo), return -ENODEV
 *   0xc844  *desc->handle = (u32)h_synx; return 0
 *   invalid: "invalid client:0x%pK params:0x%pK h_synx:0x%pK flags:0x%x
 *            fence:0x%pK", return -ENODEV (-0x16)
 */
static noinline int synx_hwfence_import_indv(void *client, void *param)
{
	struct hw_fence_synx_import_desc *desc = param;
	u64 h_synx = 0;
	int ret;

	if (!client || IS_ERR(client) || !desc || IS_ERR(desc) ||
	    !desc->handle || IS_ERR(desc->handle) ||
	    (desc->flags & 0xc) != 0x8 ||
	    !desc->fence || IS_ERR(desc->fence)) {
		hwf_err(" invalid client:0x%pK params:0x%pK h_synx:0x%pK flags:0x%x fence:0x%pK",
			client, desc, desc ? (void *)desc->handle : NULL,
			desc ? desc->flags : 0,
			desc ? (void *)desc->fence : NULL);
		return -ENODEV;
	}

	ret = msm_hw_fence_wait_update_v2(client, &desc->fence,
					  &h_synx, NULL, 1, true);
	if (ret) {
		hwf_err(" failed to import fence:0x%pK flags:0x%x ret:%d",
			(void *)desc->fence, desc->flags, ret);
		return ret;
	}

	if (h_synx >> 32) {
		hwf_err(" fence handle:%llu would overflow new_h_synx", h_synx);
		(void)msm_hw_fence_wait_update_v2(client, &desc->fence,
						  &h_synx, NULL, 1, false);
		return -ENODEV;
	}

	*(u32 *)desc->handle = (u32)h_synx;

	return 0;
}

/*
 * synx_hwfence_import() -- ROM .text 0xc540, 588 bytes.
 *
 * params layout (all read by immediate offset in the ROM):
 *   +0x00 u32 type          (`ldr w8,[x21],#8` @0xc5a4, compared with 2)
 *   +0x08      inline descriptor {handle@+0, flags@+8, fence@+0x10}
 *              -- for type 2 the qword at +0x08 is instead a POINTER to the
 *                 0x18-byte descriptor array (`ldr x9,[x21]` @0xc5d8)
 *   +0x10 u32 num_fences    (only for type 2, `ldr w8,[x20,#0x10]` @0xc5c8)
 *
 *   0xc560  !session || IS_ERR || (type-0x400) > 0xbff || !params || IS_ERR
 *             -> "invalid session:0x%pK synx_id:%d params:0x%pK", -ENODEV
 *   0xc608  type != 2: import_indv(session->client, params+8)
 *   0xc5b0  type == 2: !array || IS_ERR(array) -> "invalid import arr
 *             client:0x%pK params:0x%pK num_fences:%u", -ENODEV
 *           num_fences == 0 -> same
 *   0xc5e4  for i < num_fences: import_indv(session->client, array + i*0x18)
 *             failure -> "importing fence[%u] 0x%pK failed ret:%d", return ret
 */
int synx_hwfence_import(struct synx_session *session, struct synx_import_params *params)
{
	void *desc, *client;
	u32 type, n, i;
	int ret;

	if (!session || IS_ERR(session) ||
	    (u32)(session->type - 0x400) > 0xbff || !params || IS_ERR(params)) {
		hwf_err(" invalid session:0x%pK synx_id:%d params:0x%pK",
			session, session ? (int)session->type : -1, params);
		return -ENODEV;
	}

	client = session->client;
	desc = (void *)((u64)params + 0x8);
	type = *(u32 *)params;

	if (type != 0x2)
		return synx_hwfence_import_indv(client, desc);

	ret = 0;
	n = *(u32 *)((u64)params + 0x10);
	if (!*(void **)desc || IS_ERR(*(void **)desc) || !n) {
		hwf_err(" invalid import arr client:0x%pK params:0x%pK num_fences:%u",
			client, params, n);
		return -ENODEV;
	}

	for (i = 0; i < n; i++) {
		void *d = (void *)((u64)*(void **)desc + (u64)i * 0x18);

		ret = synx_hwfence_import_indv(client, d);
		if (ret) {
			hwf_err(" importing fence[%u] 0x%pK failed ret:%d", i,
				*(void **)((u64)d + 0x10), ret);
			return ret;
		}
	}

	return 0;
}

/* ---- exports ------------------------------------------------------- */

EXPORT_SYMBOL(synx_hwfence_initialize);
EXPORT_SYMBOL(synx_hwfence_uninitialize);
EXPORT_SYMBOL(synx_hwfence_create);
EXPORT_SYMBOL(synx_hwfence_release);
EXPORT_SYMBOL(synx_hwfence_signal);
EXPORT_SYMBOL(synx_hwfence_recover);
EXPORT_SYMBOL(synx_hwfence_import);