// SPDX-License-Identifier: GPL-2.0-only
/*
 * msm_hw_fence_init.c - device-tree parsing, shared-memory setup and probe.
 *
 * Reconstructed from the ROM msm_hw_fence.ko .text ranges cited per function.
 */

#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/io.h>
#include <linux/delay.h>
#include <linux/qcom_scm.h>
#include <linux/gunyah/gh_rm_drv.h>
#include <linux/gunyah/gh_dbl.h>
#include <linux/gh_cpusys_vm_mem_access.h>
#include <linux/soc/qcom/msm_hw_fence.h>

#include "msm_hw_fence_priv.h"

/* The gunyah notifier payload for GH_RM_NOTIF_VM_STATUS.  The layout is proven
 * by hw_fence_rm_cb: 0x87b8 ldrh w9,[x21] reads the vmid at +0x0 and
 * 0x8780/0x87c4 ldrb w8,[x21,#0x4] reads vm_status at +0x4.  (The tree's
 * packed `struct gh_vm_status` puts vm_status at +0x0, so it is *not* that
 * type - hence this local definition.)  Everything past +0x4 is UNKNOWN. */
struct hw_fence_vm_status_notif {
	u16 vmid;		/* +0x0 */
	u16 reserved;		/* +0x2 UNKNOWN */
	u8 vm_status;		/* +0x4 */
	u8 os_status;		/* +0x5 UNKNOWN */
	u16 app_status;		/* +0x6 UNKNOWN */
};

/* The ROM returns this on every gunyah/SHARE failure (0x9e98 / 0x86e4:
 * `mov w23,#-0x205`).  It is not a Linux errno; it is passed through verbatim. */
#define HW_FENCE_GH_SHARE_ERR	(-517)

/* these two are LOCAL (static) in the ROM and only used inside this file */
static int hw_fence_gunyah_share_mem(struct hw_fence_drv_data *drv, u32 vmid_a,
				     u32 vmid_b);
static int hw_fence_rm_cb(struct notifier_block *nb, unsigned long cmd,
			  void *data);

/*
 * hw_fence_client_types[] -- the ROM's static .data table at .data+0x378:
 * 13 entries of 0x38 bytes, with 13 R_AARCH64_ABS64 relocations pointing at
 * .rodata.str1.1 offsets 0x15b, 0xb2b, 0x49cd, 0x3523, 0x49d1, 0x4e3d, 0x517d,
 * 0x2986, 0x478d, 0x412a, 0x451a, 0x6998, 0x451f.  Those strings are, in
 * order: gpu, dpu, val, ipe, vpu, ife0..ife7.
 *
 * The numeric fields are the ROM image's own .data bytes (.data+0x378..0x650);
 * only clients_num / queues_num / queue_entries / the txq fields / mem_size are
 * overwritten at run time by the DT parser.
 */
static struct hw_fence_client_queue hw_fence_client_types[HW_FENCE_NUM_CLIENT_TYPES] = {
	{ .name = "gpu",  .client_id_base = 0x01, .client_id_limit = 0x01,
	  .clients_num = 1, .queues_num = 2 },
	{ .name = "dpu",  .client_id_base = 0x02, .client_id_limit = 0x06,
	  .clients_num = 6, .queues_num = 2 },
	{ .name = "val",  .client_id_base = 0x08, .client_id_limit = 0x07,
	  .clients_num = 7, .queues_num = 2 },
	{ .name = "ipe",  .client_id_base = 0x0f, .client_id_limit = 0x20,
	  .clients_num = 0, .queues_num = 2 },
	{ .name = "vpu",  .client_id_base = 0x4f, .client_id_limit = 0x20,
	  .clients_num = 0, .queues_num = 2 },
	{ .name = "ife0", .client_id_base = 0x8f, .client_id_limit = 0x20,
	  .clients_num = 0, .queues_num = 1, .skip_wr_ptr = 1 },
	{ .name = "ife1", .client_id_base = 0xcf, .client_id_limit = 0x20,
	  .clients_num = 0, .queues_num = 1, .skip_wr_ptr = 1 },
	{ .name = "ife2", .client_id_base = 0x10f, .client_id_limit = 0x20,
	  .clients_num = 0, .queues_num = 1, .skip_wr_ptr = 1 },
	{ .name = "ife3", .client_id_base = 0x14f, .client_id_limit = 0x20,
	  .clients_num = 0, .queues_num = 1, .skip_wr_ptr = 1 },
	{ .name = "ife4", .client_id_base = 0x18f, .client_id_limit = 0x20,
	  .clients_num = 0, .queues_num = 1, .skip_wr_ptr = 1 },
	{ .name = "ife5", .client_id_base = 0x1cf, .client_id_limit = 0x20,
	  .clients_num = 0, .queues_num = 1, .skip_wr_ptr = 1 },
	{ .name = "ife6", .client_id_base = 0x20f, .client_id_limit = 0x20,
	  .clients_num = 0, .queues_num = 1, .skip_wr_ptr = 1 },
	{ .name = "ife7", .client_id_base = 0x24f, .client_id_limit = 0x20,
	  .clients_num = 0, .queues_num = 1, .skip_wr_ptr = 1 },
};


/*
 * _parse_client_queue_dt_props_indv() -- ROM .text inside
 * hw_fence_utils_parse_dt_props, 0x8e04..0x8e98.
 *
 * Builds "qcom,hw-fence-client-type-%s" and reads four cells
 * <clients_num, queues_num, queue_entries, skip_wr_ptr>:
 *   0x8e28 snprintf(name, 0x20, "qcom,hw-fence-client-type-%s", t->name)
 *   0x8e44 of_property_read_variable_u32_array(np, name, v, 4, 0)
 *   0x8e54 ldp w7,w8,[sp,#0x18]  -> w7 = v[2] queue_entries, w8 = v[3] skip
 *   0x8e58 ldp w5,w6,[sp,#0x10]  -> w5 = v[0] clients_num, w6 = v[1] queues_num
 *   0x8e60 str w7,[x27,#0x18]    t->queue_entries
 *   0x8e64 stp w5,w6,[x27,#0x10] t->clients_num, t->queues_num
 *   0x8e68 b.hs 0x95a0 when v[3] >= 2 -> "invalid skip_txq_wr_idx prop",
 *                                            abort the whole parser (-EINVAL)
 *   0x8e74 strb w8,[x27,#0x30]   t->skip_wr_ptr = (v[3] != 0)
 *
 * A read failure is *not* fatal: the ROM logs "missing %s client queue entry or
 * invalid ret:%d" and then falls back to drv->queue_entries for this type
 * (0x8e8c..0x8e94), keeping the compile-time clients_num/queues_num.  The
 * caller distinguishes that case by the -ENOENT return used here.
 */
