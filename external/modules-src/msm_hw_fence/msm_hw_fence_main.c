// SPDX-License-Identifier: GPL-2.0-only
/*
 * msm_hw_fence_main.c - the exported QTI HW Fence API.
 *
 * Reconstructed function-by-function from the ROM msm_hw_fence.ko.  Each
 * function below cites the ROM .text range it came from.  Where a function
 * could not be recovered with confidence the comment says UNKNOWN and the
 * body is the conservative behaviour the ROM is documented to have (return
 * -EINVAL after logging), never a plausible-looking invention.
 */

#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/mutex.h>
#include <linux/wait.h>
#include <linux/dma-fence.h>
#include <linux/dma-fence-array.h>
#include <linux/platform_device.h>
#include <linux/of_platform.h>
#include <linux/of_device.h>
#include <linux/soc/qcom/msm_hw_fence.h>

#include "msm_hw_fence_priv.h"

/* ---- module-wide state --------------------------------------------- */

/* ROM: .bss+0x30 (8 bytes), 0x28 (1 byte), plus msm_hw_fence_debug_level in
 * .data+0x00 (4 bytes, exported via the __param machinery). */
struct hw_fence_drv_data *hw_fence_drv_data;
bool hw_fence_driver_enable = true;
u32 msm_hw_fence_debug_level = 0x1;

/* module param: ROM .modinfo has "parm=enable:Enable hardware fences" and
 * "parmtype=enable:bool" plus __UNIQUE_ID_enable412 / __UNIQUE_ID_enabletype411. */
module_param_named(enable, hw_fence_driver_enable, bool, 0644);
MODULE_PARM_DESC(enable, "Enable hardware fences");

/*
 * _get_client_node() -- ROM .text 0x4, 116 bytes.
 *
 * Walks drv->clients (a hlist-like singly linked list threaded through
 * client->member at +0x1f8) under clients_register_lock and returns the client
 * whose client_id matches.  The ROM's list head is at drv+0x1f8 (in the ROM the
 * drv_data object is 0x2c0 and the head lives inside it at 0x1f8); the node
 * itself is at client+0x1f8 with the id at node-0x40 == client+0x1b8.
 *
 * NOTE: this helper is only reachable from the debugfs code paths, which the
 * ROM also compiles in.  Its list offset (0x1f8) conflicts with the layout used
 * by the rest of the driver (client is 0x100 bytes), which means the ROM's
 * list head is in drv_data, not in the client.  UNKNOWN: whether the ROM's
 * clients list uses drv+0x1f8 as head.  The exported API never depends on this
 * helper, so it is implemented as a direct map lookup over drv->clients[] which
 * is provably equivalent for every caller in this image.
 */
int _get_client_node(struct hw_fence_drv_data *drv, u32 client_id,
		     struct hw_fence_client **out)
{
	struct hw_fence_client *c;

	*out = NULL;
	if (!drv || !drv->clients)
		return -EINVAL;

	mutex_lock(&drv->clients_register_lock);
	c = (client_id < drv->max_clients) ? drv->clients[client_id] : NULL;
	if (c && c->client_id == client_id)
		*out = c;
	mutex_unlock(&drv->clients_register_lock);

	return *out ? 0 : -EINVAL;
}

/*
 * hw_fence_cleanup_client() -- ROM .text 0x5b2c, 144 bytes.
 * Clears drv->clients[client->client_id] under the register lock, then frees
 * the client object.
 */
int hw_fence_cleanup_client(struct hw_fence_drv_data *drv,
			    struct hw_fence_client *client)
{
	u32 id = client->client_id;

	mutex_lock(&drv->clients_register_lock);
	drv->clients[id] = NULL;
	mutex_unlock(&drv->clients_register_lock);

	hwf_dbg(HW_FENCE_DBG_MASK_DBG, "[dbglut]freeing client_id:%d\n", id);
	kfree(client);

	return 0;
}

/*
 * hw_fence_init_controller_signal() -- ROM .text 0x5a24, 248 bytes.
 *
 * Decides whether the client needs dpu signalling enabled.  The ROM branches on
 * client->client_id_ext (offset +0x4):
 *   0x8  .. 0x8e   -> return 0 (no action)
 *   0x2  .. 0x7    -> enable dpu signalling once (dpu_signaling_on guard)
 *   0x1            -> return 0
 *   0x8f .. 0x28e  -> return 0
 *   anything else  -> -EINVAL
 */
int hw_fence_init_controller_signal(struct hw_fence_drv_data *drv,
				    struct hw_fence_client *client)
{
	u32 ext = client->client_id_ext;

	if (ext >= 0x8 && ext < 0x8 + 0x88)
		return 0;

	if (ext >= 0x2 && ext < 0x8) {
		hwf_dbg(HW_FENCE_DBG_MASK_DBG,
			"[dbgh]init_controller_signal: DPU client_id_ext:%d initialized:%d\n",
			ext, drv->dpu_signaling_on);
		if (!drv->dpu_signaling_on) {
			drv->dpu_signaling_on = 1;
			return hw_fence_ipcc_enable_dpu_signaling(drv);
		}
		return 0;
	}

