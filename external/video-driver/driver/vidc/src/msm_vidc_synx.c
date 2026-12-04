// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2023 Qualcomm Innovation Center, Inc. All rights reserved.
 */

/*
 * ROM-faithful reconstruction for Meizu 21 (M2461).
 *
 * Evidence used, all taken from the ROM module (/work/rom_msm_video.ko):
 *
 *  1) The ROM module imports *no* synx_* and no msm_hw_fence_* symbol (0 of
 *     its 248 imports).  The synx / hw-fence backend of this file is absent
 *     from the ROM build: the backing calls were resolved by inline helpers
 *     that always report failure.  That is visible in the ROM text:
 *       msm_vidc_synx_fence_register   0x38324 100 B -> 0 or -EINVAL,
 *           logging "invalid synx fence session" on the -EINVAL path;
 *       msm_vidc_synx_fence_deregister 0x3838c  92 B -> 0 or 0,
 *           logging "failed to deregister synx fence";
 *       msm_vidc_synx_fence_create     0x383ec 488 B -> always NULL, after
 *           building the dma fence and destroying it again, because no hw
 *           fence can be created;
 *       msm_vidc_synx_fence_recover    0x388c8  84 B -> always logs
 *           "failed to recover synx fences for client id: %d";
 *       msm_vidc_synx_fence_release    0x38958 272 B -> logs
 *           "failed to destroy synx fence for %s" whenever fence->session
 *           is set, and never calls into synx.
 *     On this device the SUPPORTS_SYNX_FENCE capability is disabled in the
 *     DTB, so register() returns 0 at its first test and none of the bodies
 *     above is reachable at runtime.
 *
 *  2) get_synx_fence_ops() (0x382cc, 84 B) fills and returns a writable
 *     static object (get_synx_fence_ops.synx_ops, .bss+0x118, 56 B), it is
 *     not a const .rodata table - hence the "static struct + set + return"
 *     form kept below.
 *
 * Every log string in this file is byte-identical to the corresponding
 * .rodata.str1.1 blob in the ROM module (offset table in
 * 07-verify/REBUILD-msm_video-synx.md).  The one thing the disassembly
 * cannot pin down is the original expression of the always-failing hw-fence
 * backend; those spots are marked UNKNOWN in the report while the resulting
 * behaviour is exact.
 */

#include "msm_vidc_core.h"
#include "msm_vidc_internal.h"
#include "msm_vidc_fence.h"
#include "msm_vidc_synx.h"
#include "msm_vidc_debug.h"

static const char *msm_vidc_synx_dma_fence_get_driver_name(struct dma_fence *df)
{
	struct msm_vidc_fence *fence;

	if (df) {
		fence = container_of(df, struct msm_vidc_fence, dma_fence);
		return fence->name;
	}
	return "msm_vidc_synx_dma_fence_get_driver_name: invalid fence";
}

static const char *msm_vidc_synx_dma_fence_get_timeline_name(struct dma_fence *df)
{
	struct msm_vidc_fence *fence;

	if (df) {
		fence = container_of(df, struct msm_vidc_fence, dma_fence);
		return fence->name;
	}
	return "msm_vidc_synx_dma_fence_get_timeline_name: invalid fence";
}

static void msm_vidc_synx_fence_release(struct dma_fence *df)
{
	struct msm_vidc_fence *fence;

	if (!df) {
		d_vpr_e("%s: invalid dma fence\n", __func__);
		return;
	}

	fence = container_of(df, struct msm_vidc_fence, dma_fence);
	if (!fence) {
		d_vpr_e("%s: invalid fence\n", __func__);
		return;
	}
	d_vpr_l("%s: name %s\n", __func__, fence->name);

	/*
	 * ROM 0x38988..0x38a38: a non-NULL fence->session (+0xf0) only leads
	 * to an i_vpr_e(); there is no synx_* call in the ROM build.
	 */
	if (fence->session)
		d_vpr_e("%s: failed to destroy synx fence for %s\n",
			__func__, fence->name);

	vfree(fence);
}

static const struct dma_fence_ops msm_vidc_synx_dma_fence_ops = {
	.get_driver_name = msm_vidc_synx_dma_fence_get_driver_name,
	.get_timeline_name = msm_vidc_synx_dma_fence_get_timeline_name,
	.release = msm_vidc_synx_fence_release,
};

static struct msm_vidc_fence *msm_vidc_get_synx_fence_from_id(
	struct msm_vidc_inst *inst, u64 fence_id)
{
	struct msm_vidc_fence *fence, *dummy_fence;
	bool found = false;

	list_for_each_entry_safe(fence, dummy_fence, &inst->fence_list, list) {
		if (fence->fence_id == fence_id) {
			found = true;
			break;
		}
	}

	if (!found) {
		i_vpr_l(inst, "%s: no fence available for id: %u\n",
			__func__, fence_id);
		return NULL;
	}

	return fence;
}

static void msm_vidc_synx_fence_destroy(struct msm_vidc_inst *inst, u64 fence_id)
{
	struct msm_vidc_fence *fence;

	fence = msm_vidc_get_synx_fence_from_id(inst, fence_id);
	if (!fence)
		return;

	i_vpr_e(inst, "%s: fence %s\n", __func__, fence->name);
	list_del_init(&fence->list);

	dma_fence_set_error(&fence->dma_fence, -EINVAL);
	dma_fence_signal(&fence->dma_fence);
	dma_fence_put(&fence->dma_fence);
}

