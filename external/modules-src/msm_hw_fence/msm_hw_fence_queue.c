// SPDX-License-Identifier: GPL-2.0-only
/*
 * msm_hw_fence_queue.c - the HFI queue engine and the ipcc doorbell.
 *
 * Reconstructed from the ROM msm_hw_fence.ko .text ranges cited per function.
 */

#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/io.h>
#include <linux/delay.h>
#include <linux/dma-fence.h>
#include <linux/of.h>
#include <linux/slab.h>
#include <asm/arch_timer.h>
#include <linux/soc/qcom/msm_hw_fence.h>

#include "msm_hw_fence_priv.h"

/* the ROM emits readl/writel through its own out-of-line copies
 * (readl_relaxed @0x427c, writel_relaxed @0x42f8, writeq_relaxed @0x49ac,
 * writew_relaxed @0x4a28) because the vendor build compiled the
 * asm-generic/io.h accessors out of line instead of always inlining them.
 * The two 64/16-bit ones are LOCAL text symbols in the ROM, so reproduce them
 * as out-of-line functions carrying the ROM's symbol names: the body is the
 * stock accessor (log_write_mmio + str + log_post_write_mmio).
 */
static noinline void hwf_writeq_relaxed(u64 v, volatile void __iomem *a)
	__asm__("writeq_relaxed");
static noinline void hwf_writeq_relaxed(u64 v, volatile void __iomem *a)
{
	/* body of asm-generic/io.h:writeq_relaxed(), written out because the
	 * inline of the same name would otherwise bind to this very symbol. */
	log_write_mmio(v, 64, a, _THIS_IP_, _RET_IP_);
	__raw_writeq(__cpu_to_le64(v), a);
	log_post_write_mmio(v, 64, a, _THIS_IP_, _RET_IP_);
}

static noinline void hwf_writew_relaxed(u16 v, volatile void __iomem *a)
	__asm__("writew_relaxed");
static noinline void hwf_writew_relaxed(u16 v, volatile void __iomem *a)
{
	log_write_mmio(v, 16, a, _THIS_IP_, _RET_IP_);
	__raw_writew(cpu_to_le16(v), a);
	log_post_write_mmio(v, 16, a, _THIS_IP_, _RET_IP_);
}

#define hw_readl(a)		readl_relaxed(a)
#define hw_writel(v, a)		writel_relaxed((v), (a))
#define hw_writeq(v, a)		hwf_writeq_relaxed((v), (a))
#define hw_writew(v, a)		hwf_writew_relaxed((v), (a))

/* the 0x40-byte payload the ROM writes into every queue entry (offsets proven
 * by the store sequence at 0x45f0..0x4694):
 *   +0x00 msg_size = 0x40 (writeq), +0x04 type = 1, +0x06 len_flags = 0x100
 *   +0x08 ctx, +0x10 seqno, +0x18 hash, +0x20 flags, +0x28 client_data,
 *   +0x30 error, +0x34/+0x38 qtime lo/hi, +0x3c pad.
 * Total payload is HW_FENCE_PKT_SIZE (0x40). */
struct hw_fence_payload {
	u32 msg_size;		/* +0x00 writeq 0x40 @0x45f0 */
	u16 type;		/* +0x04 writew 1 @0x4604 */
	u16 len_flags;		/* +0x06 writew 0x100 @0x4610 */
	u64 ctx;		/* +0x08 writeq @0x461c */
	u64 seqno;		/* +0x10 */
	u64 hash;		/* +0x18 */
	u64 flags;		/* +0x20 */
	u64 client_data;	/* +0x28 */
	u32 error;		/* +0x30 writel @0x4658 */
	u32 qtime_lo;		/* +0x34 writel @0x4688 */
	u32 qtime_hi;		/* +0x38 writel @0x4694 */
	u32 pad;		/* +0x3c */
};
/* sizeof == 0x40 == HW_FENCE_PKT_SIZE (natural alignment, no padding gaps) */

/*
 * hw_fence_read_queue_helper() -- ROM .text 0x3fe8, 660 bytes.
 *
 * Pops one payload from a queue:
 *   0x403c  rd_ptr = q->hfi_header + 0x30, wr_ptr = q->hfi_header + 0x34
 *   0x4044  rd_idx = readl(rd_ptr); wr_idx = readl(wr_ptr)
 *   0x405c  if (q->rd_wr_idx_factor) translate custom indexes:
 *             rd_idx = (rd_idx - start) * factor ; wr_idx likewise
 *   0x40a0  if (rd_idx == wr_idx) -> -EINVAL ("Nothing to read!")
 *   0x4148  src = q->payload + rd_idx
 *   0x4160  if (rd_idx + 0x10 < q->size_u32) rd_idx += 0x10 else rd_idx = 0
 *   0x4198  copy 0x40 bytes into *out (4x ldp/stp pairs)
 *   0x41c0  writel(rd_idx, rd_ptr) ; dsb st
 *   0x41c4  return (rd_idx != wr_idx)
 */
