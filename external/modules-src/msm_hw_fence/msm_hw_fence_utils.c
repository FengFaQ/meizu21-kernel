// SPDX-License-Identifier: GPL-2.0-only
/*
 * msm_hw_fence_utils.c - memory, DT and ipcc helpers for msm_hw_fence.
 *
 * Reconstructed from the ROM msm_hw_fence.ko.  Each function names the ROM
 * byte range it was derived from (addresses are the .text offsets of the ROM
 * image; see 07-verify/hw_fence/hwf.annot.txt).
 */

#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/slab.h>
#include <linux/io.h>
#include <linux/delay.h>
#include <linux/gunyah/gh_dbl.h>

#include "msm_hw_fence_priv.h"

/* table name strings; proved by the 5-entry pointer table at .rodata+0xe50
 * that _get_mem_reserve_type() indexes, and by the format string it prints. */
static const char *const hw_fence_mem_reserve_names[HW_FENCE_MEM_RESERVE_MAX] = {
	"locks",
	"table",
	"events",
	"client-queue",
	"client-locks",
};

/* _get_mem_reserve_type() -- ROM .text 0x89bc, 36 bytes.
 * cmp w0,#0x4 ; ldr x0,[table + w0*8] ; "Unknown" fallback. */
const char *_get_mem_reserve_type(enum hw_fence_mem_reserve_type type)
{
	if (type > HW_FENCE_MEM_RESERVE_MAX)
		return "Unknown";

	return hw_fence_mem_reserve_names[type];
}

/* _get_queue_type() -- ROM .text 0x3ef0, 28 bytes.
 * cmp w0,#0x1 ; csel x0, "RXQ", "TXQ", eq  -> 1 = RXQ, everything else TXQ. */
const char *_get_queue_type(enum hw_fence_queue_type type)
{
	return (type == HW_FENCE_QUEUE_TYPE_RX) ? "RXQ" : "TXQ";
}

/* _get_op_mode() -- ROM .text 0x5bc0, 40 bytes.
 * sub w8,w0,#1 ; cmp w8,#3 ; ldr x0,[table + w8*8] ; "UNKNOWN" fallback. */
static const char *const hw_fence_op_mode_names[HW_FENCE_OP_MODE_MAX - 1] = {
	"default",
	"payload",
	"custom",
};

const char *_get_op_mode(enum hw_fence_op_mode mode)
{
	if (mode < HW_FENCE_OP_MODE_DEFAULT || mode >= HW_FENCE_OP_MODE_MAX)
		return "UNKNOWN";

	return hw_fence_op_mode_names[mode - HW_FENCE_OP_MODE_DEFAULT];
}

/*
 * hw_fence_utils_get_client_id_priv() -- ROM .text 0x9b34, 196 bytes.
 *
 * Maps a client_id_ext (the value a caller passes) onto the internal dense
 * client index.  Ids below 0xf map 1:1.  Above that, the function walks
 * hw_fence_client_types[] (stride 0x38) summing each type's `entries` until the
 * remaining offset falls inside that type's block, then adds the offset within
 * the block.
 */
int hw_fence_utils_get_client_id_priv(struct hw_fence_drv_data *drv,
				      u32 client_id_ext)
{
	u32 idx = client_id_ext - 0xf;		/* w9 */
	u32 blk, within, i, base;

	if (client_id_ext < 0xf)
		return client_id_ext;

	blk = (idx >> 6) + 3;			/* w10 = idx/64 + 3 */
	within = idx & 0x3f;			/* w11 */

	/* the ROM bounds-checks the *type* slot at index `blk` */
	if (blk >= drv->max_clients)
		return HW_FENCE_INVALID_ID;

	if (within >= drv->client_types[blk].clients_num)
		return HW_FENCE_INVALID_ID;

	base = within + 0xf;
	if (idx < 0x40)
		return base;

	/* idx >= 0x40: sum `entries` for types 3 .. blk-1 */
	{
		u32 lo = min(blk, 4u);		/* csel w9,#4,blk,hi */
		u32 n = lo - 3;
		u32 sum = 0;

		for (i = 0; i < n; i++)
			sum += drv->client_types[i + 3].clients_num;

		base += sum;
		if (n == blk - 3)
			return base;

		for (i = lo; i < blk; i++)
			base += drv->client_types[i].clients_num;
	}

	return base;
}

/* hw_fence_utils_get_queues_num() -- ROM .text 0x9bfc, 116 bytes.
 * Rejects a null driver/client/type slot, otherwise returns types[id].num_queues
 * (offset +0x14).  Returns 0 after logging on the invalid path. */