static int msm_vidc_synx_fence_register(struct msm_vidc_core *core)
{
	/*
	 * ROM 0x38324 (100 B): capability clear -> return 0.  Capability set
	 * -> log and return -EINVAL; there is no synx backend to initialise.
	 */
	if (!core->capabilities[SUPPORTS_SYNX_FENCE].value)
		return 0;

	d_vpr_e("%s: invalid synx fence session\n", __func__);
	return -EINVAL;
}

static int msm_vidc_synx_fence_deregister(struct msm_vidc_core *core)
{
	/*
	 * ROM 0x3838c (92 B): capability clear -> return 0.  Capability set
	 * -> log the (always failing) teardown and return 0.
	 */
	if (!core->capabilities[SUPPORTS_SYNX_FENCE].value)
		return 0;

	d_vpr_e("%s: failed to deregister synx fence\n", __func__);
	return 0;
}

static struct msm_vidc_fence *msm_vidc_synx_dma_fence_create(struct msm_vidc_inst *inst)
{
	struct msm_vidc_fence *fence = NULL;

	fence = vzalloc(sizeof(*fence));
	if (!fence) {
		i_vpr_e(inst, "%s: allocation failed\n", __func__);
		return NULL;
	}

	fence->fd = INVALID_FD;
	spin_lock_init(&fence->lock);
	dma_fence_init(&fence->dma_fence, &msm_vidc_synx_dma_fence_ops,
		&fence->lock, inst->fence_context.ctx_num,
		++inst->fence_context.seq_num);
	snprintf(fence->name, sizeof(fence->name), "synx %s: %llu",
		inst->fence_context.name, inst->fence_context.seq_num);

	fence->fence_id = fence->dma_fence.seqno;

	INIT_LIST_HEAD(&fence->list);
	list_add_tail(&fence->list, &inst->fence_list);

	return fence;
}

static struct msm_vidc_fence *msm_vidc_synx_fence_create(struct msm_vidc_inst *inst)
{
	struct msm_vidc_fence *fence = NULL;
	struct msm_vidc_core *core = NULL;

	core = inst->core;

	/* return if synx fence is not supported */
	if (!core->capabilities[SUPPORTS_SYNX_FENCE].value)
		return NULL;

	/* create dma fence */
	fence = msm_vidc_synx_dma_fence_create(inst);
	if (!fence) {
		i_vpr_e(inst, "%s: failed to create dma fence\n", __func__);
		return NULL;
	}
	i_vpr_l(inst, "%s: created %s\n", __func__, fence->name);

	if (!core->synx_fence_data.session) {
		i_vpr_e(inst, "%s: invalid synx fence session\n", __func__);
		goto destroy_dma_fence;
	}

	/*
	 * ROM 0x384c4..0x385d0: the dma fence cannot be promoted to a hw
	 * fence in this build (no synx backend), so creation always fails
	 * here and the dma fence is torn down.  UNKNOWN: original expression.
	 */
	i_vpr_e(inst, "%s: failed to create hw fence for %s",
		__func__, fence->name);

destroy_dma_fence:
	msm_vidc_synx_fence_destroy(inst, fence->fence_id);
	return NULL;
}

int msm_vidc_synx_fence_create_fd(struct msm_vidc_inst *inst,
	struct msm_vidc_fence *fence)
{
	int rc = 0;

	fence->fd = get_unused_fd_flags(0);
	if (fence->fd < 0) {
		i_vpr_e(inst, "%s: getting fd (%d) failed\n", __func__,
			fence->fd);
		rc = -EINVAL;
		goto err_fd;
	}
	fence->sync_file = sync_file_create(&fence->dma_fence);
	if (!fence->sync_file) {
		i_vpr_e(inst, "%s: sync_file_create failed\n", __func__);
		rc = -EINVAL;
		goto err_sync_file;
	}
	fd_install(fence->fd, fence->sync_file->file);

	i_vpr_l(inst, "%s: created fd %d for fence %s\n", __func__,
		fence->fd, fence->name);

	return 0;

err_sync_file:
	put_unused_fd(fence->fd);
err_fd:
	return rc;
}

static int msm_vidc_synx_fence_signal(struct msm_vidc_inst *inst, u64 fence_id)
{
	int rc = 0;
	struct msm_vidc_fence *fence;

	fence = msm_vidc_get_synx_fence_from_id(inst, fence_id);
	if (!fence) {
		i_vpr_e(inst, "%s: no fence available to signal with id: %u\n",
			__func__, fence_id);
		rc = -EINVAL;
		goto exit;
	}

	i_vpr_l(inst, "%s: fence %s\n", __func__, fence->name);
	list_del_init(&fence->list);

	dma_fence_signal(&fence->dma_fence);
	dma_fence_put(&fence->dma_fence);

exit:
	return rc;
}

static void msm_vidc_synx_fence_recover(struct msm_vidc_core *core)
{
	/*
	 * ROM 0x388c8 (84 B): no capability test, no synx_* call; the
	 * recovery always reports failure for the configured client id.
	 */
	d_vpr_e("%s: failed to recover synx fences for client id: %d",
		__func__, core->synx_fence_data.client_id);
}

const struct msm_vidc_fence_ops *get_synx_fence_ops(void)
{
	static struct msm_vidc_fence_ops synx_ops;

	synx_ops.fence_register      = msm_vidc_synx_fence_register;
	synx_ops.fence_deregister    = msm_vidc_synx_fence_deregister;
	synx_ops.fence_create        = msm_vidc_synx_fence_create;
	synx_ops.fence_create_fd     = msm_vidc_synx_fence_create_fd;
	synx_ops.fence_destroy       = msm_vidc_synx_fence_destroy;
	synx_ops.fence_signal        = msm_vidc_synx_fence_signal;
	synx_ops.fence_recover       = msm_vidc_synx_fence_recover;

	return &synx_ops;
}