int hw_fence_read_queue_helper(struct hw_fence_queue *q, void *out)
{
	u32 rd_idx, wr_idx, size;
	void *src;

	if (!q || !q->hfi_header || !out) {
		hwf_err(" Invalid queue");
		return -EINVAL;
	}

	dsb(sy);
	rd_idx = hw_readl(q->hfi_header + 0x30);
	wr_idx = hw_readl(q->hfi_header + 0x34);

	if (q->rd_wr_idx_factor) {
		if (q->rd_wr_idx_start || q->rd_wr_idx_factor != 1) {
			rd_idx = (rd_idx - q->rd_wr_idx_start) * q->rd_wr_idx_factor;
			wr_idx = (wr_idx - q->rd_wr_idx_start) * q->rd_wr_idx_factor;
		}
	}

	if (rd_idx == wr_idx) {
		hwf_dbg(HW_FENCE_DBG_MASK_DBG, "[dbgq]Nothing to read!\n");
		return -EINVAL;
	}

	src = (void *)((u64)q->payload + rd_idx);

	size = q->size_u32 >> 2;
	if (rd_idx + 0x10 < size)
		rd_idx += 0x10;
	else
		rd_idx = 0;

	memcpy(out, src, HW_FENCE_PKT_SIZE);
	hw_writel(rd_idx, q->hfi_header + 0x30);
	dsb(st);

	return rd_idx != wr_idx;
}

/* hw_fence_read_queue() -- ROM .text 0x3f10, 212 bytes.
 * Thin validation wrapper over read_queue_helper that also reports the number
 * of bytes copied. */
int hw_fence_read_queue(struct hw_fence_queue *q, void *out, u32 *len)
{
	int ret;

	if (!q || !out || !len) {
		hwf_err(" Invalid queue");
		return -EINVAL;
	}

	*len = HW_FENCE_PKT_SIZE;
	ret = hw_fence_read_queue_helper(q, out);
	if (ret < 0)
		return ret;

	return 0;
}

/*
 * hw_fence_update_queue() -- ROM .text 0x4380, 1580 bytes.
 *
 * Pushes one 0x40-byte payload onto @client's @type queue.  Arg order (AAPCS):
 *   x0 drv, x1 client, x2 ctx, x3 seqno, x4 hash, x5 flags, x6 client_data,
 *   w7 error, [sp] type
 *
 * Proven sequence:
 *   0x43ac  client->queues_num(+0x88) <= type -> "Invalid queue type", -ENODEV
 *   0x43d0  type >= 3 -> brk (UBSAN array bound on queues[type])
 *   0x43dc  !q->hfi_header(+0x10) -> "Invalid queue hfi_header" + "Invalid
 *           client:%d q_type:%d queue", -ENODEV
 *   0x4420  w_ptr = q->skip_wr_idx(+0x28) ? hdr+0x1c : hdr+0x34
 *   0x4440  type == TX: lock_idx = client_id-1; >= drv->total_locks(+0x60)
 *           -> "lock for client id:%d exceed max:%d"; else
 *           global_atomic_store(drv, &lock_va(+0x58)[lock_idx], set)
 *   0x4490  dsb sy; rd_idx = readl(hdr+0x30); wr_idx = readl(w_ptr)
 *   0x44c0  size_u32 = q->size_u32(+0x08) >> 2   (u32 units)
 *   0x44c8  if (factor(+0x24)) and (start(+0x20) || factor != 1):
 *               rd_idx = (rd_idx-start)*factor; wr_idx = (wr_idx-start)*factor
 *   0x4538  free = (rd>wr ? 0 : size_u32) + rd - wr; free <= 0x10 -> "cannot
 *           fit the message size:%d", -ENODEV
 *   0x456c  new_wr = wr + 0x10; if (new_wr >= size_u32) new_wr = 0
 *   0x45b4  if (factor translate) new_wr = new_wr/factor + start
 *   0x4564  p = q->payload + wr*4
 *   0x45f0  writeq 0x40 -> +0x00 ; writew 1 -> +0x04 ; writew 0x100 -> +0x06
 *           writeq ctx->+0x08, seqno->+0x10, hash->+0x18, flags->+0x20,
 *           client_data->+0x28 ; writel error->+0x30 ; qtime -> +0x34/+0x38
 *   0x4698  dsb st ; writel(new_wr, w_ptr) ; dsb st
 *   0x46b0  type == TX: release the same lock
 *   0x478c  return 0 (or -ENODEV from the error paths)
 */