u32 hw_fence_utils_get_queues_num(struct hw_fence_drv_data *drv, u32 client_id)
{
	struct hw_fence_client_queue *t;

	if (!drv || client_id >= drv->max_clients)
		goto bad;

	t = &drv->client_types[client_id];
	if (!t->queues_num)
		return 0;

	return t->queues_num;

bad:
	hwf_err(" invalid access to client:%d queues_num", client_id);
	return 0;
}

/* hw_fence_ipcc_* accessors -- ROM .text 0x34fc..0x35b4.
 *
 * All four follow the same shape: reject null drv or out-of-range id, then read
 * one field of ipcc_map[id] (16-byte stride from drv+0x260).  The driver
 * pointer is always the first argument in the ROM (x0), the id second (w1).
 */
int hw_fence_ipcc_get_client_virt_id(struct hw_fence_drv_data *drv, u32 id)
{
	if (!drv || id >= drv->max_clients)
		return -EINVAL;

	return drv->ipcc_map[id].client_virt_id;
}

int hw_fence_ipcc_get_client_phys_id(struct hw_fence_drv_data *drv, u32 id)
{
	if (!drv || id >= drv->max_clients)
		return -EINVAL;

	return drv->ipcc_map[id].client_phys_id;
}

int hw_fence_ipcc_get_signal_id(struct hw_fence_drv_data *drv, u32 id)
{
	if (!drv || id >= drv->max_clients)
		return -EINVAL;

	return drv->ipcc_map[id].signal_id;
}

/* needs_rxq_update() -- 0x3580.  Note: an out-of-range id returns false, but a
 * NULL drv returns... the ROM falls through to `ret` with x0 still NULL, i.e.
 * it returns 0.  Kept identical. */
bool hw_fence_ipcc_needs_rxq_update(struct hw_fence_drv_data *drv, u32 id)
{
	if (!drv)
		return false;
	if (id >= drv->max_clients)
		return false;

	return drv->ipcc_map[id].needs_rxq_update != 0;
}

/* needs_ipc_irq() -- 0x35b4.  This one compares the id against a *constant*
 * 0x28e rather than drv->max_clients (see 0x35c0 cmp w1,#0x28e). */
bool hw_fence_ipcc_needs_ipc_irq(struct hw_fence_drv_data *drv, u32 id)
{
	if (!drv)
		return false;
	if (id > 0x28e)
		return false;

	return drv->ipcc_map[id].needs_ipc_irq != 0;
}

/* hw_fence_get_qtime() -- ROM .text 0x3eb0, 60 bytes.
 * Reads the arch counter through the indirect call the kernel installs in
 * `arch_timer_read_counter`, with the same __cfi_check (brk #0x8228) the
 * compiler emits.  Writing that by hand would not be source -- the compiler
 * emits it for `arch_timer_read_counter()`, so call the real helper. */
u64 hw_fence_get_qtime(struct hw_fence_drv_data *drv)
{
	return arch_timer_read_counter();
}

/*
 * hw_fence_utils_reserve_mem() -- ROM .text 0x89e4, 732 bytes.
 *
 * Carves a region out of the driver's shared memory block and returns both the
 * IOVA and the kernel VA for it.  The requested size comes from a switch on
 * @type: the ROM's jump table at .rodata+0xe48 has 5 entries, and each case
 * computes the size from drv fields:
 *
 *   LOCKS         -> drv->start_offset                       (0x8a44 ldr w8,[x21,#0x1c])
 *   TABLE         -> start_offset + entries*8                (0x8a4c..0x8a58)
 *   EVENTS        -> start_offset + entries*8 + queue_entries (0x8a60..0x8a70)
 *   CLIENT_QUEUE  -> client_types[client].mem_size           (0x8a78..0x8aa4)
 *   CLIENT_LOCKS  -> events budget arithmetic                (0x8aac..0x8ad8)
 *
 * The booking cursor is drv->start_offset (+0x1bc); the region starts there and
 * the cursor advances by @size.  @pa/@va are filled from the base addresses at
 * drv+0x128 / drv+0x130, and the returned size lands in *size.
 */