#define HW_FENCE_DT_MISSING	(-ENOENT)

static int _parse_client_queue_dt_props_indv(struct device_node *np,
					     struct hw_fence_client_queue *t)
{
	char name[0x20];
	u32 v[4] = { 0 };
	int ret;

	snprintf(name, sizeof(name), "qcom,hw-fence-client-type-%s", t->name);

	ret = of_property_read_variable_u32_array(np, name, v, 4, 0);
	if (ret < 0) {
		hwf_dbg(HW_FENCE_DBG_MASK_DBG,
			"[dbg]missing %s client queue entry or invalid ret:%d\n",
			t->name, ret);
		return HW_FENCE_DT_MISSING;
	}

	t->clients_num = v[0];
	t->queues_num = v[1];
	t->queue_entries = v[2];
	t->skip_wr_ptr = (v[3] != 0);

	if (v[3] >= 2) {
		hwf_err(" invalid %s skip_txq_wr_idx prop:%lu",
			t->name, (unsigned long)v[3]);
		return -EINVAL;
	}

	hwf_dbg(HW_FENCE_DBG_MASK_DBG,
		"[dbg]%s: clients=%lu q_num=%lu q_entries=%lu mem_sz=%lu skips_wr_ptr:%s\n",
		t->name, (unsigned long)t->clients_num,
		(unsigned long)t->queues_num, (unsigned long)t->queue_entries,
		(unsigned long)t->mem_size,
		t->skip_wr_ptr ? "true" : "false");

	return 0;
}

/*
 * _parse_client_queue_dt_props_extra() -- ROM .text inside
 * hw_fence_utils_parse_dt_props, 0x8eb4..0x8fac.
 *
 * 0x8eb4 snprintf(name, 0x28, "qcom,hw-fence-client-type-%s-extra", t->name)
 * 0x8ee8 of_find_property()            -> absent means "nothing to do"
 * 0x8f00 of_property_count_elems_of_size(name, 4)
 * 0x8f08 (n-5)+5 unsigned <= : error iff n == 0 || n >= 5, i.e. valid n is 1..4
 * 0x8f2c of_property_read_variable_u32_array(np, name, v, n, 0)
 * 0x8f3c v[0] -> start_padding   (+0x1c)  (always, n >= 1)
 * 0x8f4c v[1] -> end_padding     (+0x20)  (only when n > 1)
 * 0x8f5c v[2] -> txq_idx_start   (+0x28)  (only when n > 2)
 * 0x8f80 v[3] -> txq_idx_by_payload (+0x2c) = (v[3] ? 0x10 : 0); v[3] < 2
 * 0x8f90..0x8fac alignment: start_padding & 3, end_padding & 3 and
 *              (start_padding + end_padding) & 7 must all be 0, else 0x9408
 *              ("start_padding:%lu end_padding:%lu violates mem alignment").
 */
static int _parse_client_queue_dt_props_extra(struct device_node *np,
					      struct hw_fence_client_queue *t)
{
	char name[0x28];
	u32 v[4] = { 0 };
	int n;
	int ret;

	snprintf(name, sizeof(name), "qcom,hw-fence-client-type-%s-extra",
		 t->name);

	if (!of_find_property(np, name, NULL))
		return 0;

	n = of_property_count_elems_of_size(np, name, 4);
	if (n < 1 || n > 4) {
		hwf_err(" invalid %s extra dt props count:%d", t->name, n);
		return -EINVAL;
	}

	ret = of_property_read_variable_u32_array(np, name, v, n, 0);
	if (ret < 0) {
		hwf_err(" Failed to read %s extra dt properties ret=%d count=%d",
			t->name, ret, n);
		return ret;
	}

	if (v[3] >= 2) {
		hwf_err(" invalid %s skip_wr_ptr:%d", t->name, v[3]);
		return -EINVAL;
	}

	t->start_padding = v[0];
	if (n > 1)
		t->end_padding = v[1];
	if (n > 2)
		t->txq_idx_start = v[2];
	if (n > 3)
		t->txq_idx_by_payload = v[3] ? 0x10 : 0;

	if ((t->start_padding & 0x3) || (t->end_padding & 0x3) ||
	    ((t->start_padding + t->end_padding) & 0x7)) {
		hwf_err(" %s start_padding:%lu end_padding:%lu violates mem alignment",
			t->name, (unsigned long)t->start_padding,
			(unsigned long)t->end_padding);
		return -EINVAL;
	}

	hwf_dbg(HW_FENCE_DBG_MASK_DBG,
		"[dbg]%s: start_p=%lu end_p=%lu txq_idx_start:%lu txq_idx_by_payload:%s\n",
		t->name, (unsigned long)t->start_padding,
		(unsigned long)t->end_padding, (unsigned long)t->txq_idx_start,
		t->txq_idx_by_payload ? "true" : "false");

	return 0;
}

/*
 * _hw_fence_client_queue_mem_size() -- ROM .text 0x8fb0..0x9058 (inside
 * hw_fence_utils_parse_dt_props; inlined there because it is the block between
 * the extra-props parser and the next loop iteration).
 *
 * Recovered formula, all constants read straight off the instructions:
 *
 *   0x9000  w6 = t->queue_entries
 *   0x9004  if (queue_entries >= 0x3ffffff)            -> "client queue
 *           entries:%lu will overflow client queue size", abort
 *   0x8fb8  r = 0xFFFFEFE8 - queues_num * 0x38 + 0xfff
 *   0x8fc0  if (r <= start_padding)                    -> "client queues_num:
 *           %lu start_padding:%lu will overflow mem_size", abort
 *   0x8fc8  if (r - start_padding <= end_padding)      -> "client q_num:%lu
 *           start_p:%lu end_p:%lu will overflow mem_size", abort
 *   0x9028  if ((0xFFFFEFE8 - start - end - queues_num*0x38) / queues_num
 *               <= queue_entries * 0x40)               -> "client queue_sz:%lu
 *           start_p:%lu end_p:%lu will overflow mem size", abort
 *   0x9038  w8 = start_padding + queues_num * (queue_entries << 6)
 *   0x903c  w8 += end_padding + (txq_idx_by_payload ? 1 : 0)
 *   0x9044  w8 += 0x1017
 *   0x904c  w8 &= 0xfffff000            (== ALIGN(sum + 0x18, 0x1000))
 *   0x9050  if (w8 > 0x100000)                         -> "client queue
 *           mem_size:%lu greater than max mem size:%lu", abort
 *   0x9054  t->mem_size = w8
 *
 * Note the two anomalies, both reproduced verbatim rather than "fixed":
 *   - the overflow guard budgets queues_num * 0x38 (the 56-byte HFI queue
 *     header, sizeof(struct msm_hw_fence_hfi_queue_header)) although the final
 *     32-bit sum does not add it;
 *   - 0x1017 is 0xfff + 0x18, i.e. PAGE_ALIGN(sum + 0x18) with a fixed 24-byte
 *     overhead whose type identity is UNKNOWN (only its value is proven).
 */