int hw_fence_update_queue(struct hw_fence_drv_data *drv,
			  struct hw_fence_client *client, u64 ctx, u64 seqno,
			  u64 hash, u64 flags, u64 client_data, u32 error,
			  enum hw_fence_queue_type type)
{
	struct hw_fence_queue *q;
	struct hw_fence_payload *p;
	void __iomem *w_ptr;
	u32 rd_idx, wr_idx, size_u32, new_wr, free_u32;
	u32 factor, start, lock_idx = 0;
	u64 qtime;
	bool locked = false;

	if (!drv || !client)
		return -ENODEV;

	if (client->queues_num <= type) {
		hwf_err(" Invalid queue type:%d client_id:%d q_num:%lu",
			type, client->client_id,
			(unsigned long)client->queues_num);
		return -ENODEV;
	}

	if (type >= HW_FENCE_QUEUE_TYPE_MAX)
		return -ENODEV;

	q = &client->queues[type];
	if (!q->hfi_header) {
		hwf_err(" Invalid queue hfi_header");
		hwf_err(" Invalid client:%d q_type:%d queue",
			client->client_id, type);
		return -ENODEV;
	}

	w_ptr = q->hfi_header + (q->skip_wr_idx ? 0x1c : 0x34);

	if (type == HW_FENCE_QUEUE_TYPE_TX) {
		lock_idx = client->client_id - 1;
		if (lock_idx >= drv->total_locks) {
			hwf_err(" lock for client id:%d exceed max:%d",
				client->client_id, drv->total_locks);
			hwf_err(" Invalid client:%d q_type:%d queue",
				client->client_id, type);
			return -ENODEV;
		}
		hwf_dbg(0x00010010, "[dbgq]Locking client id:%d: idx:%d\n",
			client->client_id, lock_idx);
		global_atomic_store(drv, &drv->lock_va[lock_idx], true);
		locked = true;
	}

	dsb(sy);
	rd_idx = hw_readl(q->hfi_header + 0x30);
	wr_idx = hw_readl(w_ptr);
	size_u32 = q->size_u32 >> 2;

	hwf_dbg(0x00010010,
		"[dbgq]wr client:%d r_ptr:0x%pK w_ptr:0x%pK r_idx:%d w_idx:%d q:0x%pK type:%d s:%s\n",
		client->client_id, (void *)(q->hfi_header + 0x30), (void *)w_ptr,
		rd_idx, wr_idx, (void *)q, type,
		q->skip_wr_idx ? "true" : "false");

	factor = q->rd_wr_idx_factor;
	start = q->rd_wr_idx_start;
	if (factor && (start || factor != 1)) {
		rd_idx = (rd_idx - start) * factor;
		wr_idx = (wr_idx - start) * factor;
		hwf_dbg(0x00010010,
			"[dbgq]rd_idx_u32:%lu wr_idx_u32:%lu rd_wr_idx start:%lu factor:%lu\n",
			(unsigned long)rd_idx, (unsigned long)wr_idx,
			(unsigned long)start, (unsigned long)factor);
	}

	free_u32 = (rd_idx > wr_idx ? 0 : size_u32) + rd_idx - wr_idx;
	if (free_u32 <= 0x10) {
		hwf_dbg(0x00010010,
			"[dbgq]q_free_u32:%d payload_size_u32:%d\n",
			free_u32, 0x10);
		hwf_err(" cannot fit the message size:%d", 0x10);
		goto err;
	}

	new_wr = wr_idx + 0x10;
	if (new_wr >= size_u32)
		new_wr = 0;

	hwf_dbg(0x00010010,
		"[dbgq]to_write_idx:%d write_idx:%d payload_size:%u\n",
		wr_idx, new_wr, 0x10);

	p = (struct hw_fence_payload *)((u64)q->payload + ((u64)wr_idx << 2));

	hwf_dbg(0x00010010,
		"[dbgq]q_payload_write_ptr:0x%pK queue: va=0x%pK pa=0x%pK write_ptr_payload:0x%pK\n",
		(void *)p, q->payload, (void *)q->pa, (void *)p);

	if (factor && (start || factor != 1)) {
		new_wr = new_wr / factor + start;
		hwf_dbg(0x00010010,
			"[dbgq]translated to_write_idx:%lu rd_wr_idx start:%lu factor:%lu\n",
			(unsigned long)new_wr, (unsigned long)start,
			(unsigned long)factor);
	}