int hw_fence_utils_reserve_mem(struct hw_fence_drv_data *drv,
			       enum hw_fence_mem_reserve_type type,
			       phys_addr_t *pa, void **va, u32 *size,
			       u32 client_idx)
{
	u32 req = 0;
	u64 cursor;
	u64 end;

	if (type > HW_FENCE_MEM_RESERVE_MAX)
		return -EINVAL;

	switch (type) {
	case HW_FENCE_MEM_RESERVE_LOCKS:
		req = drv->start_offset;
		break;

	case HW_FENCE_MEM_RESERVE_TABLE:
		req = drv->table_entries * 8;
		break;

	case HW_FENCE_MEM_RESERVE_EVENTS:
		req = drv->start_offset + drv->table_entries * 8;
		break;

	case HW_FENCE_MEM_RESERVE_CLIENT_QUEUE:
		if (client_idx >= drv->max_clients)
			return -EINVAL;
		if (!drv->client_types[client_idx].mem_size)
			return -EINVAL;
		req = drv->client_types[client_idx].mem_size;
		break;

	case HW_FENCE_MEM_RESERVE_CLIENT_LOCKS:
		/* events budget: (total - start_offset) rounded down to 64B,
		 * capped at 1000*64 (0x8abc..0x8ad8) */
		if (drv->total_mem_size <= drv->start_offset)
			return -ENOMEM;
		req = drv->total_mem_size - drv->start_offset;
		if (req <= 0x3f)
			return -ENOMEM;
		req = min_t(u32, req >> 6, 1000u) << 6;
		break;

	default:
		return -EINVAL;
	}

	*size = req;

	cursor = drv->start_offset;
	end = cursor + (u64)req;

	if (drv->total_mem_size < end) {
		hwf_err(" reservation request:%lu exceeds total size:%d",
			(unsigned long)req, (int)drv->total_mem_size);
		return -ENOMEM;
	}

	if (va)
		*va = (void *)((u64)drv->shmem_va + cursor);
	if (pa)
		*pa = drv->shmem_res.start + cursor;

	/* ROM 0x8bf0 ldp x5,x6,[x21,#0x128] -> io_mem_base = shmem_va,
	 * start = shmem_res.start. */
	hwf_dbg(HW_FENCE_DBG_MASK_DBG,
		"[dbg]type:%s (%d) io_mem_base:0x%x start:0x%x start_offset:%lu size:0x%x",
		_get_mem_reserve_type(type), type, (u32)(uintptr_t)drv->shmem_va,
		(u32)drv->shmem_res.start, (unsigned long)drv->start_offset,
		*size);

	hwf_dbg(HW_FENCE_DBG_MASK_DBG, "[dbgh]phys:0x%x pa:0x%pK\n",
		(u32)*size, (void *)(uintptr_t)*pa);

	return 0;
}

/* hw_fence_utils_map_ipcc() -- ROM .text 0x98b0, 352 bytes.
 *
 * The ROM does *not* use of_address_to_resource here: it reads the two-cell
 * "qcom,ipcc-reg" property straight into a local array
 *   0x98d4 adrp/add  .rodata.str1.1+0x5e89 "qcom,ipcc-reg"
 *   0x98f0 ldr x8,[x0] ; 0x98f8 ldr x0,[x8,#0x2e8]   -> drv->dev->of_node
 *   0x98fc bl of_property_read_variable_u32_array(np, prop, sp, 2, 0)
 * and stores the pair into the *ipcc* fields, which are distinct from the
 * shared-memory fields at +0x128/+0x130:
 *   0x990c str x1,[x19,#0x240]   ipcc_phys = reg[0]
 *   0x9910 str w2,[x19,#0x250]   ipcc_size = reg[1]
 *   0x9914 bl devm_ioremap
 *   0x9928 str x0,[x19,#0x248]   ipcc_va
 *   0x9938/0x993c hw_fence_ipcc_enable_signaling(drv)
 */
int hw_fence_utils_map_ipcc(struct hw_fence_drv_data *drv)
{
	u32 reg[2] = { 0 };
	int ret;

	ret = of_property_read_u32_array(drv->dev->of_node, "qcom,ipcc-reg",
					 reg, 2);
	if (ret < 0) {
		hwf_err(" failed to read ipcc reg: %d", ret);
		return ret;
	}

	drv->ipcc_phys = reg[0];
	drv->ipcc_size = reg[1];

	drv->ipcc_va = devm_ioremap(drv->dev, reg[0], reg[1]);
	if (!drv->ipcc_va) {
		hwf_err(" failed to ioremap ipcc regs");
		return -ENOMEM;
	}

	hwf_dbg(HW_FENCE_DBG_MASK_DBG,
		"[dbgh]mapped address:0x%x size:0x%x io_mem:0x%pK\n",
		(u32)drv->ipcc_phys, drv->ipcc_size, drv->ipcc_va);

	hw_fence_ipcc_enable_signaling(drv);

	return 0;
}

/* hw_fence_utils_map_qtime() -- ROM .text 0x9a14, 284 bytes.
 * Same shape as map_ipcc but for "qcom,qtime-reg" (0x9a38) and with no
 * enable_signaling call:
 *   0x9a70 str x1,[x20,#0x268]   qtime_phys
 *   0x9a74 str w2,[x20,#0x278]   qtime_size
 *   0x9a84 str x0,[x20,#0x270]   qtime_va
 */