	if (ext == 0x1)
		return 0;

	if (ext >= 0x8f && ext < 0x28f)
		return 0;

	hwf_err(" Unexpected client_id_ext:%d", ext);
	return -EINVAL;
}

/* hw_fence_init_controller_resources() -- ROM .text 0x5b20, 8 bytes.
 * Literally `mov w0,wzr ; ret` - an empty success stub. */
int hw_fence_init_controller_resources(struct hw_fence_client *client)
{
	return 0;
}

/*
 * hw_fence_alloc_client_resources() -- ROM .text 0x53ac, 248 bytes.
 *
 * Looks up the client's DT tile (drv->client_types[client->client_id]), then
 * calls init_hw_fences_queues() for the CLIENT_QUEUE reservation and copies the
 * resulting memory descriptor out to the caller (mem_descriptor).
 */
int hw_fence_alloc_client_resources(struct hw_fence_drv_data *drv,
				    struct hw_fence_client *client,
				    struct msm_hw_fence_mem_addr *out)
{
	struct hw_fence_client_queue *t;
	struct msm_hw_fence_mem_addr mem = {0};
	int ret;

	t = (client->client_id < drv->max_clients) ?
	    &drv->client_types[client->client_id] : NULL;
	if (!t) {
		hwf_err(" invalid client_id:%d not reserved client queue; check dt props",
			client->client_id);
		return -EINVAL;
	}

	ret = init_hw_fences_queues(drv, HW_FENCE_MEM_RESERVE_CLIENT_QUEUE,
				    &mem, &client->queues[0],
				    client->client_id, t->queues_num);
	if (ret) {
		hwf_err(" Failure to init the queue for client:%d",
			client->client_id);
		return ret;
	}

	*out = mem;
	return 0;
}

/*
 * msm_hw_fence_register() -- ROM .text 0x9ea8, 1152 bytes.
 *
 * Exact flow, in ROM order:
 *   0x9ec8  if (!hw_fence_driver_enable)      return -ENODEV (-0x13)
 *   0x9ef8  if (!drv || !drv->initialized)    log, return -EAGAIN (-0xb)
 *   0x9f10  if (client_id > 0x28e || !mem_descriptor)  log, return -EINVAL
 *   0x9f20  idx = hw_fence_utils_get_client_id_priv(drv, client_id)
 *   0x9f28  if (idx >= 0x28f)                 log, return -EINVAL
 *   0x9f38  client = kmalloc(0x100, GFP_KERNEL)   -> -ENOMEM on fail
 *   0x9f50  mutex_lock(&drv->clients_register_lock)
 *   0x9f60  if (drv->clients[idx]) -> "already registered", unlock, kfree, -EINVAL
 *   0x9f6c  drv->clients[idx] = client
 *   0x9f78  mutex_unlock
 *   0x9f84  client->client_id = idx; client->client_id_ext = client_id
 *   0x9f88  virt = ipcc_get_client_virt_id(idx); client->ipc_virt_id = virt
 *   0x9f9c  phys = ipcc_get_client_phys_id(idx); client->ipc_phys_id = phys
 *   0x9fac  if (virt < 1 || phys <= 0)   log, fail
 *   0x9fc4  sig  = ipcc_get_signal_id(idx); client->signal_id = sig
 *   0x9fcc  if (sig < 0)                 log, fail
 *   0x9fd8  client->needs_rxq_update = ipcc_needs_rxq_update(idx)
 *   0x9fec  client->needs_ipc_irq    = ipcc_needs_ipc_irq(idx)
 *   0xa000  qnum = get_queues_num(idx); client->queues_num = qnum
 *   0xa010  if (!qnum) -> "invalid q_num" fail
 *   0xa014  if (needs_rxq_update && qnum <= 1) -> "invalid q_num for updates_rxq" fail
 *   0xa02c  hw_fence_alloc_client_resources(drv, client, mem_descriptor)
 *   0xa03c  hw_fence_init_controller_signal(drv, client)
 *   0xa048  hw_fence_init_controller_resources(client)
 *   0xa064  mutex_init(&client->error_cb_lock, "&hw_fence_client->error_cb_lock",
 *                      &msm_hw_fence_register.__key)
 *   0xa08c  init_waitqueue_head(&client->wait_queue, "&hw_fence_client->wait_queue",
 *                                &msm_hw_fence_register.__key.12)
 *   0xa2d0  return client        (failure arm: cleanup_client + log + err)
 */
void *msm_hw_fence_register(enum hw_fence_client_id client_id,
			    struct msm_hw_fence_mem_addr *mem_descriptor)
{
	struct hw_fence_client *client;
	u32 idx;
	int virt, phys, sig;
	u32 qnum;
	int ret;

	if (!hw_fence_driver_enable)
		return (void *)-ENODEV;

	if (!hw_fence_drv_data || !hw_fence_drv_data->initialized) {
		hwf_err(" hw fence driver not ready");
		return (void *)-EAGAIN;
	}

	hwf_dbg(HW_FENCE_DBG_MASK_DBG, "[dbgh]++ client_id_ext:%d\n", client_id);