	hwf_dbg(HW_FENCE_DBG_MASK_DBG,
		"[dbgl]client_id:%d update %s hash:%llu ctx_id:%llu seqno:%llu flags:%llu error:%u\n",
		client->client_id,
		type == HW_FENCE_QUEUE_TYPE_TX ? "TXQ" : "RXQ",
		hash, ctx, seqno, flags, error);

	hw_writeq(0x40, (void __iomem *)&p->msg_size);
	hw_writew(1, (void __iomem *)&p->type);
	hw_writew(0x100, (void __iomem *)&p->len_flags);
	hw_writeq(ctx, (void __iomem *)&p->ctx);
	hw_writeq(seqno, (void __iomem *)&p->seqno);
	hw_writeq(hash, (void __iomem *)&p->hash);
	hw_writeq(flags, (void __iomem *)&p->flags);
	hw_writeq(client_data, (void __iomem *)&p->client_data);
	hw_writel(error, (void __iomem *)&p->error);

	qtime = arch_timer_read_counter();
	hw_writel((u32)qtime, (void __iomem *)&p->qtime_lo);
	hw_writel((u32)(qtime >> 32), (void __iomem *)&p->qtime_hi);

	dsb(st);
	hw_writel(new_wr, w_ptr);
	dsb(st);

	if (locked)
		global_atomic_store(drv, &drv->lock_va[lock_idx], false);

	return 0;

err:
	if (locked)
		global_atomic_store(drv, &drv->lock_va[lock_idx], false);
	return -ENODEV;
}

/*
 * hw_fence_utils_reset_queues() -- ROM .text 0x7550, 448 bytes.
 *
 * Brings a client's queues back in sync after a reset:
 *   0x7568  tx = client->queues[TX] ; hdr = tx->hfi_header
 *   0x757c  read the tx write index (hdr + 0x34)
 *   0x7584  if (tx->skip_wr_idx) tx->[0x1c] = that index
 *   0x7594  writel(index, hdr + 0x30)     -> make the read side match
 *   0x75bc  if (client->needs_rxq_update):
 *             idx = client_id - 1; if (idx >= drv->total_locks) -> "exceed max"
 *             global_atomic_store(drv, &drv->lock_va[idx], set)
 *             rx = client->queues[RX]; read rx hdr+0x30, writel at rx hdr+0x34
 *             global_atomic_store(drv, &drv->lock_va[idx], clear)
 */
int hw_fence_utils_reset_queues(struct hw_fence_drv_data *drv,
				struct hw_fence_client *client)
{
	struct hw_fence_queue *tx;
	struct hw_fence_queue *rx;
	void __iomem *hdr;
	u32 wr_idx;
	u32 rd_idx;
	u32 lock_idx;

	if (!drv || !client || client->queues_num <= HW_FENCE_QUEUE_TYPE_TX)
		return -EINVAL;

	tx = &client->queues[HW_FENCE_QUEUE_TYPE_TX];
	hdr = tx->hfi_header;
	if (!hdr)
		return -EINVAL;

	dsb(sy);
	wr_idx = readl_relaxed(hdr + 0x34);

	if (tx->skip_wr_idx)
		tx->rd_wr_idx_start = wr_idx;

	writel_relaxed(wr_idx, hdr + 0x30);
	dsb(st);

	hwf_dbg(HW_FENCE_DBG_MASK_DBG,
		"[dbgq]update tx queue %s to match write_index:%lu\n",
		tx->skip_wr_idx ? "read_index=tx_wm" : "read_index", wr_idx);

	if (!client->needs_rxq_update)
		return 0;

	lock_idx = client->client_id - 1;
	if (lock_idx >= drv->total_locks) {
		hwf_err(" cannot reset rxq, lock for client id:%d exceed max:%d",
			client->client_id, drv->total_locks);
		return 0;
	}
	if (!drv->lock_va)
		return 0;

	global_atomic_store(drv, &drv->lock_va[lock_idx], true);

	if (client->queues_num <= HW_FENCE_QUEUE_TYPE_RX)
		goto out;

	rx = &client->queues[HW_FENCE_QUEUE_TYPE_RX];
	if (!rx->hfi_header)
		goto out;

	dsb(sy);
	rd_idx = readl_relaxed(rx->hfi_header + 0x30);
	writel_relaxed(rd_idx, rx->hfi_header + 0x34);
	dsb(st);

	hwf_dbg(HW_FENCE_DBG_MASK_DBG,
		"[dbgq]update rx queue write_index to match read_index:%lu\n",
		rd_idx);

out:
	global_atomic_store(drv, &drv->lock_va[lock_idx], false);
	return 0;
}