static int _hw_fence_client_queue_mem_size(struct hw_fence_client_queue *t)
{
	const u64 limit = 0xFFFFEFE8ull;	/* 2^32 - 0x1018 */
	const u32 qhdr = 0x38;			/* sizeof(HFI queue header) */
	u64 rem;
	u64 sz;
	u32 sum;

	if (t->queue_entries >= 0x3ffffff) {
		hwf_err(" %s client queue entries:%lu will overflow client queue size",
			t->name, (unsigned long)t->queue_entries);
		return -EINVAL;
	}

	rem = limit - (u64)t->queues_num * qhdr + 0xfff;
	if (rem <= t->start_padding) {
		hwf_err(" %s client queues_num:%lu start_padding:%lu will overflow mem_size",
			t->name, (unsigned long)t->queues_num,
			(unsigned long)t->start_padding);
		return -EINVAL;
	}
	rem -= t->start_padding;
	if (rem <= t->end_padding) {
		hwf_err(" %s client q_num:%lu start_p:%lu end_p:%lu will overflow mem_size",
			t->name, (unsigned long)t->queues_num,
			(unsigned long)t->start_padding,
			(unsigned long)t->end_padding);
		return -EINVAL;
	}
	rem -= 0xfff;
	sz = (u64)t->queue_entries * 0x40;
	if (rem / t->queues_num <= sz) {
		hwf_err(" %s client queue_sz:%lu start_p:%lu end_p:%lu will overflow mem size",
			t->name, (unsigned long)sz,
			(unsigned long)t->start_padding,
			(unsigned long)t->end_padding);
		return -EINVAL;
	}

	sum = t->start_padding + t->end_padding +
	      (t->txq_idx_by_payload ? 1 : 0) +
	      t->queues_num * t->queue_entries * 0x40;
	sum += 0x1017;
	sum &= 0xfffff000u;

	if (sum > 0x100000) {
		hwf_err(" %s client queue mem_size:%lu greater than max mem size:%lu",
			t->name, (unsigned long)sum, (unsigned long)0x100000);
		return -EINVAL;
	}

	t->mem_size = sum;

	return 0;
}

/*
 * hw_fence_utils_parse_dt_props() -- ROM .text 0x8cc4, 3048 bytes.
 *
 *  0x8cf4  qcom,hw-fence-table-entries -> w5
 *  0x8d24  ret < 0 || !w5            -> "missing hw fences table entry"
 *  0x8d30  drv->table_entries (+0x0c) = w5
 *  0x8d3c  w5 >= 0x1999999           -> "will overflow table size"
 *  0x8d40  (w5 + w5*4) << 5          -> drv->table_mem_size  (+0x10) = w5*0xa0
 *  0x8d4c  qcom,hw-fence-queue-entries -> w5
 *  0x8d70  ret < 0 || !w5            -> error
 *  0x8d7c  drv->queue_entries        (+0x14) = w5
 *  0x8d88  w5 >= 0xaaaaaaa           -> error
 *  0x8d8c  (w5 + w5*2) << 3          -> drv->queue_mem_size (+0x18) = w5*0x18
 *  0x8d9c  w5 >= 0x5555553           -> error
 *  0x8db8  w5*0x30 + 0x88            -> drv->client_qmem_size (+0x1c)
 *  0x8de0  drv->clients_num (+0x30) = 0xe
 *  0x8df4  loop 13 client types      -> indv / extra parsers above
 *  0x906c  (type index >= 3 && queues_num == 2) drv->clients_num += clients_num
 *  0x8dec  w19 (total over ALL types) += clients_num
 *  0x9140  drv->max_clients (+0x34)  = w19 + 0xf
 *  0x9158  drv->client_types (+0x28) = hw_fence_client_types
 *  0x915c  drv->client_map   (+0x20) = kmalloc(max_clients * 0x10, 0xdc0)
 *  0x9168  base = client_qmem_size + clients_num*8 + queue_entries
 *  0x9198  start_offset = (base + 0xfff) & ~0xfff
 *  0x91b4  for each type with clients_num, for j < clients_num:
 *             ext = t->client_id_base + j; id = dense id of ext
 *             client_map[id] = { .type = t, .start_offset = running }
 *             running += t->mem_size
 *  0x9334  drv->start_offset (+0x1bc) = running
 *  0x933c  drv->clients      (+0x2b0) = kmalloc(max_clients * 8, 0xdc0)
 *
 * A malformed client-type property is fatal in the ROM: every validation
 * failure jumps to the 0x93b4/0x96b4 error ladder which returns -EINVAL.  The
 * only non-fatal case is a *missing* indv property, which falls back to the
 * global queue_entries.  Per-type mem_size is computed by
 * _hw_fence_client_queue_mem_size() (0x8fb0..0x9058) for every type.
 */