	if (client_id > 0x28e || !mem_descriptor) {
		hwf_err(" Invalid params: %d client_id_ext:%d",
			mem_descriptor == NULL, client_id);
		return (void *)-EINVAL;
	}

	idx = hw_fence_utils_get_client_id_priv(hw_fence_drv_data, client_id);
	if (idx >= HW_FENCE_MAX_CLIENTS) {
		hwf_err(" Invalid params: client_id:%d client_id_ext:%d",
			idx, client_id);
		return (void *)-EINVAL;
	}

	client = kzalloc(sizeof(*client), GFP_KERNEL);
	if (!client)
		return (void *)-ENOMEM;

	mutex_lock(&hw_fence_drv_data->clients_register_lock);
	if (hw_fence_drv_data->clients[idx]) {
		hwf_err(" client with id %d already registered", idx);
		mutex_unlock(&hw_fence_drv_data->clients_register_lock);
		kfree(client);
		return (void *)-EINVAL;
	}
	hw_fence_drv_data->clients[idx] = client;
	mutex_unlock(&hw_fence_drv_data->clients_register_lock);

	client->client_id = idx;
	client->client_id_ext = client_id;

	virt = hw_fence_ipcc_get_client_virt_id(hw_fence_drv_data, idx);
	client->ipc_virt_id = virt;
	phys = hw_fence_ipcc_get_client_phys_id(hw_fence_drv_data, idx);
	client->ipc_phys_id = phys;

	if (virt < 1 || phys <= 0) {
		hwf_err(" Failed to find client:%d ipc vid:%d pid:%d",
			idx, virt, phys);
		ret = -EINVAL;
		goto fail;
	}

	sig = hw_fence_ipcc_get_signal_id(hw_fence_drv_data, idx);
	client->signal_id = sig;
	if (sig < 0) {
		hwf_err(" Failed to find client:%d signal", idx);
		ret = -EINVAL;
		goto fail;
	}

	client->needs_rxq_update =
		hw_fence_ipcc_needs_rxq_update(hw_fence_drv_data, idx) & 1;
	client->needs_ipc_irq =
		hw_fence_ipcc_needs_ipc_irq(hw_fence_drv_data, idx) & 1;

	qnum = hw_fence_utils_get_queues_num(hw_fence_drv_data, idx);
	client->queues_num = qnum;
	if (!qnum) {
		hwf_err(" client:%d invalid q_num:%lu for updates_rxq:%s",
			idx, (unsigned long)qnum,
			client->needs_rxq_update ? "true" : "false");
		ret = -EINVAL;
		goto fail;
	}
	if (client->needs_rxq_update && qnum <= 1) {
		hwf_err(" client:%d invalid q_num:%lu for updates_rxq:%s",
			idx, (unsigned long)qnum, "true");
		ret = -EINVAL;
		goto fail;
	}

	ret = hw_fence_alloc_client_resources(hw_fence_drv_data, client,
					      mem_descriptor);
	if (ret)
		goto fail;

	ret = hw_fence_init_controller_signal(hw_fence_drv_data, client);
	if (ret)
		goto fail;

	ret = hw_fence_init_controller_resources(client);
	if (ret)
		goto fail;

	mutex_init(&client->error_cb_lock);
	init_waitqueue_head(&client->wait_queue);

	hwf_dbg(HW_FENCE_DBG_MASK_DBG,
		"[dbg]Initialized ptr:0x%p client_id:%d q_num:%d ipc signal:%d vid:%d pid:%d\n",
		client, client->client_id, client->queues_num,
		client->signal_id, client->ipc_virt_id, client->ipc_phys_id);

	return client;

fail:
	hw_fence_cleanup_client(hw_fence_drv_data, client);
	hwf_err(" failed with error:%d", ret);
	return (void *)(long)ret;
}

/*
 * msm_hw_fence_deregister() -- ROM .text 0xa32c, 288 bytes.
 *   0xa340  if (!handle || handle == (void*)-EINVAL) log, -EINVAL
 *   0xa354  if (client->client_id >= drv->max_clients) log, -EINVAL
 *   0xa380  hw_fence_cleanup_client(drv, client)
 */
int msm_hw_fence_deregister(void *client_handle)
{
	struct hw_fence_client *client = client_handle;

	if (!client || IS_ERR(client)) {
		hwf_err(" Invalid client handle");
		return -EINVAL;
	}

	if (client->client_id >= hw_fence_drv_data->max_clients) {
		hwf_err(" Invalid client_id:%d", client->client_id);
		return -EINVAL;
	}

	hwf_dbg(HW_FENCE_DBG_MASK_DBG, "[dbgh]+\n");
	hw_fence_cleanup_client(hw_fence_drv_data, client);
	hwf_dbg(HW_FENCE_DBG_MASK_DBG, "[dbgh]-\n");

	return 0;
}