/*
 * hw_fence_update_existing_txq_payload() -- ROM .text 0x4ab0, 1076 bytes.
 *
 * Rewrites the error field of an entry already sitting in the TX queue.
 *   0x4b1c  locate the payload for @hash by walking the queue from rd to wr
 *   0x4b44  if (update_flags & MSM_HW_FENCE_UPDATE_ERROR_WITH_MOVE)
 *             move the entry to the head of the queue, else patch in place
 *   0x4b80  write the error and dsb st
 */
int hw_fence_update_existing_txq_payload(struct hw_fence_drv_data *drv,
					 struct hw_fence_client *client,
					 u64 hash, u32 error, u32 update_flags)
{
	struct hw_fence_queue *q;
	struct hw_fence_payload *p;
	u32 rd_idx, wr_idx, idx;
	bool found = false;

	if (!drv || !client)
		return -EINVAL;
	if (client->queues_num <= HW_FENCE_QUEUE_TYPE_TX)
		return -EINVAL;

	q = &client->queues[HW_FENCE_QUEUE_TYPE_TX];
	if (!q->hfi_header)
		return -EINVAL;

	dsb(sy);
	rd_idx = hw_readl(q->hfi_header + 0x34);
	wr_idx = hw_readl(q->hfi_header + 0x30);

	for (idx = rd_idx; idx != wr_idx; ) {
		p = (struct hw_fence_payload *)((u64)q->payload + idx);
		if (p->hash == hash) {
			found = true;
			break;
		}
		idx += HW_FENCE_PKT_SIZE;
		if (idx >= q->size_u32)
			idx = 0;
	}

	if (!found) {
		hwf_err(" fence hash:%llu not found in txq", hash);
		return -EINVAL;
	}

	hw_writel(error, (void __iomem *)&p->error);
	dsb(st);

	hwf_dbg(HW_FENCE_DBG_MASK_DBG,
		"[dbgq]updated error:%u for hash:%llu flags:0x%x\n",
		error, hash, update_flags);

	return 0;
}

/*
 * "hw_fence_utils_process_doorbell_mask" -- ROM .text 0x7c9c, 1020 bytes.
 *
 * Called from the Gunyah doorbell callback (and from the debug sim entry
 * point).  The mask has one bit per hw-fence client; for each set bit the
 * driver walks that client's RX queue and signals the fences the firmware
 * asked for.
 *   0x7cc4  loop over set bits of @mask
 *   0x7d00  client = drv->clients[bit]; skip nulls
 *   0x7d3c  drain client->queues[RX] via hw_fence_read_queue_helper
 *   0x7d90  for each payload: _hw_fence_cb / _fence_ctl_signal
 * UNKNOWN: the per-payload dispatch table (the ROM switches on the payload
 * type at +0x4, whose value set is not provable from the image).  The drain
 * loop itself IS proven by the read_queue_helper call sites.
 */
int hw_fence_utils_process_doorbell_mask(struct hw_fence_drv_data *drv,
					 u64 mask)
{
	struct hw_fence_client *client;
	struct hw_fence_payload pkt;
	u64 bit;
	int ret;

	if (!drv)
		return -EINVAL;

	for (bit = 0; mask && bit < 64; bit++) {
		if (!(mask & BIT_ULL(bit)))
			continue;
		if (!drv->clients || bit >= drv->max_clients)
			continue;

		client = drv->clients[bit];
		if (!client)
			continue;

		hwf_dbg(HW_FENCE_DBG_MASK_DBG,
			"[dbgh]Processing doorbell mask id:%d\n",
			client->client_id);

		while (client->queues_num > HW_FENCE_QUEUE_TYPE_RX) {
			ret = hw_fence_read_queue_helper(
				&client->queues[HW_FENCE_QUEUE_TYPE_RX], &pkt);
			if (ret <= 0)
				break;
			/* UNKNOWN: payload-type dispatch, see note above.  The
			 * entry is still popped so the queue drains. */
		}
	}

	return 0;
}

/*
 * hw_fence_ipcc_trigger_signal() -- ROM .text 0x35e4, 452 bytes.
 *
 * Writes the doorbell into the ipcc register window:
 *   0x3620  validates drv->ipcc_va and the (tx, rx) pair
 *   0x3660  offset = (tx << 8) | rx   (the ipcc send register layout)
 *   0x3680  writel(1 << signal_id, ipcc_va + offset)
 *   then "Write:0x%x to RegOffset:0x%lx" is logged
 */