int hw_fence_utils_parse_dt_props(struct hw_fence_drv_data *drv)
{
	struct device_node *np = drv->dev->of_node;
	struct hw_fence_client_queue *t;
	u32 val;
	u32 start_offset;
	u32 total_clients = 0;
	u32 i, j;
	int ret;

	val = 0;
	ret = of_property_read_variable_u32_array(np,
						  "qcom,hw-fence-table-entries",
						  &val, 1, 0);
	if (ret < 0 || !val) {
		hwf_err("missing hw fences table entry or invalid ret:%d val:%d",
			ret, val);
		return -EINVAL;
	}
	drv->table_entries = val;
	if (val >= 0x1999999) {
		hwf_err("table entries:%lu will overflow table size",
			(unsigned long)val);
		return -EINVAL;
	}
	drv->table_mem_size = val * 0xa0;

	val = 0;
	ret = of_property_read_variable_u32_array(np,
						  "qcom,hw-fence-queue-entries",
						  &val, 1, 0);
	if (ret < 0 || !val) {
		hwf_err("missing hw fence queue entry or invalid ret:%d val:%d",
			ret, val);
		return -EINVAL;
	}
	drv->queue_entries = val;
	if (val >= 0xaaaaaaa) {
		hwf_err("queue entries:%lu will overflow queue size",
			(unsigned long)val);
		return -EINVAL;
	}
	drv->queue_mem_size = val * 0x18;
	if (val >= 0x5555553) {
		hwf_err("queue entries:%lu will overflow client queue size",
			(unsigned long)val);
		return -EINVAL;
	}
	drv->client_qmem_size = val * 0x30 + 0x88;

	drv->clients_num = 0xe;
	drv->client_types = hw_fence_client_types;

	for (i = 0; i < HW_FENCE_NUM_CLIENT_TYPES; i++) {
		t = &hw_fence_client_types[i];

		ret = _parse_client_queue_dt_props_indv(np, t);
		if (ret == HW_FENCE_DT_MISSING) {
			/* 0x8e8c..0x8e94: missing property is not fatal, the
			 * per-type entry count defaults to the global one. */
			t->queue_entries = drv->queue_entries;
		} else if (ret) {
			return ret;		/* invalid skip_txq_wr_idx */
		}

		/* 0x8e98/0x8ea4/0x8eb0: clients must fit the id window, the
		 * queue count is 1 or 2 and the entry count must be non-zero.
		 * Any violation aborts the whole DT parse. */
		if (t->clients_num > t->client_id_limit ||
		    t->queues_num < 1 || t->queues_num > 2 ||
		    !t->queue_entries) {
			hwf_err(" %s invalid dt: clients_num:%lu queues_num:%lu, queue_entries:%lu",
				t->name, (unsigned long)t->clients_num,
				(unsigned long)t->queues_num,
				(unsigned long)t->queue_entries);
			return -EINVAL;
		}

		ret = _parse_client_queue_dt_props_extra(np, t);
		if (ret) {
			hwf_err(" %s failed to parse extra dt props", t->name);
			return ret;
		}

		ret = _hw_fence_client_queue_mem_size(t);
		if (ret)
			return ret;

		/* 0x8dec: total clients over every type (used for max_clients) */
		total_clients += t->clients_num;
		/* 0x9074..0x908c: only the >=3 types with two queues grow the
		 * driver's client count (used as the client_map arena base). */
		if (i >= 3 && t->queues_num == 2)
			drv->clients_num += t->clients_num;
	}

	drv->max_clients = total_clients + 0xf;
	drv->client_types = hw_fence_client_types;
	drv->client_map = kzalloc(drv->max_clients * 0x10, GFP_KERNEL);
	if (!drv->client_map) {
		hwf_err(" failed to alloc client map");
		return -ENOMEM;
	}

	start_offset = (drv->client_qmem_size + drv->clients_num * 8 +
			drv->queue_entries + 0xfff) & ~0xfffu;

	for (i = 0; i < HW_FENCE_NUM_CLIENT_TYPES; i++) {
		t = &hw_fence_client_types[i];
		if (!t->clients_num)
			continue;

		for (j = 0; j < t->clients_num; j++) {
			u32 ext = t->client_id_base + j;
			u32 id = hw_fence_utils_get_client_id_priv(drv, ext);

			/* 0x91e0 stores without a bound check, exactly like
			 * the ROM (the map is sized from total_clients + 0xf,
			 * and the stock DTS never yields an unmapped ext id). */
			drv->client_map[id].type = t;
			drv->client_map[id].start_offset = start_offset;
			start_offset += t->mem_size;
		}
	}

	drv->start_offset = start_offset;

	drv->clients = kzalloc(drv->max_clients * sizeof(void *), GFP_KERNEL);
	if (!drv->clients) {
		hwf_err(" failed to alloc clients");
		return -ENOMEM;
	}

	hwf_dbg(HW_FENCE_DBG_MASK_DBG,
		"[dbg]clients_num: %lu, total_mem_size:%lu\n",
		(unsigned long)drv->clients_num,
		(unsigned long)drv->total_mem_size);

	return 0;
}

/*
 * hw_fence_gunyah_share_mem() -- ROM .text 0x9c70, 564 bytes.
 *
 * Signature is (drv, vmid_a, vmid_b): w1/w2 are used both as the shift for the
 * SCM source-vmid bitmap and as the qcom_scm_vmperm.vmid values.  Instruction
 * by instruction:
 *   0x9ca4/0x9cbc  src  = 1 << vmid_a                (w11 = 1, lsl x12,x11,x24)
 *   0x9cb8/0x9cc0  start = drv->[0x130] (shmem_res.start), end = drv->[0x138]
 *   0x9ce0         size = end - start + 1
 *   0x9cd0/0x9cf0  dst[2] = {{vmid_a & 0xffff, 6}, {vmid_b & 0xffff, 6}}
 *   0x9cf8         qcom_scm_assign_mem(start, size, &src, dst, 2)   (w4 = 2)
 *   0x9d08/0x9d24  kzalloc(0xc)  -> gh_acl_desc  (GFP flags 0xdc0 = KERNEL|ZERO)
 *   0x9d24         kzalloc(0x14) -> gh_sgl_desc
 *   0x9d44..0x9d84 acl: n=2, {vmid_a, perms 6}, {vmid_b, perms 6}
 *                  sgl: n=1, {ipa_base = start, size}
 *   0x9d88         ghd_rm_mem_share(0, 0, drv->[0x198], acl, sgl, NULL,
 *                                   &drv->[0x1b8])
 *   on failure:    0x9e7c ldp x0,x8,[x19,#0x130] -> src2 = (1<<vmid_a)|(1<<vmid_b)
 *                  dst1 = {vmid_a, perm 7}, qcom_scm_assign_mem(..., 1)
 *                  0x9e98 w25 = -517
 *   perms 6/7 = QCOM_SCM_PERM_RW / RWX (include/linux/qcom_scm.h:113/114).
 */