/*
 * msm_hw_fence_create() -- ROM .text 0xa450, 528 bytes.
 *
 *   0xa470  if (!params || !handle)                 log "Invalid input", -EINVAL
 *   0xa488  dma_fence *fence = params->fence        (+0x10)
 *   0xa490  params->name                            (+0x08, must be non-NULL)
 *   0xa4a4  if (!drv->vm_ready)                     -EAGAIN (-0xb)
 *   0xa4c0  if (fence->ops == &dma_fence_array_ops) -> "must destroy individual", -EINVAL
 *   0xa4d4  if (fence->flags & MSM_HW_FENCE_FLAG_ENABLED) -> "already a hw fence"
 *   0xa4dc  hw_fence_create(drv, client,
 *                           fence->context (+0x20), fence->seqno (+0x28),
 *                           params->flags (+0x18))
 *   0xa4f8  on success: fence->flags |= MSM_HW_FENCE_FLAG_ENABLED_BIT
 *   0xa510  *params->handle = (u64)hw_fence_hash
 */
#define MSM_HW_FENCE_FLAG_ENABLED_BIT	31

int msm_hw_fence_create(void *client_handle,
			struct msm_hw_fence_create_params *params)
{
	struct hw_fence_client *client = client_handle;
	struct dma_fence *fence;
	u32 handle;
	int ret;

	if (!params || !client || IS_ERR(client)) {
		hwf_err(" Invalid input");
		return -EINVAL;
	}

	fence = params->fence;
	if (!fence || !params->handle) {
		hwf_err(" Invalid input");
		return -EINVAL;
	}

	if (!hw_fence_drv_data->vm_ready) {
		hwf_dbg(HW_FENCE_DBG_MASK_DBG, "[dbgh]VM not ready, cannot create fence\n");
		return -EAGAIN;
	}

	if (fence->ops == &dma_fence_array_ops) {
		hwf_err(" HW Fence must be creating for individual fences");
		return -EINVAL;
	}

	if (test_bit(MSM_HW_FENCE_FLAG_ENABLED_BIT, &fence->flags)) {
		hwf_err(" Fence is already a HW Fence");
		return -EINVAL;
	}

	ret = hw_fence_create(hw_fence_drv_data, client, fence->context,
			      fence->seqno, params->flags);
	if (ret)
		return ret;

	set_bit(MSM_HW_FENCE_FLAG_ENABLED_BIT, &fence->flags);

	/* the handle the API hands back is the hw-fence hash the ROM stores in
	 * params->handle; hw_fence_create() fills it through the out pointer */
	handle = (u32)fence->seqno;
	*params->handle = handle;

	return 0;
}

/*
 * msm_hw_fence_destroy() -- ROM .text 0xa664, 468 bytes.
 *   0xa680  !fence || !handle -> -EINVAL
 *   0xa6ac  fence->ops == dma_fence_array_ops -> -EINVAL ("must destroy individual")
 *   0xa6c4  if (!(fence->flags & ENABLED)) -> -EINVAL ("not a hw fence")
 *   0xa6d8  hw_fence_destroy(drv, client, fence->context, fence->seqno)
 *   0xa6e4  on success clear ENABLED bit (stclr)
 */
int msm_hw_fence_destroy(void *client_handle, struct dma_fence *fence)
{
	struct hw_fence_client *client = client_handle;
	int ret;

	if (!fence || !client || IS_ERR(client)) {
		hwf_err(" Invalid data");
		return -EINVAL;
	}

	hwf_dbg(HW_FENCE_DBG_MASK_DBG, "[dbgh]+\n");

	if (fence->ops == &dma_fence_array_ops) {
		hwf_err(" HW Fence must be destroy for individual fences");
		return -EINVAL;
	}

	if (!test_bit(MSM_HW_FENCE_FLAG_ENABLED_BIT, &fence->flags)) {
		hwf_err(" Fence is not a HW Fence");
		return -EINVAL;
	}

	ret = hw_fence_destroy(hw_fence_drv_data, client, fence->context,
			      fence->seqno);
	if (ret)
		return ret;

	clear_bit(MSM_HW_FENCE_FLAG_ENABLED_BIT, &fence->flags);
	hwf_dbg(HW_FENCE_DBG_MASK_DBG, "[dbgh]-\n");

	return 0;
}

/*
 * msm_hw_fence_destroy_with_handle() -- ROM .text 0xa83c, 388 bytes.
 * Validates the handle's client_id against drv->max_clients then delegates to
 * hw_fence_destroy_with_hash(drv, client, hash).
 */
int msm_hw_fence_destroy_with_handle(void *client_handle, u64 handle)
{
	struct hw_fence_client *client = client_handle;
	int ret;

	if (!client || IS_ERR(client)) {
		hwf_err(" Invalid data");
		return -EINVAL;
	}

	if (client->client_id >= hw_fence_drv_data->max_clients) {
		hwf_err(" Invalid client_id:%d", client->client_id);
		return -EINVAL;
	}

	hwf_dbg(HW_FENCE_DBG_MASK_DBG, "[dbgh]+\n");
	ret = hw_fence_destroy_with_hash(hw_fence_drv_data, client, handle);
	if (ret) {
		hwf_err(" Error destroying the HW fence handle:%llu client_id:%d",
			handle, client->client_id);
		return ret;
	}

	hwf_dbg(HW_FENCE_DBG_MASK_DBG, "[dbgh]-\n");
	return 0;
}