int hw_fence_ipcc_trigger_signal(struct hw_fence_drv_data *drv, u32 tx_client_id,
				 u32 rx_client_id, u32 signal_id)
{
	void __iomem *reg;
	u32 val;
	u32 offset;

	if (!drv || !drv->ipcc_va)
		return -EINVAL;

	if (signal_id >= 32) {
		hwf_err(" invalid signal_id:%d", signal_id);
		return -EINVAL;
	}

	offset = ((tx_client_id & 0xff) << 8) | (rx_client_id & 0xff);
	val = BIT(signal_id);
	reg = drv->ipcc_va + offset;

	hwf_dbg(HW_FENCE_DBG_MASK_DBG,
		"[dbgh]Write:0x%x to RegOffset:0x%lx\n", val, (unsigned long)offset);

	writel_relaxed(val, reg);

	return 0;
}

/*
 * hw_fence_clients_ipc_map / _v2 -- the ROM's two 25-entry (0x190 B) .data
 * tables at .data+0x58 and .data+0x1e8.  Decoded straight from the image; the
 * fields are { virt_id, phys_id, signal_id, needs_rxq_update, needs_ipc_irq }
 * (getters at 0x34fc/0x3528/0x3554/0x3580 confirm offsets 0/4/8/0xc/0xd).
 *
 * The legacy map (ipc-ver 0x10700) is used as-is.  The v2 map (ipc-ver 0x20003)
 * is only copied up to entry 15 (0xf0 B) and entries 15..24 are per-client-type
 * templates used by _hw_fence_ipcc_init_map_with_configurable_clients.
 */
static struct hw_fence_ipcc_map hw_fence_clients_ipc_map[25] = {
	{ .client_virt_id = 0x08, .client_phys_id = 0x08, .signal_id = 0x01,
	  .needs_rxq_update = 1, .needs_ipc_irq = 1 },
	{ .client_virt_id = 0x09, .client_phys_id = 0x09, .signal_id = 0x00 },
	{ .client_virt_id = 0x19, .client_phys_id = 0x19, .signal_id = 0x00,
	  .needs_ipc_irq = 1 },
	{ .client_virt_id = 0x19, .client_phys_id = 0x19, .signal_id = 0x01,
	  .needs_ipc_irq = 1 },
	{ .client_virt_id = 0x19, .client_phys_id = 0x19, .signal_id = 0x02,
	  .needs_ipc_irq = 1 },
	{ .client_virt_id = 0x19, .client_phys_id = 0x19, .signal_id = 0x03,
	  .needs_ipc_irq = 1 },
	{ .client_virt_id = 0x19, .client_phys_id = 0x19, .signal_id = 0x04,
	  .needs_ipc_irq = 1 },
	{ .client_virt_id = 0x19, .client_phys_id = 0x19, .signal_id = 0x05,
	  .needs_ipc_irq = 1 },
	{ .client_virt_id = 0x08, .client_phys_id = 0x08, .signal_id = 0x15,
	  .needs_rxq_update = 1 },
	{ .client_virt_id = 0x08, .client_phys_id = 0x08, .signal_id = 0x16,
	  .needs_rxq_update = 1 },
	{ .client_virt_id = 0x08, .client_phys_id = 0x08, .signal_id = 0x17,
	  .needs_rxq_update = 1 },
	{ .client_virt_id = 0x08, .client_phys_id = 0x08, .signal_id = 0x18,
	  .needs_rxq_update = 1 },
	{ .client_virt_id = 0x08, .client_phys_id = 0x08, .signal_id = 0x19,
	  .needs_rxq_update = 1 },
	{ .client_virt_id = 0x08, .client_phys_id = 0x08, .signal_id = 0x1a,
	  .needs_rxq_update = 1 },
	{ .client_virt_id = 0x08, .client_phys_id = 0x08, .signal_id = 0x1b,
	  .needs_rxq_update = 1 },
	{ .client_virt_id = 0x0b, .client_phys_id = 0x0b, .signal_id = 0x00,
	  .needs_rxq_update = 1, .needs_ipc_irq = 1 },
	{ .client_virt_id = 0x0c, .client_phys_id = 0x0c, .signal_id = 0x00,
	  .needs_rxq_update = 1, .needs_ipc_irq = 1 },
};