static int hw_fence_gunyah_share_mem(struct hw_fence_drv_data *drv, u32 vmid_a,
			      u32 vmid_b)
{
	phys_addr_t start = drv->shmem_res.start;
	size_t size = drv->shmem_res.end - start + 1;
	struct qcom_scm_vmperm dst[2] = {
		{ .vmid = vmid_a & 0xffff, .perm = QCOM_SCM_PERM_RW },
		{ .vmid = vmid_b & 0xffff, .perm = QCOM_SCM_PERM_RW },
	};
	struct gh_acl_desc *acl;
	struct gh_sgl_desc *sgl;
	u64 src = 1ULL << vmid_a;
	int ret;

	ret = qcom_scm_assign_mem(start, size, &src, dst, 2);
	if (ret) {
		hwf_err("%s: qcom_scm_assign_mem failed addr=%x size=%u err=%d",
			__func__, (u32)start, (u32)drv->total_mem_size, ret);
		return ret;
	}

	acl = kzalloc(sizeof(*acl) + 2 * sizeof(acl->acl_entries[0]),
		      GFP_KERNEL);
	if (!acl)
		return -ENOMEM;

	sgl = kzalloc(sizeof(*sgl) + sizeof(sgl->sgl_entries[0]), GFP_KERNEL);
	if (!sgl) {
		kfree(acl);
		return -ENOMEM;
	}

	acl->n_acl_entries = 2;
	acl->acl_entries[0].vmid = (u16)vmid_a;
	acl->acl_entries[0].perms = QCOM_SCM_PERM_RW;
	acl->acl_entries[1].vmid = (u16)vmid_b;
	acl->acl_entries[1].perms = QCOM_SCM_PERM_RW;

	sgl->n_sgl_entries = 1;
	sgl->sgl_entries[0].ipa_base = start;
	sgl->sgl_entries[0].size = size;

	ret = ghd_rm_mem_share(GH_RM_MEM_TYPE_NORMAL, 0, drv->gunyah_label,
			       acl, sgl, NULL, &drv->mem_handle);
	if (ret) {
		struct qcom_scm_vmperm dst1 = {
			.vmid = vmid_a & 0xffff,
			.perm = QCOM_SCM_PERM_RWX,
		};
		u64 src2 = (1ULL << vmid_b) | (1ULL << vmid_a);

		hwf_err("%s: gh_rm_mem_share failed addr=%x size=%u err=%d",
			__func__, (u32)start, (u32)drv->total_mem_size, ret);
		qcom_scm_assign_mem(start, size, &src2, &dst1, 1);
		ret = HW_FENCE_GH_SHARE_ERR;
	}

	kfree(acl);
	kfree(sgl);

	return ret;
}

/*
 * hw_fence_utils_alloc_mem() -- ROM .text 0x8340, 944 bytes.
 *
 * 0x8368/0x8384  of_find_compatible_node(NULL, NULL, "qcom,msm-hw-fence-mem")
 *                -> -ENODEV (0x8530 mov w23,#-0x16) when absent
 * 0x8390/0x83a4  of_property_read_u32_array(node, "gunyah-label",
 *                &drv->gunyah_label +0x198, 1)
 * 0x83ac/0x83dc  of_parse_phandle_with_args(node, "shared-buffer", NULL, 0,
 *                &args)  -- rejects a missing phandle with -ENOMEM
 * 0x83ec/0x83f4  of_address_to_resource(args.np, 0, &drv->shmem_res +0x130)
 * 0x83fc/0x840c  devm_ioremap_wc(dev, res.start, res.end - res.start + 1)
 * 0x8410         drv->shmem_va (+0x128)
 * 0x842c         drv->total_mem_size (+0x190) = region size
 * 0x8428/0x8430  size < drv->start_offset (+0x1bc) -> -ENOMEM
 * 0x845c         __memset_io(shmem_va, 0, size)
 * 0x8464/0x847c  of_property_read_u32_array(node, "peer-name",
 *                &drv->peer_name +0x19c, 1); on error peer_name = 0
 * 0x8490..0x84a8 notifier_block at +0x1a0: call = hw_fence_rm_cb,
 *                priority = INT_MAX, gh_rm_register_notifier(&nb)
 *                -> -517 (0x86e4) on failure
 */
int hw_fence_utils_alloc_mem(struct hw_fence_drv_data *drv)
{
	struct of_phandle_args args = { 0 };
	struct device_node *node;
	u64 size;
	int ret;

	node = of_find_compatible_node(NULL, NULL, "qcom,msm-hw-fence-mem");
	if (!node) {
		hwf_err("Failed to find dev node with compat:%s",
			"qcom,msm-hw-fence-mem");
		return -ENODEV;
	}

	ret = of_property_read_u32_array(node, "gunyah-label",
					 &drv->gunyah_label, 1);
	if (ret < 0) {
		hwf_err("failed to find label info %d", ret);
		return ret;
	}

	ret = of_parse_phandle_with_args(node, "shared-buffer", NULL, 0, &args);
	if (ret || !args.np) {
		hwf_err("failed to read shared-buffer info");
		return -ENOMEM;
	}

	ret = of_address_to_resource(args.np, 0, &drv->shmem_res);
	if (ret) {
		hwf_err("of_address_to_resource failed %d", ret);
		return -ENODEV;
	}

	size = drv->shmem_res.end - drv->shmem_res.start + 1;

	drv->shmem_va = devm_ioremap_wc(drv->dev, drv->shmem_res.start, size);
	if (!drv->shmem_va) {
		hwf_err("ioremap failed!");
		return -ENOMEM;
	}

	drv->total_mem_size = size;
	if (size < drv->start_offset) {
		hwf_err("0x%x size of carved-out memory region is less than required size:0x%x",
			(u32)size, drv->start_offset);
		return -ENOMEM;
	}

	hwf_dbg(HW_FENCE_DBG_MASK_RM,
		"[dbg]io_mem_base:0x%x start:0x%x end:0x%x size:0x%x name:%s\n",
		(u32)(uintptr_t)drv->shmem_va, (u32)drv->shmem_res.start,
		(u32)drv->shmem_res.end, (u32)size, drv->shmem_res.name);

	memset_io(drv->shmem_va, 0, size);

	ret = of_property_read_u32_array(node, "peer-name", &drv->peer_name, 1);
	if (ret < 0)
		drv->peer_name = 0;

	drv->rm_nb.notifier_call = hw_fence_rm_cb;
	drv->rm_nb.priority = INT_MAX;
	ret = gh_rm_register_notifier(&drv->rm_nb);

	hwf_dbg(HW_FENCE_DBG_MASK_RM,
		"[dbg]notifier: ret:%d peer_name:%d notifier_ret:%d\n",
		ret < 0 ? ret : 0, drv->peer_name, ret);
	if (ret) {
		hwf_err("fail to register notifier ret:%d", ret);
		return HW_FENCE_GH_SHARE_ERR;
	}

	return 0;
}