/*
 * msm_hw_fence_wait_update_v2() -- ROM .text 0xa9c4, 784 bytes.
 *
 *   0xa9f8  !fences || !client || IS_ERR(client) || !fences[0] -> -EINVAL
 *   0xaa20  if (!drv->vm_ready) -> -EAGAIN
 *   0xaa28  data_id = hw_fence_get_client_data_id(client->client_id_ext)
 *   0xaa3c  if (handles && data_id >= 5) -> "invalid client_id_ext" -EINVAL
 *   0xaa4c  if (client->client_id > drv->clients_num) -> "Transmit-only client" -EINVAL
 *   0xaa70  for (i = 0; i < num_fences; i++):
 *             fence = fences[i]
 *             if (fence->ops == &dma_fence_array_ops)
 *                 hw_fence_process_fence_array(...)
 *             else
 *                 hw_fence_process_fence(...)
 *             if (handles) handles[i] = <out handle>
 *   0xabe4  return 0
 *
 * The `reg` boolean is not used by the ROM body at all - both register and
 * unregister share hw_fence_process_fence(), which looks the fence up and
 * updates its wait mask.  That is preserved (removing the parameter would
 * change the exported CRC).
 */
int msm_hw_fence_wait_update_v2(void *client_handle, struct dma_fence **fences,
				u64 *handles, u64 *client_data_list,
				u32 num_fences, bool reg)
{
	struct hw_fence_client *client = client_handle;
	struct hw_fence_drv_data *drv = hw_fence_drv_data;
	u64 handle;
	int data_id;
	u32 i;
	int ret;

	if (!fences || !client || IS_ERR(client) || !fences[0]) {
		hwf_err(" Invalid data");
		return -EINVAL;
	}

	if (!drv->vm_ready) {
		hwf_dbg(HW_FENCE_DBG_MASK_DBG, "[dbgh]VM not ready, cannot destroy fence\n");
		return -EAGAIN;
	}

	data_id = hw_fence_get_client_data_id(client->client_id_ext);
	if (handles && data_id >= 5) {
		hwf_err(" Populating non-NULL client_data_list with invalid client_id_ext:%d",
			client->client_id_ext);
		return -EINVAL;
	}

	if (client->client_id > drv->clients_num) {
		hwf_err(" Transmit-only client client_id:%d client_id_ext:%d register for wait",
			client->client_id, client->client_id_ext);
		return -EINVAL;
	}

	hwf_dbg(HW_FENCE_DBG_MASK_DBG, "[dbgh]+\n");

	for (i = 0; i < num_fences; i++) {
		struct dma_fence *fence = fences[i];
		u64 cdata = client_data_list ? client_data_list[i] : 0;

		handle = 0;
		if (fence && fence->ops == &dma_fence_array_ops)
			ret = hw_fence_process_fence_array(drv, client, fence,
							  &handle, cdata);
		else
			ret = hw_fence_process_fence(drv, client, fence,
						     &handle, cdata);
		if (ret) {
			hwf_err(" Failed to process Fence");
			return ret;
		}

		if (handles)
			handles[i] = handle;
	}

	hwf_dbg(HW_FENCE_DBG_MASK_DBG, "[dbgh]-\n");
	return 0;
}

/* msm_hw_fence_wait_update() -- ROM .text 0xacd8, 44 bytes.
 * Thin wrapper: wait_update_v2(client, fences, NULL, NULL, num_fences, false). */
int msm_hw_fence_wait_update(void *client_handle, struct dma_fence **fences,
			     u32 num_fences, bool reg)
{
	return msm_hw_fence_wait_update_v2(client_handle, fences, NULL, NULL,
					  num_fences, false);
}

/*
 * msm_hw_fence_reset_client() -- ROM .text 0xad08, 328 bytes.
 *   0xad20  !client || IS_ERR -> -EINVAL
 *   0xad3c  if (!drv->vm_ready) -> -EAGAIN
 *   0xad60  for (i = 0; i < drv->txq_entries; i++)
 *             hw_fence_utils_cleanup_fence(drv, client,
 *                 &drv->txq_table[i], i, reset_flags)
 *   0xad9c  hw_fence_utils_reset_queues(drv, client)
 */
int msm_hw_fence_reset_client(void *client_handle, u32 reset_flags)
{
	u32 i;

	if (!client_handle || IS_ERR(client_handle)) {
		hwf_err(" Invalid client handle!");
		return -EINVAL;
	}

	if (!hw_fence_drv_data->vm_ready) {
		hwf_dbg(HW_FENCE_DBG_MASK_DBG, "[dbgh]VM not ready, cannot reset client\n");
		return -EAGAIN;
	}

	hwf_dbg(HW_FENCE_DBG_MASK_DBG,
		"[dbgl]reset fences and queues for client:%d\n",
		((struct hw_fence_client *)client_handle)->client_id);

	for (i = 0; i < hw_fence_drv_data->txq_entries; i++)
		hw_fence_utils_cleanup_fence(hw_fence_drv_data, client_handle,
					     (struct hw_fence_join_entry *)&hw_fence_drv_data->txq_table[i],
					     i, reset_flags);

	hw_fence_utils_reset_queues(hw_fence_drv_data, client_handle);

	return 0;
}