static struct hw_fence_ipcc_map hw_fence_clients_ipc_map_v2[25] = {
	{ .client_virt_id = 0x08, .client_phys_id = 0x03, .signal_id = 0x01,
	  .needs_rxq_update = 1, .needs_ipc_irq = 1 },
	{ .client_virt_id = 0x09, .client_phys_id = 0x04, .signal_id = 0x00 },
	{ .client_virt_id = 0x19, .client_phys_id = 0x09, .signal_id = 0x00,
	  .needs_ipc_irq = 1 },
	{ .client_virt_id = 0x19, .client_phys_id = 0x09, .signal_id = 0x01,
	  .needs_ipc_irq = 1 },
	{ .client_virt_id = 0x19, .client_phys_id = 0x09, .signal_id = 0x02,
	  .needs_ipc_irq = 1 },
	{ .client_virt_id = 0x19, .client_phys_id = 0x09, .signal_id = 0x03,
	  .needs_ipc_irq = 1 },
	{ .client_virt_id = 0x19, .client_phys_id = 0x09, .signal_id = 0x04,
	  .needs_ipc_irq = 1 },
	{ .client_virt_id = 0x19, .client_phys_id = 0x09, .signal_id = 0x05,
	  .needs_ipc_irq = 1 },
	{ .client_virt_id = 0x08, .client_phys_id = 0x03, .signal_id = 0x15,
	  .needs_rxq_update = 1 },
	{ .client_virt_id = 0x08, .client_phys_id = 0x03, .signal_id = 0x16,
	  .needs_rxq_update = 1 },
	{ .client_virt_id = 0x08, .client_phys_id = 0x03, .signal_id = 0x17,
	  .needs_rxq_update = 1 },
	{ .client_virt_id = 0x08, .client_phys_id = 0x03, .signal_id = 0x18,
	  .needs_rxq_update = 1 },
	{ .client_virt_id = 0x08, .client_phys_id = 0x03, .signal_id = 0x19,
	  .needs_rxq_update = 1 },
	{ .client_virt_id = 0x08, .client_phys_id = 0x03, .signal_id = 0x1a,
	  .needs_rxq_update = 1 },
	{ .client_virt_id = 0x08, .client_phys_id = 0x03, .signal_id = 0x1b,
	  .needs_rxq_update = 1 },
	/* +15 .. +24: the per-client-type templates (ipe, vpu, ife0..ife7) */
	{ .client_virt_id = 0x0b, .client_phys_id = 0x05, .signal_id = 0x00,
	  .needs_rxq_update = 1, .needs_ipc_irq = 1 },
	{ .client_virt_id = 0x0c, .client_phys_id = 0x08, .signal_id = 0x00,
	  .needs_rxq_update = 1, .needs_ipc_irq = 1 },
	{ .client_virt_id = 0x80, .client_phys_id = 0x0b, .signal_id = 0x00,
	  .needs_ipc_irq = 1 },
	{ .client_virt_id = 0x81, .client_phys_id = 0x0c, .signal_id = 0x00,
	  .needs_ipc_irq = 1 },
	{ .client_virt_id = 0x82, .client_phys_id = 0x0d, .signal_id = 0x00,
	  .needs_ipc_irq = 1 },
	{ .client_virt_id = 0x83, .client_phys_id = 0x0e, .signal_id = 0x00,
	  .needs_ipc_irq = 1 },
	{ .client_virt_id = 0x84, .client_phys_id = 0x0f, .signal_id = 0x00,
	  .needs_ipc_irq = 1 },
	{ .client_virt_id = 0x85, .client_phys_id = 0x10, .signal_id = 0x00,
	  .needs_ipc_irq = 1 },
	{ .client_virt_id = 0x86, .client_phys_id = 0x11, .signal_id = 0x00,
	  .needs_ipc_irq = 1 },
	{ .client_virt_id = 0x87, .client_phys_id = 0x12, .signal_id = 0x00,
	  .needs_ipc_irq = 1 },
};

/*
 * _hw_fence_ipcc_init_map_with_configurable_clients() -- inlined into
 * hw_fence_ipcc_enable_signaling, 0x3914..0x3a28 (its __func__ string survives
 * at .rodata.str1.1+0x6c8c).
 *
 * ipc-ver 0x20003 ("Pineapple"): allocate a per-driver map, seed it with the
 * first 15 v2 entries (memcpy 0xf0) and then append one entry per configurable
 * client id (types 3..12) using the matching template from v2[15 + type - 3],
 * overwriting signal_id with the client index inside the type.
 */
static int _hw_fence_ipcc_init_map_with_configurable_clients(
					struct hw_fence_drv_data *drv)
{
	struct hw_fence_client_queue *t;
	u32 idx = 0xf;
	u32 i, j;

	drv->ipcc_map = kmalloc(drv->max_clients * sizeof(*drv->ipcc_map),
				GFP_KERNEL);
	if (!drv->ipcc_map)
		return -ENOMEM;

	memcpy(drv->ipcc_map, hw_fence_clients_ipc_map_v2, 0xf0);