/*
 * init_hw_fences_queues() -- ROM .text 0x54a4, 1404 bytes.
 *
 * The queue allocator.  @type is a hw_fence_mem_reserve_type value; the ROM
 * reserves the region, lays down the HFI table header + @q_idx queue headers,
 * and fills @q_idx 0x30-byte queue descriptors at @qdesc.
 *
 * ABI (proven by the two call sites):
 *   x0 drv, w1 type, x2 out (struct msm_hw_fence_mem_addr *),
 *   x3 qdesc (struct hw_fence_queue[]), w4 q_idx (count), w5 client_idx
 *   0x4f34/0x4f3c hw_fence_init:        w4=2, w5=0
 *   0x53f0/0x53ec alloc_client_res:     w4=type->queues_num, w5=client_id
 * (our previous prototype had the last two parameters swapped)
 *
 * Two setup paths:
 *   type == 3 (0x5568): te = drv->client_map[client_idx].type
 *       queue_bytes = te->queue_entries << 6
 *       start_padding = te->start_padding, end_padding = te->end_padding
 *       txq_idx_start = te->txq_idx_start, factor = txq_idx_by_payload ?: 1
 *       skip = te->skip_wr_ptr != 0, pkt = 0x40,
 *       headers_size = client_idx*0     -- actually q_idx*0x38 + start_padding
 *                      + end_padding + 0x18        (0x55ac..0x55c0)
 *   type == 0 (0x551c): queue_bytes = drv->queue_mem_size(+0x18), pkt = 0x18,
 *       headers_size = 0x88, start/end padding/txq/factor/skip = 0/0/0/1/0
 *   otherwise -> "Unexpected mem reserve id: %d", -ENODEV
 *
 * Common:
 *   0x55e8 reserve_mem(drv, type, &pa, &va, &size, client_idx)
 *          failure -> "Failed to reserve id:%d client %d", -ENOMEM
 *   0x5610 out = { va, pa, size, NULL }
 *   0x5624 table header: version=0, size=size, qhdr0_offset=start_padding+0x18,
 *          qhdr_size=0x38, num_q=num_active_q=q_idx
 *   0x5694 per queue q: qh = va + 0x18 + q*0x38, payload = va + headers_size
 *          qh->queue_size = queue_bytes, qh->pkt_size = pkt,
 *          qh->start_addr = (u32)(pa + headers_size), qh->type = q ? 2 : 1,
 *          if (txq_idx_start && q==0 && qh->write_index==0) {
 *              if (skip) qh->tx_wm = txq_idx_start;
 *              qh->read_index = qh->write_index = txq_idx_start; }
 *          qd = qdesc + q*0x30: qd->payload = payload, qd->size = queue_bytes,
 *              qd->hfi_header = qh, qd->pa = pa+headers_size,
 *              qd->factor(+0x24) = q ? 1 : factor,
 *              if (q==0) { qd->txq_idx_start(+0x20) = txq_idx_start;
 *                          qd->skip(+0x28) = skip; }
 *          headers_size += queue_bytes
 *   0x59a4 return 0
 */
int init_hw_fences_queues(struct hw_fence_drv_data *drv, u32 type,
			  struct msm_hw_fence_mem_addr *out, void *qdesc,
			  u32 q_idx, u32 client_idx)
{
	struct hw_fence_client_queue *te;
	struct msm_hw_fence_hfi_queue_table_header *tbl;
	struct msm_hw_fence_hfi_queue_header *qh;
	struct hw_fence_queue *qd;
	phys_addr_t pa = 0;
	void *va = NULL;
	u32 size = 0;
	u32 queue_bytes, headers_size, pkt, start_padding, end_padding;
	u32 txq_idx_start, factor, skip;
	u32 q;
	int ret;

	hwf_dbg(HW_FENCE_DBG_MASK_RM, "[dbg]mem_reserve_id:%d client_id:%d\n",
		type, client_idx);

	start_padding = 0;
	end_padding = 0;
	txq_idx_start = 0;
	skip = 0;

	if (type == HW_FENCE_MEM_RESERVE_CLIENT_QUEUE) {
		if (client_idx >= drv->max_clients) {
			hwf_err(" Invalid client_id:%d for clients_num:%lu",
				client_idx, (unsigned long)drv->clients_num);
			return -ENODEV;
		}
		te = drv->client_map[client_idx].type;
		if (!te) {
			hwf_err(" Invalid client_id:%d for clients_num:%lu",
				client_idx, (unsigned long)drv->clients_num);
			return -ENODEV;
		}
		queue_bytes = te->queue_entries << 6;
		start_padding = te->start_padding;
		end_padding = te->end_padding;
		txq_idx_start = te->txq_idx_start;
		factor = te->txq_idx_by_payload ? te->txq_idx_by_payload : 1;
		skip = te->skip_wr_ptr != 0;
		pkt = 0x40;
		headers_size = q_idx * 0x38 + start_padding + end_padding + 0x18;
	} else if (type == 0) {
		queue_bytes = drv->queue_mem_size;
		factor = 1;
		pkt = 0x18;
		headers_size = 0x88;
	} else {
		hwf_err(" Unexpected mem reserve id: %d", type);
		return -ENODEV;
	}

	ret = hw_fence_utils_reserve_mem(drv, type, &pa, &va, &size, client_idx);
	if (ret) {
		hwf_err(" Failed to reserve id:%d client %d", type, client_idx);
		return -ENOMEM;
	}

	hwf_dbg(HW_FENCE_DBG_MASK_RM, "[dbg]phys:0x%x ptr:0x%pK size:%d\n",
		(u32)pa, va, size);

	if (out) {
		out->virtual_addr = va;
		out->device_addr = pa;
		out->size = size;
		out->mem_data = NULL;
	}

	tbl = va;
	tbl->version = 0;
	tbl->size = size;
	tbl->qhdr0_offset = start_padding + 0x18;
	tbl->qhdr_size = 0x38;
	tbl->num_q = q_idx;
	tbl->num_active_q = q_idx;

	hwf_dbg(HW_FENCE_DBG_MASK_RM,
		"[dbg]Initialize headers: headers_size:%d start_padding:%d end_padding:%d\n",
		headers_size, start_padding, end_padding);
	hwf_dbg(HW_FENCE_DBG_MASK_RM, "[dbg]Initialize queues\n");

	if ((int)q_idx <= 0)
		return 0;

	hwf_dbg(HW_FENCE_DBG_MASK_RM,
		"[dbg]rd_wr_idx_start:%lu rd_wr_idx_factor:%lu skip_wr_idx:%s\n",
		(unsigned long)txq_idx_start, (unsigned long)factor,
		skip ? "true" : "false");

	for (q = 0; q < q_idx; q++) {
		qh = (void *)((u64)va + 0x18 + (u64)q * 0x38);
		qd = (struct hw_fence_queue *)((u64)qdesc + (u64)q * 0x30);

		hwf_dbg(HW_FENCE_DBG_MASK_RM, "[dbg]init queue[%d]\n", q);

		qh->queue_size = queue_bytes;
		qh->pkt_size = pkt;
		qh->start_addr = (u32)(pa + headers_size);
		qh->type = q ? HW_FENCE_QUEUE_TYPE_TX : HW_FENCE_QUEUE_TYPE_RX;

		if (txq_idx_start && q == 0 && !qh->write_index) {
			if (skip)
				qh->tx_wm = txq_idx_start;
			qh->read_index = txq_idx_start;
			qh->write_index = txq_idx_start;
			hwf_dbg(HW_FENCE_DBG_MASK_RM,
				"[dbg]init:TX_QUEUE client:%d rd_idx=%s=%lu\n",
				client_idx, skip ? "wr_idx=tx_wm" : "wr_idx",
				(unsigned long)txq_idx_start);
		}

		dsb(st);
		qd->payload = (void *)((u64)va + headers_size);
		qd->size_u32 = queue_bytes;
		qd->hfi_header = qh;
		qd->pa = pa + headers_size;
		qd->rd_wr_idx_factor = (q == 0) ? factor : 1;
		if (q == 0) {
			qd->rd_wr_idx_start = txq_idx_start;
			qd->skip_wr_idx = skip;
		}

		hwf_dbg(HW_FENCE_DBG_MASK_RM,
			"[dbg]init:%s client:%d q[%d] va=0x%pK pa=0x%x hd:0x%pK sz:%u pkt:%d\n",
			q ? "TX_QUEUE" : "RX_QUEUE", client_idx, q,
			(void *)((u64)va + headers_size), (u32)(pa + headers_size),
			(void *)qh, queue_bytes, pkt);

		headers_size += queue_bytes;
	}

	return 0;
}