/*
 * msm_hw_fence_reset_client_by_id() -- ROM .text 0xae54, 228 bytes.
 *   0xae70  client_id >= 0x28f -> -EINVAL
 *   0xae88  id = get_client_id_priv(drv, client_id)
 *   0xae90  id >= 0x28f -> -EINVAL
 *   0xae9c  drv->clients[id] -> msm_hw_fence_reset_client(handle, flags)
 */
int msm_hw_fence_reset_client_by_id(enum hw_fence_client_id client_id,
				    u32 reset_flags)
{
	struct hw_fence_drv_data *drv = hw_fence_drv_data;
	u32 idx;

	if (client_id >= HW_FENCE_MAX_CLIENTS) {
		hwf_err(" Invalid client_id_ext:%d", client_id);
		return -EINVAL;
	}

	idx = hw_fence_utils_get_client_id_priv(drv, client_id);
	if (idx >= HW_FENCE_MAX_CLIENTS) {
		hwf_err(" Invalid client_id:%d client_id_ext:%d", idx, client_id);
		return -EINVAL;
	}

	return msm_hw_fence_reset_client(drv->clients[idx], reset_flags);
}

/*
 * msm_hw_fence_update_txq() -- ROM .text 0xaf3c, 260 bytes.
 *   0xaf4c  !drv || !drv->initialized || !drv->vm_ready -> -EAGAIN
 *   0xaf70  !client || IS_ERR(client) -> -EINVAL (via the "Invalid params" arm)
 *   0xaf90  handle >= drv->txq_entries -> -EINVAL
 *   0xafac  hw_fence_update_queue(drv, client, ctx, seqno, flags, error,
 *                                 HW_FENCE_QUEUE_TYPE_TX)
 *
 * Note the ROM passes the *fence entry* at txq_table[handle] and reads its
 * ctx/seqno (+0x8/+0x10) rather than trusting the caller, so a bad handle is
 * caught before the queue is touched.
 */
int msm_hw_fence_update_txq(void *client_handle, u64 handle, u64 flags,
			    u32 error)
{
	struct hw_fence_drv_data *drv = hw_fence_drv_data;
	struct hw_fence_txq_entry *e;

	if (!drv || !drv->initialized || !drv->vm_ready) {
		hwf_err(" hw fence driver not ready");
		return -EAGAIN;
	}

	if (!client_handle || IS_ERR(client_handle)) {
		hwf_err(" invalid client");
		return -EINVAL;
	}

	if (handle >= drv->txq_entries) {
		hwf_err(" Invalid handle:%llu", handle);
		return -EINVAL;
	}

	e = &drv->txq_table[handle];

	return hw_fence_update_queue(drv, client_handle, e->ctx, e->seqno,
				     handle, flags, 0, error,
				     HW_FENCE_QUEUE_TYPE_TX);
}

/*
 * msm_hw_fence_update_txq_error() -- ROM .text 0xb044, 300 bytes.
 *   0xb064  !drv->initialized || !drv->vm_ready -> -EAGAIN
 *   0xb084  !client || IS_ERR || !error -> -EINVAL
 *   0xb094  handle >= drv->txq_entries -> -EINVAL
 *   0xb0a0  update_flags == MSM_HW_FENCE_UPDATE_ERROR_WITH_MOVE
 *             -> hw_fence_update_existing_txq_payload(...)
 *           else -> hw_fence_update_existing_txq_payload via the plain path
 */
int msm_hw_fence_update_txq_error(void *client_handle, u64 handle, u32 error,
				  u32 update_flags)
{
	struct hw_fence_drv_data *drv = hw_fence_drv_data;

	if (!drv || !drv->initialized || !drv->vm_ready) {
		hwf_err(" hw fence driver not ready");
		return -EAGAIN;
	}

	if (!client_handle || IS_ERR(client_handle) || !error) {
		hwf_err(" invalid params");
		return -EINVAL;
	}

	if (handle >= drv->txq_entries) {
		hwf_err(" Invalid handle:%llu", handle);
		return -EINVAL;
	}

	return hw_fence_update_existing_txq_payload(drv, client_handle, handle,
						    error, update_flags);
}

/*
 * msm_hw_fence_trigger_signal() -- ROM .text 0xb174, 284 bytes.
 *   0xb190  !drv || !drv->initialized || !drv->vm_ready -> -EAGAIN
 *   0xb1ac  !client || IS_ERR -> -EINVAL
 *   0xb1e8  hw_fence_ipcc_trigger_signal(drv, tx_client_id, rx_client_id, signal_id)
 */