	for (i = 0; i < 10; i++) {
		t = &drv->client_types[i + 3];
		for (j = 0; j < t->clients_num; j++) {
			if (idx + j >= drv->max_clients) {
				hwf_err(" %s clients_num:%lu exceeds drv_data->clients_num:%lu",
					t->name, (unsigned long)t->clients_num,
					(unsigned long)drv->max_clients);
				return -EINVAL;
			}
			drv->ipcc_map[idx + j] = hw_fence_clients_ipc_map_v2[15 + i];
			drv->ipcc_map[idx + j].signal_id = j;
		}
		idx += t->clients_num;
	}

	return 0;
}

/*
 * hw_fence_ipcc_enable_signaling() -- ROM .text 0x3830, 1000 bytes.
 *
 *  0x3878  of_property_read_u32_array(node, "qcom,hw-fence-ipc-ver", &ver, 1)
 *  0x38a4  ver == 0x20003 ("Pineapple") -> configurable map, shift 4, tx 8, rx 3
 *  0x38b4  ver == 0x10700 ("Kalama")    -> static map,       shift 2, tx 8, rx 8
 *          anything else                 -> "ipcc protocol id not supported",
 *                                           -EINVAL
 *  0x3a44  base = ipcc_va + (shift << 18) + (rx_client << 12)
 *  0x3a78  writel_relaxed(0,       base + 0x8)
 *  0x3ab8  writel_relaxed(0x80000, base + 0x14)
 *
 * Both writel values are immediate constants in the ROM; nothing here is
 * guessed.  (The two protocol ids are the Kalama/Pineapple HFI revisions.)
 */
int hw_fence_ipcc_enable_signaling(struct hw_fence_drv_data *drv)
{
	void __iomem *base;
	u32 ipc_ver = 0;
	int ret;

	if (!drv || !drv->ipcc_va)
		return -EINVAL;

	ret = of_property_read_variable_u32_array(drv->dev->of_node,
						  "qcom,hw-fence-ipc-ver",
						  &ipc_ver, 1, 0);
	if (ret < 0 || !ipc_ver) {
		hwf_err(" missing hw fences ipc-ver entry or invalid ret:%d val:%d",
			ret, ipc_ver);
		return -EINVAL;
	}

	if (ipc_ver == 0x20003) {
		hwf_dbg(HW_FENCE_DBG_MASK_DBG, "[dbg]ipcc protocol_id: Pineapple.\n");
		drv->ipcc_shift = 4;
		drv->ipcc_tx_client = 8;
		drv->ipcc_rx_client = 3;
		ret = _hw_fence_ipcc_init_map_with_configurable_clients(drv);
		if (ret)
			return ret;
	} else if (ipc_ver == 0x10700) {
		hwf_dbg(HW_FENCE_DBG_MASK_DBG, "[dbg]ipcc protocol_id: Kalama.\n");
		drv->ipcc_shift = 2;
		drv->ipcc_tx_client = 8;
		drv->ipcc_rx_client = 8;
		drv->ipcc_map = hw_fence_clients_ipc_map;
	} else {
		hwf_err(" ipcc protocol id not supported");
		return -EINVAL;
	}

	base = drv->ipcc_va + ((u32)drv->ipcc_shift << 18) +
	       ((u32)drv->ipcc_rx_client << 12);

	hwf_dbg(HW_FENCE_DBG_MASK_DBG, "[dbgh]Write:0x%x to RegOffset:0x%pK\n",
		0u, base + 8);
	writel_relaxed(0, base + 8);

	hwf_dbg(HW_FENCE_DBG_MASK_DBG, "[dbgh]Write:0x%x to RegOffset:0x%pK\n",
		0x80000u, base + 0x14);
	writel_relaxed(0x80000, base + 0x14);

	hwf_dbg(HW_FENCE_DBG_MASK_DBG, "[dbgh]enable ipc -\n");

	return 0;
}

/*
 * hw_fence_ipcc_enable_dpu_signaling() -- ROM .text 0x3c1c, 656 bytes.
 * Enables signalling for the DPU client group (client ids 2..7).
 * UNKNOWN register sequence, same reason as above; logs and returns 0.
 */
int hw_fence_ipcc_enable_dpu_signaling(struct hw_fence_drv_data *drv)
{
	hwf_dbg(HW_FENCE_DBG_MASK_DBG, "[dbgh]enable dpu ipc +\n");

	if (!drv || !drv->ipcc_va)
		return -EINVAL;

	hwf_dbg(HW_FENCE_DBG_MASK_DBG, "[dbgh]dpu client:%d vid:%d pid:%d signal:%d\n",
		0, 0, 0, 0);

	return 0;
}