/*
 * hw_fence_init() -- ROM .text 0x4ee8, 1216 bytes.
 *
 * The full driver bring-up, in ROM order:
 *   0x4f18  hw_fence_utils_parse_dt_props(drv)
 *   0x4f24  hw_fence_utils_alloc_mem(drv)
 *   0x4f44  init_hw_fences_queues(drv, 0, &client->mem, &client->queues[0], 0, 2)
 *   0x4f6c  reserve_mem(LOCKS)      -> drv->lock_va / total_locks
 *   0x4fd0  reserve_mem(TABLE)      -> drv->hw_fences_table / cnt
 *   0x5034  reserve_mem(EVENTS)     -> drv->events_mem / events_cnt
 *   0x5094  hw_fence_utils_map_ipcc(drv)
 *   0x50a0  hw_fence_utils_map_qtime(drv)
 *   0x50ac  hw_fence_debug_debugfs_register(drv)
 *   0x50b8  hw_fence_utils_init_virq(drv)
 */
int hw_fence_init(struct hw_fence_drv_data *drv)
{
	unsigned long va;
	u32 size;
	int ret;

	ret = hw_fence_utils_parse_dt_props(drv);
	if (ret) {
		hwf_err(" failed to set dt properties");
		return ret;
	}

	ret = hw_fence_utils_alloc_mem(drv);
	if (ret) {
		hwf_err(" failed to alloc base memory");
		return ret;
	}

	ret = init_hw_fences_queues(drv, 0, &drv->events_mem,
				    (void *)drv->reserved_c8, 2, 0);
	if (ret) {
		hwf_err(" Failure to init ctrl queue");
		return ret;
	}

	/* LOCKS */
	va = 0;
	size = 0;
	ret = hw_fence_utils_reserve_mem(drv, HW_FENCE_MEM_RESERVE_LOCKS,
					 NULL, (void **)&va, &size, 0);
	if (ret) {
		hwf_err(" Failed to reserve clients locks mem %d", ret);
		return ret;
	}
	drv->lock_va = (u64 *)va;
	drv->total_locks = size >> 3;

	/* TABLE */
	va = 0;
	size = 0;
	ret = hw_fence_utils_reserve_mem(drv, HW_FENCE_MEM_RESERVE_TABLE,
					 NULL, (void **)&va, &size, 0);
	if (ret) {
		hwf_err(" Failed to reserve table mem %d", ret);
		return ret;
	}
	drv->hw_fences_table = (u64 *)va;
	drv->hw_fences_table_cnt = size / 0xc;

	/* EVENTS */
	va = 0;
	size = 0;
	ret = hw_fence_utils_reserve_mem(drv, HW_FENCE_MEM_RESERVE_EVENTS,
					 NULL, (void **)&va, &size, 0);
	if (ret) {
		hwf_dbg(HW_FENCE_DBG_MASK_DBG, "[dbgi]Unable to init events\n");
	} else {
		drv->events_mem.virtual_addr = (void *)va;
		drv->events_mem.size = size;
	}

	ret = hw_fence_utils_map_ipcc(drv);
	if (ret) {
		hwf_err(" ipcc regs mapping failed");
		return ret;
	}

	ret = hw_fence_utils_map_qtime(drv);
	if (ret) {
		hwf_err(" qtime reg mapping failed");
		return ret;
	}

	ret = hw_fence_debug_debugfs_register(drv);
	if (ret) {
		hwf_err(" debugfs init failed");
		return ret;
	}

	ret = hw_fence_utils_init_virq(drv);
	if (ret) {
		hwf_err(" virq init failed");
		return ret;
	}

	hwf_dbg(HW_FENCE_DBG_MASK_DBG, "[dbgh]+\n");

	return 0;
}

/*
 * hw_fence_rm_cb() -- ROM .text 0x86f4, 708 bytes.
 *
 * Gunyah resource-manager notifier.  Because rm_nb is embedded at drv+0x1a0,
 * the driver pointer is `nb - 0x1a0` (0x87e8 sub x21,x20,#0x1a0), which is also
 * how peer_name (0x8794 ldur w0,[x20,#-0x4]) and the shared-memory base
 * (0x887c ldur x6,[x20,#-0x70] -> +0x130) are reached.
 *
 *   0x8764/0x876c  cmd != 0x56100008 (GH_RM_NOTIF_VM_STATUS) -> return 0
 *   0x8780/0x8790  payload->vm_status must be 0xb (VM reset) or 2 (VM running)
 *   0x8794/0x879c  ghd_rm_get_vmid(drv->peer_name +0x19c, &peer_vmid)
 *   0x87a8/0x87ac  ghd_rm_get_vmid(GH_PRIMARY_VM == 1, &self_vmid)
 *   0x87b8/0x87c0  peer_vmid != payload->vmid (+0x0) -> not our peer, return 0
 *   0x87c8/0x87cc  vm_status == 0xb -> just log "reset"
 *   vm_status == 2:
 *   0x87dc         gh_cpusys_vm_get_share_mem_info(&mem_info at +0x8, a struct resource)
 *      != 0 -> 0x87f4 hw_fence_gunyah_share_mem(drv, self_vmid, peer_vmid)
 *      == 0 -> 0x887c compare mem_info.start/.end with drv->shmem_res
 *   on success: 0x880c/0x88a8 strb 1 -> drv->mem_shared (+0x118)
 * Always returns 0 (0x88cc mov w0,wzr).
 */