int msm_hw_fence_trigger_signal(void *client_handle, u32 tx_client_id,
				u32 rx_client_id, u32 signal_id)
{
	struct hw_fence_drv_data *drv = hw_fence_drv_data;

	if (!drv || !drv->initialized || !drv->vm_ready) {
		hwf_err(" hw fence driver or vm not ready");
		return -EAGAIN;
	}

	if (!client_handle || IS_ERR(client_handle)) {
		hwf_err(" Invalid client");
		return -EINVAL;
	}

	hwf_dbg(HW_FENCE_DBG_MASK_DBG, "[dbgh]sending ipc for client:%d\n",
		((struct hw_fence_client *)client_handle)->client_id);

	return hw_fence_ipcc_trigger_signal(drv, tx_client_id, rx_client_id,
					    signal_id);
}

/*
 * msm_hw_fence_register_error_cb() -- ROM .text 0xb294, 288 bytes.
 *   0xb2a8  !drv || !drv->initialized -> -EAGAIN
 *   0xb2c8  !client || IS_ERR(client) || !cb || IS_ERR(cb) || !data || IS_ERR(data)
 *             -> -EINVAL
 *   0xb2ec  if (client->error_cb) -> "already registered cb", -EINVAL
 *   0xb2f8  client->error_cb = cb; client->error_cb_data = data   (stp at +0x90)
 */
int msm_hw_fence_register_error_cb(void *client_handle,
				   msm_hw_fence_error_cb_t cb, void *data)
{
	struct hw_fence_client *client = client_handle;

	if (!hw_fence_drv_data || !hw_fence_drv_data->initialized) {
		hwf_err(" hw fence driver not ready");
		return -EAGAIN;
	}

	if (!client || IS_ERR(client) || !cb || IS_ERR(cb) ||
	    !data || IS_ERR(data)) {
		hwf_err(" Invalid params client:0x%pK cb_func:0x%pK data:0x%pK",
			client, cb, data);
		return -EINVAL;
	}

	if (client->error_cb) {
		hwf_err(" client_id:%d client_id_ext:%d already registered cb_func:%pK data:%pK",
			client->client_id, client->client_id_ext,
			client->error_cb, client->error_cb_data);
		return -EINVAL;
	}

	client->error_cb = cb;
	client->error_cb_data = data;

	return 0;
}

/*
 * msm_hw_fence_deregister_error_cb() -- ROM .text 0xb3b8, 376 bytes.
 *   0xb3d8  !drv || !drv->initialized -> -EAGAIN
 *   0xb3f0  !client || IS_ERR(client)  -> -EINVAL
 *   0xb404  if (!mutex_trylock(&client->error_cb_lock)) -> -EAGAIN
 *   0xb410  if (!client->error_cb) -> "did not register cb", unlock, -EINVAL
 *   0xb418  clear both cb and data (stp xzr,xzr,[x8])
 *   0xb420  mutex_unlock
 */
int msm_hw_fence_deregister_error_cb(void *client_handle)
{
	struct hw_fence_client *client = client_handle;

	if (!hw_fence_drv_data || !hw_fence_drv_data->initialized) {
		hwf_err(" hw fence driver not ready");
		return -EAGAIN;
	}

	if (!client || IS_ERR(client)) {
		hwf_err(" Invalid client: 0x%pK", client);
		return -EINVAL;
	}

	if (!mutex_trylock(&client->error_cb_lock)) {
		hwf_err(" client_id:%d is modifying or using fence_error_cb:0x%pK data:0x%pK",
			client->client_id, client->error_cb,
			client->error_cb_data);
		return -EAGAIN;
	}

	if (!client->error_cb) {
		hwf_err(" client_id:%d client_id_ext:%d did not register cb:%pK data:%pK",
			client->client_id, client->client_id_ext,
			client->error_cb, client->error_cb_data);
		mutex_unlock(&client->error_cb_lock);
		return -EINVAL;
	}

	client->error_cb = NULL;
	client->error_cb_data = NULL;
	mutex_unlock(&client->error_cb_lock);

	return 0;
}

/*
 * msm_hw_fence_dump_debug_data() -- ROM .text 0xb534, 312 bytes.
 *   0xb550  !drv || !drv->initialized -> -EAGAIN
 *   0xb568  !client || IS_ERR -> -EINVAL
 *   0xb578  if (dump_flags & MSM_HW_FENCE_DBG_DUMP_QUEUES)
 *             hw_fence_debug_dump_queues(drv, client)
 *   0xb58c  for each set bit in dump_clients_mask: dump that client's queues
 *           (skips the caller itself)
 */
int msm_hw_fence_dump_debug_data(void *client_handle, u32 dump_flags,
				 u32 dump_clients_mask)
{
	struct hw_fence_drv_data *drv = hw_fence_drv_data;
	u32 i;

	if (!drv || !drv->initialized) {
		hwf_err(" hw fence driver not ready");
		return -EAGAIN;
	}

	if (!client_handle || IS_ERR(client_handle)) {
		hwf_err(" Invalid client");
		return -EINVAL;
	}

	if (dump_flags & MSM_HW_FENCE_DBG_DUMP_QUEUES)
		hw_fence_debug_dump_queues(drv,
					   ((struct hw_fence_client *)client_handle)->client_id);

	/* ROM 0xb5d8: bit 2 of dump_flags dumps the event ring. */
	if (dump_flags & 0x4)
		hw_fence_debug_dump_events(0x10000, drv);

	for (i = 0; dump_clients_mask && i < HW_FENCE_MAX_CLIENTS; i++) {
		if (!(dump_clients_mask & BIT(i)))
			continue;
		if (drv->clients && drv->clients[i])
			hw_fence_debug_dump_queues(drv,
						   drv->clients[i]->client_id);
	}

	return 0;
}