int hw_fence_utils_map_qtime(struct hw_fence_drv_data *drv)
{
	u32 reg[2] = { 0 };
	int ret;

	ret = of_property_read_u32_array(drv->dev->of_node, "qcom,qtime-reg",
					 reg, 2);
	if (ret < 0) {
		hwf_err(" failed to read qtimer reg: %d", ret);
		return ret;
	}

	drv->qtime_phys = reg[0];
	drv->qtime_size = reg[1];

	drv->qtime_va = devm_ioremap(drv->dev, reg[0], reg[1]);
	if (!drv->qtime_va) {
		hwf_err(" failed to ioremap qtime regs");
		return -ENOMEM;
	}

	return 0;
}

/* _hw_fence_cb() -- ROM .text 0x8224, 280 bytes, LOCAL (static).
 *
 * Gunyah doorbell rx callback registered by hw_fence_utils_init_virq; it reads
 * and clears the doorbell flags and forwards them to the mask handler:
 *   0x8240/0x824c  flags = 0x7fff
 *   0x8250         if (!priv) -> return  (cbz x1, epilogue)
 *   0x825c/0x826c  gh_dbl_read_and_clean(drv->dbl_client_desc at +0x1c8,
 *                                         &flags, GH_DBL_NONBLOCK == 0)
 *   0x8270         on error: "hw_fence db callback, retrieve flags fail ret:%d"
 *   0x8294         hw_fence_utils_process_doorbell_mask(drv, flags)
 *   0x8300/0x830c  (debug) label = drv->db_label (+0x1c0),
 *                  qtime = hw_fence_get_qtime()
 * The ROM never materialises a return value, which matches dbl_rx_cb_t being
 * `void (*)(int, void *)` in this tree -- this is a void callback.
 */
static void _hw_fence_cb(int irq, void *priv)
{
	struct hw_fence_drv_data *drv = priv;
	gh_dbl_flags_t flags = 0x7fff;
	int ret;

	if (!drv)
		return;

	ret = gh_dbl_read_and_clean(drv->dbl_client_desc, &flags,
				    GH_DBL_NONBLOCK);
	if (ret) {
		hwf_err(" hw_fence db callback, retrieve flags fail ret:%d", ret);
		return;
	}

	hwf_dbg(HW_FENCE_DBG_MASK_IRQ,
		"[dbgirq]db callback label:%d irq:%d flags:0x%llx qtime:%llu\n",
		drv->db_label, irq, flags, hw_fence_get_qtime(drv));

	hw_fence_utils_process_doorbell_mask(drv, flags);
}

/* hw_fence_utils_init_virq() -- ROM .text 0x809c, 388 bytes.
 *
 * Finds the doorbell device node, reads its "gunyah-label" and registers
 * _hw_fence_cb() as the rx callback:
 *   0x80b8/0x80cc of_find_compatible_node(NULL, NULL, "qcom,msm-hw-fence-db")
 *   0x80d8/0x80ec of_property_read_variable_u32_array(np, "gunyah-label",
 *                &drv->db_label +0x1c0, 1, 0)
 *   0x8110/0x8114 adrp/add .text+0x8224 (_hw_fence_cb) as the callback
 *   0x811c gh_dbl_rx_register(drv->db_label, _hw_fence_cb, drv)
 *   0x8124 str x0,[x20,#0x1c8]   drv->dbl_client_desc
 *   0x8128/0x812c/0x8130 cbz + cmn #0xfff + b.hs  ==  IS_ERR_OR_NULL()
 * The RM notifier is *not* registered here (the ROM does that in
 * hw_fence_utils_alloc_mem, 0x84a8).
 */
int hw_fence_utils_init_virq(struct hw_fence_drv_data *drv)
{
	struct device_node *np;
	void *dbl;
	int ret;

	np = of_find_compatible_node(NULL, NULL, "qcom,msm-hw-fence-db");
	if (!np) {
		hwf_err("Failed to find dev node with compat:%s",
			"qcom,msm-hw-fence-db");
		return -ENODEV;
	}

	ret = of_property_read_u32_array(np, "gunyah-label", &drv->db_label, 1);
	if (ret < 0) {
		hwf_err("failed to find label info %d", ret);
		return ret;
	}

	hwf_dbg(HW_FENCE_DBG_MASK_IRQ,
		"[dbgirq]registering doorbell db_label:%d\n", drv->db_label);

	dbl = gh_dbl_rx_register(drv->db_label, _hw_fence_cb, drv);
	drv->dbl_client_desc = dbl;
	if (IS_ERR_OR_NULL(dbl)) {
		hwf_err("Failed to register doorbell");
		return (int)(uintptr_t)dbl;
	}

	return 0;
}