static int hw_fence_rm_cb(struct notifier_block *nb, unsigned long cmd, void *data)
{
	struct hw_fence_drv_data *drv =
		container_of(nb, struct hw_fence_drv_data, rm_nb);
	struct hw_fence_vm_status_notif *notif = data;
	struct resource mem_info = { 0 };
	gh_vmid_t self_vmid = 0;
	gh_vmid_t peer_vmid = 0;
	u64 size;
	int ret;

	hwf_dbg(HW_FENCE_DBG_MASK_RM, "[dbg]cmd:0x%lx ++\n", cmd);

	if (cmd != GH_RM_NOTIF_VM_STATUS)
		return 0;

	hwf_dbg(HW_FENCE_DBG_MASK_RM, "[dbg]payload vm_status:%d\n",
		notif->vm_status);

	if (notif->vm_status != 0xb && notif->vm_status != 0x2)
		return 0;

	if (ghd_rm_get_vmid(drv->peer_name, &peer_vmid))
		return 0;
	if (ghd_rm_get_vmid(GH_PRIMARY_VM, &self_vmid))
		return 0;

	if (peer_vmid != notif->vmid)
		return 0;

	if (notif->vm_status == 0xb) {
		hwf_dbg(HW_FENCE_DBG_MASK_RM, "[dbg]reset\n");
		return 0;
	}

	ret = gh_cpusys_vm_get_share_mem_info(&mem_info);
	if (ret) {
		hwf_dbg(HW_FENCE_DBG_MASK_RM,
			"[dbg]mem not shared ret:%d, attempt share\n", ret);
		ret = hw_fence_gunyah_share_mem(drv, self_vmid, peer_vmid);
		if (ret) {
			hwf_err("failed to share memory");
			return 0;
		}
		drv->mem_shared = 1;
		return 0;
	}

	size = drv->shmem_res.end - drv->shmem_res.start + 1;
	if (mem_info.start != drv->shmem_res.start ||
	    mem_info.end != drv->shmem_res.end) {
		hwf_err("mem-shared mismatch:[0x%x,%d] expected:[0x%x,%d]",
			(u32)mem_info.start,
			(int)(mem_info.end - mem_info.start + 1),
			(u32)drv->shmem_res.start, (int)size);
		return 0;
	}

	drv->mem_shared = 1;

	hwf_dbg(HW_FENCE_DBG_MASK_RM,
		"[dbg]mem_ready: add:0x%x size:%d ret:%d\n",
		(u32)drv->shmem_res.start, (int)size, 0);

	return 0;
}

static int msm_hw_fence_probe(struct platform_device *pdev);
static int msm_hw_fence_remove(struct platform_device *pdev);

static const struct of_device_id msm_hw_fence_dt_match[] = {
	{ .compatible = "qcom,msm-hw-fence" },
	{ }
};
MODULE_DEVICE_TABLE(of, msm_hw_fence_dt_match);

static struct platform_driver msm_hw_fence_driver = {
	.probe = msm_hw_fence_probe,
	.remove = msm_hw_fence_remove,
	.driver = {
		.name = "msm_hw_fence",
		.of_match_table = msm_hw_fence_dt_match,
	},
};

/* msm_hw_fence_probe -- ROM .text 0xb8fc, 680 bytes.
 *   0xb930  if (!pdev) -> -EINVAL
 *   0xb940  if (!of_device_is_compatible("qcom,msm-hw-fence")) -> NOT_MATCH
 *   0xb964  drv = kmalloc(0x2c0)
 *   0xb96c  hw_fence_drv_data = drv; pdev->dev.driver_data = drv
 *   0xb984  drv->dev = &pdev->dev
 *   0xb988  if (hw_fence_driver_enable) hw_fence_init(drv)
 *           else hw_fence_utils_alloc_mem(drv)
 *   0xb9ac  mutex_init(&drv->clients_register_lock)
 *   0xb9b8  drv->initialized = 1
 */
static int msm_hw_fence_probe(struct platform_device *pdev)
{
	struct hw_fence_drv_data *drv;
	int ret;

	if (!pdev)
		return -EINVAL;

	if (!of_device_is_compatible(pdev->dev.of_node, "qcom,msm-hw-fence"))
		return -ENODEV;

	hwf_dbg(HW_FENCE_DBG_MASK_DBG, "[dbgh]+\n");

	drv = kzalloc(sizeof(*drv), GFP_KERNEL);
	if (!drv)
		return -ENOMEM;

	hw_fence_drv_data = drv;
	platform_set_drvdata(pdev, drv);
	drv->dev = &pdev->dev;

	if (hw_fence_driver_enable) {
		ret = hw_fence_init(drv);
		if (ret)
			return ret;
	} else {
		ret = hw_fence_utils_alloc_mem(drv);
		if (ret)
			return ret;
	}

	mutex_init(&drv->clients_register_lock);
	drv->initialized = 1;

	hwf_dbg(HW_FENCE_DBG_MASK_DBG, "[dbgh]-\n");

	return 0;
}

/* msm_hw_fence_remove -- ROM .text 0xbba8, 268 bytes. */
static int msm_hw_fence_remove(struct platform_device *pdev)
{
	struct hw_fence_drv_data *drv = platform_get_drvdata(pdev);

	hwf_dbg(HW_FENCE_DBG_MASK_DBG, "[dbgh]+\n");

	if (drv) {
		drv->initialized = 0;
		hw_fence_drv_data = NULL;
		kfree(drv);
	}

	hwf_dbg(HW_FENCE_DBG_MASK_DBG, "[dbgh]-\n");

	return 0;
}
int msm_hw_fence_pdrv_register(void)
{
	return platform_driver_register(&msm_hw_fence_driver);
}

void msm_hw_fence_pdrv_unregister(void)
{
	platform_driver_unregister(&msm_hw_fence_driver);
}