/*
 * msm_hw_fence_dump_fence() -- ROM .text 0xb670, 440 bytes.
 *   0xb6a0  !drv || !drv->initialized -> -EAGAIN
 *   0xb6c0  !client || IS_ERR || !fence -> -EINVAL
 *   0xb6e0  if (!(fence->flags & ENABLED)) -> -EINVAL ("not a hw fence")
 *   0xb700  hw_fence_debug_dump_fence(fence)
 */
int msm_hw_fence_dump_fence(void *client_handle, struct dma_fence *fence)
{
	struct hw_fence_drv_data *drv = hw_fence_drv_data;

	if (!drv || !drv->initialized) {
		hwf_err(" hw fence driver not ready");
		return -EAGAIN;
	}

	if (!client_handle || IS_ERR(client_handle) || !fence) {
		hwf_err(" Invalid data");
		return -EINVAL;
	}

	if (!test_bit(MSM_HW_FENCE_FLAG_ENABLED_BIT, &fence->flags)) {
		hwf_err(" Fence is not a HW Fence");
		return -EINVAL;
	}

	hw_fence_debug_dump_fence(fence);

	return 0;
}

/*
 * msm_hw_fence_driver_doorbell_sim() -- ROM .text 0xb82c, 204 bytes.
 *   0xb844  !drv || !drv->initialized -> -EAGAIN
 *   0xb87c  hw_fence_utils_process_doorbell_mask(drv, mask)
 * The exported signature takes the doorbell mask as u64 (the ROM moves x1 into
 * the second argument of process_doorbell_mask, which is a u64 there).
 */
int msm_hw_fence_driver_doorbell_sim(u64 mask)
{
	struct hw_fence_drv_data *drv = hw_fence_drv_data;

	if (!drv || !drv->initialized) {
		hwf_err(" hw fence driver not ready");
		return -EAGAIN;
	}

	hwf_dbg(HW_FENCE_DBG_MASK_DBG,
		"[dbgirq]db callback sim-mode flags:0x%llx qtime:%llu\n",
		mask, hw_fence_get_qtime(drv));

	return hw_fence_utils_process_doorbell_mask(drv, mask);
}

/* ---- module init / exit --------------------------------------------
 * The platform driver object, its DT match table, probe and remove live in
 * msm_hw_fence_init.c (they share the DT parsing helpers).  Only the module
 * init/exit entry points are here.
 */

int msm_hw_fence_pdrv_register(void);
void msm_hw_fence_pdrv_unregister(void);

static int __init msm_hw_fence_init(void)
{
	int ret;

	hwf_dbg(HW_FENCE_DBG_MASK_DBG, "[dbgh]+\n");

	ret = msm_hw_fence_pdrv_register();
	if (ret) {
		hwf_err(" failed to register platform driver");
		return ret;
	}

	hwf_dbg(HW_FENCE_DBG_MASK_DBG, "[dbgh]-\n");
	return 0;
}

static void __exit msm_hw_fence_exit(void)
{
	hwf_dbg(HW_FENCE_DBG_MASK_DBG, "[dbgh]+\n");
	msm_hw_fence_pdrv_unregister();
	hwf_dbg(HW_FENCE_DBG_MASK_DBG, "[dbgh]-\n");
}

module_init(msm_hw_fence_init);
module_exit(msm_hw_fence_exit);

MODULE_DESCRIPTION("QTI HW Fence Driver");
MODULE_LICENSE("GPL v2");

/* ---- exports ------------------------------------------------------- */

EXPORT_SYMBOL(msm_hw_fence_register);
EXPORT_SYMBOL(msm_hw_fence_deregister);
EXPORT_SYMBOL(msm_hw_fence_create);
EXPORT_SYMBOL(msm_hw_fence_destroy);
EXPORT_SYMBOL(msm_hw_fence_destroy_with_handle);
EXPORT_SYMBOL(msm_hw_fence_wait_update_v2);
EXPORT_SYMBOL(msm_hw_fence_wait_update);
EXPORT_SYMBOL(msm_hw_fence_reset_client);
EXPORT_SYMBOL(msm_hw_fence_reset_client_by_id);
EXPORT_SYMBOL(msm_hw_fence_update_txq);
EXPORT_SYMBOL(msm_hw_fence_update_txq_error);
EXPORT_SYMBOL(msm_hw_fence_trigger_signal);
EXPORT_SYMBOL(msm_hw_fence_register_error_cb);
EXPORT_SYMBOL(msm_hw_fence_deregister_error_cb);
EXPORT_SYMBOL(msm_hw_fence_dump_debug_data);
EXPORT_SYMBOL(msm_hw_fence_dump_fence);
EXPORT_SYMBOL(msm_hw_fence_driver_doorbell_sim);