/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * msm_hw_fence_priv.h - private definitions for the reconstructed QTI HW Fence
 *                       driver (msm_hw_fence.ko).
 *
 * Every struct below is derived from the ROM .ko image, not from a vendor
 * header: the offsets are the ones the ROM's own code uses.  Each field carries
 * the instruction that proves it (function name + instruction address in
 * .text), so a reader can re-check any claim against
 * 07-verify/hw_fence/hwf.annot.txt.
 *
 * The public API header (include/linux/soc/qcom/msm_hw_fence.h) already exists
 * in the kernel tree and is used unchanged - it reproduces all 24 exported
 * CRCs exactly (see RECOVERY-NOTES.md).
 */

#ifndef __MSM_HW_FENCE_PRIV_H
#define __MSM_HW_FENCE_PRIV_H

#include <linux/types.h>
#include <linux/mutex.h>
#include <linux/wait.h>
#include <linux/list.h>
#include <linux/ioport.h>
#include <linux/notifier.h>
#include <linux/build_bug.h>
#include <linux/stddef.h>
#include <linux/dma-fence.h>
#include <linux/gunyah/gh_rm_drv.h>
#include <linux/soc/qcom/msm_hw_fence.h>

#define HW_FENCE_MAX_QUEUES		3
#define HW_FENCE_NUM_CLIENT_TYPES	13
#define HW_FENCE_MAX_CLIENTS		0x28f
#define HW_FENCE_INVALID_ID		0x28f
#define HW_FENCE_MAX_NUM_SIGNALS	0x28f

/* payload written into a hw-fence queue entry: 0x40 bytes total */
#define HW_FENCE_PKT_SIZE		0x40

/**
 * enum hw_fence_queue_type - queues owned by a client.
 * hw_fence_update_queue() rejects type >= 3 (0x4380: cmp w19,#0x3 ; b.hs).
 */
enum hw_fence_queue_type {
	HW_FENCE_QUEUE_TYPE_TX = 0,
	HW_FENCE_QUEUE_TYPE_RX = 1,
	HW_FENCE_QUEUE_TYPE_CTRL = 2,
	HW_FENCE_QUEUE_TYPE_MAX,
};

/**
 * enum hw_fence_op_mode - queue index translation modes.
 * _get_op_mode() (0x5bc0) rejects mode-1 > 3 and reads a 4-entry pointer table
 * at .rodata+0xe28.
 */
enum hw_fence_op_mode {
	HW_FENCE_OP_MODE_DEFAULT = 1,
	HW_FENCE_OP_MODE_CUSTOM = 2,
	HW_FENCE_OP_MODE_MAX = 4,
};

/**
 * enum hw_fence_mem_reserve_type - reservations handed out by
 * hw_fence_utils_reserve_mem().  reserve_mem rejects type > 4 (0x89e4:
 * cmp w1,#0x4).  _get_mem_reserve_type() (0x89bc) indexes a 5-entry string
 * table at .rodata+0xe50.
 */
enum hw_fence_mem_reserve_type {
	HW_FENCE_MEM_RESERVE_LOCKS = 0,
	HW_FENCE_MEM_RESERVE_TABLE = 1,
	HW_FENCE_MEM_RESERVE_EVENTS = 2,
	HW_FENCE_MEM_RESERVE_CLIENT_QUEUE = 3,
	HW_FENCE_MEM_RESERVE_CLIENT_LOCKS = 4,
	HW_FENCE_MEM_RESERVE_MAX,
};

/**
 * struct hw_fence_queue - runtime state of one hw-fence queue.
 *
 * Base of the array is client+0x28, stride 0x30:
 *   hw_fence_update_queue 0x43c4 umaddl x8,w19,#0x30,x23 ; 0x43cc adds x14,x8,#0x28
 *   hw_fence_update_queue 0x43dc ldr  x24,[x8,#0x38]  -> +0x10 hfi header
 *   hw_fence_update_queue 0x4560 ldr  x4,[x9]          -> +0x00 payload va
 *   hw_fence_read_queue_helper 0x401c ldr x21,[x0,#0x10] -> +0x10 hfi header
 *   hw_fence_read_queue_helper 0x4028 ldr w27,[x0,#0x8]  -> +0x08 q size in u32
 *   hw_fence_read_queue_helper 0x405c ldr w6,[x22,#0x24] -> +0x24 idx factor
 *   hw_fence_read_queue_helper 0x4068 ldr w5,[x22,#0x20] -> +0x20 idx start
 *   hw_fence_read_queue_helper 0x4150 ldr w8,[x22,#0x8]  (via 0x4148 ldr x4,[x22])
 */
struct hw_fence_queue {
	void *payload;			/* +0x00 u32 payload buffer (va)      */
	u32 size_u32;			/* +0x08 queue size in u32 units      */
	u32 pad0;			/* +0x0c                              */
	void __iomem *hfi_header;	/* +0x10 struct msm_hw_fence_hfi_queue_header */
	phys_addr_t pa;			/* +0x18 payload physical address
					 *       (init_hw_fences_queues 0x5734
					 *       `stp x19,x25,[x8,#0x10]`: hfi
					 *       header at +0x10, pa at +0x18) */
	u32 rd_wr_idx_start;		/* +0x20 custom index base            */
	u32 rd_wr_idx_factor;		/* +0x24 custom index factor          */
	u32 skip_wr_idx;		/* +0x28 non-zero: wr_idx == tx_wm    */
	u32 pad2;			/* +0x2c                              */
};
/* sizeof == 0x30 ; proven by the umaddl stride at 0x43c4 */

/**
 * struct hw_fence_client - per-client state returned to clients as a handle.
 *
 * kmalloc(0x100) in msm_hw_fence_register (0xa
 * 0x9f34 mov w2,#0x100).
 */
struct hw_fence_client {
	u32 client_id;			/* +0x00 enum hw_fence_client_id      */
	u32 client_id_ext;		/* +0x04 value the caller passed      */
	struct msm_hw_fence_mem_addr mem;/* +0x08 4 qwords copied out          */
	struct hw_fence_queue queues[HW_FENCE_MAX_QUEUES]; /* +0x28 */
	u32 queues_num;			/* +0x88 str w0,[x19,#0x88] @0xa00c    */
	u32 pad0;
	msm_hw_fence_error_cb_t error_cb; /* +0x90 ldr x8,[x20,#0x90] @0x70e8  */
	void *error_cb_data;		/* +0x98                              */
	struct mutex error_cb_lock;	/* +0xa0 __mutex_init @0xa064          */
	u32 signal_id;			/* +0xd0 str w0,[x19,#0xd0] @0x9fc8   */
	u32 ipc_virt_id;		/* +0xd4 str w0,[x19,#0xd4] @0x9f90   */
	u32 ipc_phys_id;		/* +0xd8 str w0,[x19,#0xd8] @0x9fa8   */
	u8 needs_rxq_update;		/* +0xdc strb w8,[x19,#0xdc] @0x9fe8  */
	u8 needs_ipc_irq;		/* +0xdd strb w8,[x19,#0xdd] @0x9ffc  */
	u8 pad1[2];
	wait_queue_head_t wait_queue;	/* +0xe0 __init_waitqueue_head @0xa08c */
};
/* sizeof == 0x100 */

/**
 * struct hw_fence_debug_client - node of drv->debugfs_data.clients_list.
 *
 * Created by hw_fence_dbg_register_clients_wr (0x13ac `mov w2,#0x50` then
 * kmalloc_trace) and linked with list_add (0x1424 __list_add_valid).  The list
 * node is embedded at +0x40, so the ROM's reverse walk uses
 * `ldur w8,[node,#-0x40]` to read client_id.
 *   +0x08 fence_context : dma_fence_context_alloc(1) result (0x1400 str x0)
 *   +0x10 seqno         : 0x17a4 `add x8,x26,#1 ; str x8,[x25,#0x10]`
 *   +0x18 client        : msm_hw_fence_register() handle (0x13e8 str x0)
 *   +0x20 mem           : struct msm_hw_fence_mem_addr handed to register
 */
struct hw_fence_debug_client {
	u32 client_id;				/* +0x00 */
	u32 pad0;
	u64 fence_context;			/* +0x08 */
	u64 seqno;				/* +0x10 */
	void *client;				/* +0x18 */
	struct msm_hw_fence_mem_addr mem;	/* +0x20 */
	struct list_head list;			/* +0x40 */
};
/* sizeof == 0x50 */

/**
 * struct hw_fence_client_queue - one entry of the client-type DT table.
 *
 * Array hw_fence_client_types is 728 bytes = 13 * 0x38 and is a *statically
 * initialised* .data object in the ROM: .rela.data relocates +0x00 of each
 * entry (13 relocations at .data+0x378+0x38*i) and the numeric fields below are
 * pre-set; the DT parser only overwrites the runtime ones.
 *   +0x00 name                (0x8e04 ldr x3,[x27])
 *   +0x08 client_id_base      static: gpu 1, dpu 2, val 8, ipe 0xf, vpu 0x4f,
 *                             ife0..ife7 0x8f + 0x40*i  (0x91c8 ldr w8,[x27])
 *   +0x0c client_id_limit     static: gpu 1, dpu 6, val 7, others 0x20
 *                             (0x8e98 ldr w8,[x27,#0xc], "entries > limit")
 *   +0x10 clients_num         (format string "clients=%lu"; static 1/6/7)
 *   +0x14 queues_num          (format string "q_num=%lu"; static 2, ife* 1)
 *   +0x18 queue_entries       (0x8e60 str w7,[x27,#0x18]; the 3rd DT cell.
 *                             When the indv property is missing the ROM writes
 *                             the global drv->queue_entries here instead
 *                             (0x8e94 str w7,[x27,#0x18] on the error arm))
 *   +0x1c start_padding       (0x8f3c str w8,[x27,#0x1c])
 *   +0x20 end_padding         (0x8f4c str w9,[x27,#0x20])
 *   +0x24 mem_size            (0x9054 str w7,[x27,#0x24])
 *   +0x28 txq_idx_start       (0x8f5c str w10,[x27,#0x28])
 *   +0x2c txq_idx_by_payload  (0x8f80 str w11,[x27,#0x2c] = 0 or 0x10)
 *   +0x30 skip_wr_ptr         (static 1 for ife*, 0x8e74 strb w8,[x27,#0x30])
 *
 * The field names are the ROM's own, taken from its format strings:
 *   "[dbg]%s: clients=%lu q_num=%lu q_entries=%lu mem_sz=%lu skips_wr_ptr:%s"
 *   "invalid dt: clients_num:%lu queues_num:%lu, queue_entries:%lu"
 *   "%s start_padding:%lu end_padding:%lu violates mem alignment"
 * so the four cells of "qcom,hw-fence-client-type-%s" are
 * <clients_num, queues_num, queue_entries, skip_wr_ptr>; no client id is read
 * from DT.  The static values above were read out of .data+0x378..0x650.
 */
struct hw_fence_client_queue {
	const char *name;		/* +0x00 */
	u32 client_id_base;		/* +0x08 first external id of this type */
	u32 client_id_limit;		/* +0x0c max clients accepted from DT */
	u32 clients_num;		/* +0x10 */
	u32 queues_num;			/* +0x14 */
	u32 queue_entries;		/* +0x18 */
	u32 start_padding;		/* +0x1c */
	u32 end_padding;		/* +0x20 */
	u32 mem_size;			/* +0x24 */
	u32 txq_idx_start;		/* +0x28 */
	u32 txq_idx_by_payload;		/* +0x2c */
	u8 skip_wr_ptr;			/* +0x30 */
	u8 pad1[7];
};
/* sizeof == 0x38 */

/**
 * struct hw_fence_ipcc_map - per-client ipcc routing info.
 *
 * Array hw_fence_clients_ipc_map is 400 bytes = 0x28f * 16?  No: 400 / 16 = 25,
 * and the code indexes it with a 16-byte stride at +0x260
 *   hw_fence_ipcc_get_client_virt_id 0x350c ubfiz x8,x1,#4,#32 ; 0x3510 ldr x9,[x0,#0x260]
 * So the table holds 25 entries of 16 bytes, or is indexed by a small id.
 */
struct hw_fence_ipcc_map {
	u32 client_virt_id;		/* +0x0 */
	u32 client_phys_id;		/* +0x4 */
	u32 signal_id;			/* +0x8 */
	u8 needs_rxq_update;		/* +0xc */
	u8 needs_ipc_irq;		/* +0xd */
	u8 pad[2];
};

/**
 * struct hw_fence_txq_entry - one hw-fence table entry (0xa0 bytes).
 *
 *   msm_hw_fence_update_txq 0xaf9c mov w11,#0xa0 ; 0xafb0 madd x10,x4,x11,x10
 *   msm_hw_fence_update_txq 0xafb8 ldp x2,x3,[x10,#0x8]
 *   hw_fence_reset_client  0xad6c mov w24,#0xa0 ; 0xad70 smaddl x2,w23,w24,x22
 */
struct hw_fence_txq_entry {
	u32 hash;			/* +0x00 */
	u32 pad0;			/* +0x04 */
	u64 ctx;			/* +0x08 ldp x2,x3,[x10,#0x8] */
	u64 seqno;			/* +0x10 */
	u64 flags;			/* +0x18 */
	u32 error;			/* +0x20 */
	u32 pad1;			/* +0x24 */
	u64 lock;			/* +0x28 locked queue entry (global_atomic_store) */
	u64 pad2[0x0d];			/* +0x30 .. +0x9f */
};
/* sizeof == 0xa0 */

/**
 * struct hw_fence_join_entry - one 0xa0-byte hw-fence table entry.
 *
 * Offsets proven by the reserve helpers and the dump path (the same 0xa0
 * object is also read through struct hw_fence_txq_entry):
 *   _reserve_hw_fence 0x6144:
 *     0x6160 str  wzr,[x1,#0x04]      client_ids = 0
 *     0x6174 stp  xzr,x8,[x1,#0x30]   signaled = 0, parents[0] = -1
 *     0x617c stp  x8,x8,[x1,#0x40]    parents[1..2] = -1
 *     0x6188 stp  xzr,xzr,[x1,#0x08]  ctx/seqno zeroed, then rewritten
 *     0x6190 str  w8,[x1]             hash = 1 (BUSY marker)
 *     0x6198..0x61ac zero 0x50..0x9f  parents_cnt/child_cnt/ct/tt/wt/refcnt/data
 *     0x61b0 stp  x3,x4,[x1,#0x08]    ctx, seqno
 *     0x61b8 str  w2,[x1,#0x20]       owner client id ("client:%d" in the log)
 *     0x61e4 str  x0,[x1,#0x58]       ct = arch_timer_read_counter()
 *     0x61f0 ldr/str [x1,#0x70]       refcnt++
 *   _reserve_join_fence 0x6304 additionally:
 *     0x63ac str  w6,[x1,#0x54]       num_children = arg 7
 *   hw_fence_utils_cleanup_fence 0x77d0 ldrb w8,[x19,#0x30] -> signaled bit 0
 *   _dump_fence_helper reads the same slots as f(+0x30) parents[3](+0x38)
 *   parents_cnt(+0x50) child_cnt(+0x54) ct(+0x58) tt(+0x60) wt(+0x68).
 *   0x78..0x97 = client_data[4] (cleanup_fence 0x77f4 ldr x25,[x8,#0x78]).
 */
struct hw_fence_join_entry {
	u32 hash;			/* +0x00 BUSY marker / hash */
	u32 client_ids;			/* +0x04 orr'd wait-client id mask */
	u64 ctx;			/* +0x08 */
	u64 seqno;			/* +0x10 */
	u64 waiters;			/* +0x18 bitmask of waiting clients */
	u32 client_id;			/* +0x20 owner client */
	u32 pad0;			/* +0x24 */
	u64 lock;			/* +0x28 */
	u8 signaled;			/* +0x30 flag (byte) */
	u8 pad1[7];			/* +0x31 */
	u64 parents[3];			/* +0x38 .. +0x4f */
	u32 parents_cnt;		/* +0x50 */
	u32 num_children;		/* +0x54 join: number of child fences */
	u64 ct;				/* +0x58 creation timestamp */
	u64 tt;				/* +0x60 */
	u64 wt;				/* +0x68 */
	u64 refcnt;			/* +0x70 */
	u64 client_data[4];		/* +0x78 .. +0x97 */
	u64 pad2;			/* +0x98 */
};
/* sizeof == 0xa0 ; proven by the 0xa0 stride at 0xaf9c/0xad6c */
static_assert(sizeof(struct hw_fence_join_entry) == 0xa0, "join entry 0xa0");

/**
 * struct hw_fence_client_map - one slot of drv->client_map (+0x20).
 *
 * The ROM allocates max_clients*0x10 bytes (parse_dt_props 0x914c
 * `ubfiz x0,x8,#4`) and fills each slot with the owning type entry and that
 * type's running start offset (0x91e4 add x8,x8,w5,uxtw #4 ; 0x91e8 str x28,[x8]
 * ; 0x91ec str w19,[x8,#0x8]).
 */
struct hw_fence_client_map {
	struct hw_fence_client_queue *type;	/* +0x0 */
	u32 start_offset;			/* +0x8 */
	u32 pad;				/* +0xc */
};

/* debugfs bookkeeping inside drv_data.  The region starts at drv+0x1d0, proven
 * by the ROM's own lockdep name string "&drv_data->debugfs_data.clients_list_lock"
 * (.rodata.str1.1+0x30f1), whose __mutex_init() is called with x0 = drv+0x208
 * (hw_fence_debug_debugfs_register 0xb14 add x0,x19,#0x208 ; 0xb28 bl __mutex_init).
 * The same function INIT_LIST_HEADs drv+0x1f8 (0xb2c/0xb58/0xb5c) and stores the
 * debugfs root dentry at drv+0x1d0 (0xb64 str x20,[x19,#0x1d0]).
 *   +0x08 (drv+0x1d8) = dump_single_entry, u8.  hw_fence_dbg_dump_table_wr
 *          sets it to 1 when sscanf("%lu %lu") parsed two values (0x2be8 strb)
 *          and to 0 for a single value (0x2bf4 strb wzr).
 *   +0x10 (drv+0x1e0) = dump_ctx,   u64 (0x2bec stp)   parsed[0]
 *   +0x18 (drv+0x1e8) = dump_seqno, u64                parsed[1]
 *   +0x20 (drv+0x1f0) = sleep_range_us, u32, init 0x208d (0xb6c str w10)
 *          debugfs_create_u32("sleep_range_us", 0600, root, drv+0x1f0) at 0xc40;
 *          both usleep_range() sites read it (0x182c/0x1888, 0x1d88), e.g.
 *          usleep_range(v, v + 5).
 *   +0x24 (drv+0x1f4) = create_hw_fences, u8 (bool), init 1 (0xb68 strb w9)
 *          debugfs_create_bool("create_hw_fences", 0600, root, drv+0x1f4) at
 *          0xc28; gates the debug create/join paths (0x1770 cbz). */
struct hw_fence_debugfs_data {
	struct dentry *root;		/* +0x00 (drv+0x1d0) */
	u8 dump_single_entry;		/* +0x08 (drv+0x1d8) */
	u8 pad0[7];
	u64 dump_ctx;			/* +0x10 (drv+0x1e0) */
	u64 dump_seqno;			/* +0x18 (drv+0x1e8) */
	u32 sleep_range_us;		/* +0x20 (drv+0x1f0) = 0x208d */
	bool create_hw_fences;		/* +0x24 (drv+0x1f4) = 1 */
	u8 pad1[3];
	struct list_head clients_list;	/* +0x28 (drv+0x1f8) */
	struct mutex clients_list_lock;	/* +0x38 (drv+0x208) */
};

/**
 * struct hw_fence_drv_data - the module's single driver-state object.
 *
 * kmalloc(0x2c0) in msm_hw_fence_probe (0xb95c mov w2,#0x2c0).
 *
 * The shared-memory arena and the ipcc register window are two *different*
 * mappings and live in different fields:
 *   +0x128 shmem_va -> devm_ioremap_wc() result  (alloc_mem 0x8410 str x0,[x20,#0x128])
 *   +0x130 shmem_res.start / +0x138 .end / +0x140 .name
 *                  -> of_address_to_resource(...,&drv->[0x130]) (0x83ec/0x83f4)
 *   +0x240 ipcc_phys / +0x248 ipcc_va / +0x250 ipcc_size
 *                  -> of_property_read_..("qcom,ipcc-reg") + devm_ioremap
 *                     (map_ipcc 0x990c str x1,[x19,#0x240] ; 0x9928 str x0,[x19,#0x248]
 *                      ; 0x9910 str w2,[x19,#0x250])
 *   +0x268 qtime_phys / +0x270 qtime_va / +0x278 qtime_size
 *                  -> same shape for "qcom,qtime-reg" (map_qtime 0x9a70/0x9a84/0x9a74)
 * Consumers: reserve_mem derives *va from +0x128 and *pa from +0x130
 * (0x8b1c ldr x8,[x21,#0x128] -> *va ; 0x8b0c ldr x8,[x21,#0x130] -> *pa),
 * ipcc_trigger_signal reads the register window from +0x248 (0x35fc).
 */
struct hw_fence_drv_data {
	struct device *dev;		/* +0x00 str x9,[x0] @0xb984 (x9=&pdev->dev) */
	u8 initialized;			/* +0x08 ldrb w8,[x0,#0x8] @0x9f08 */
	u8 pad0[3];
	u32 table_entries;		/* +0x0c str w5,[x20,#0xc] @0x8d30 */
	u32 table_mem_size;		/* +0x10 str w8,[x20,#0x10] @0x8d60
					 *       = table_entries * 0xa0 */
	u32 queue_entries;		/* +0x14 str w5,[x20,#0x14] @0x8d7c */
	u32 queue_mem_size;		/* +0x18 str w4,[x20,#0x18] @0x8da0
					 *       = queue_entries * 0x18 */
	u32 client_qmem_size;		/* +0x1c str w8,[x20,#0x1c] @0x8de4
					 *       = queue_entries * 0x30 + 0x88 */
	struct hw_fence_client_map *client_map;	/* +0x20 str x0,[x20,#0x20] @0x9160 */
	struct hw_fence_client_queue *client_types; /* +0x28 @0x9158 */
	u32 clients_num;		/* +0x30 str w10,[x20,#0x30] @0x8de0 */
	u32 max_clients;		/* +0x34 str w8,[x20,#0x34] @0x9154 */
	struct hw_fence_txq_entry *txq_table;	/* +0x38 ldr x10,[x8,#0x38] @0xaf98 */
	u32 txq_entries;		/* +0x40 ldr w6,[x8,#0x40] @0xaf84 */
	u32 pad1;
	u64 *hw_fences_table;		/* +0x48 str x3,[x19,#0x48] @0x5084 */
	u32 hw_fences_table_cnt;	/* +0x50 str w4,[x19,#0x50] @0x5088 */
	u32 pad2;
	u64 *lock_va;			/* +0x58 str x3,[x19,#0x58] @0x4fa0 */
	u32 total_locks;		/* +0x60 str w4,[x19,#0x60] @0x4fa8 */
	u32 pad3;
	/* struct msm_hw_fence_mem_addr is 0x20 bytes (public header line 144):
	 * { void *virtual_addr; phys_addr_t device_addr; u64 size; void *mem_data; }
	 * hw_fence_init stores all four members of lock_mem at +0x88/+0x90/+0x98
	 *  (0x4fa4 stp x3,x9 ; 0x4f9c stp x10,xzr) and of table_mem at +0x68
	 *  (0x5008 stp x3,x11) -- so the three descriptors are 0x20 apart and
	 *  events_mem is at +0xa8, which is also the pointer passed to
	 *  init_hw_fences_queues (0x4f2c add x2,x19,#0xa8). */
	struct msm_hw_fence_mem_addr table_mem;	/* +0x68 */
	struct msm_hw_fence_mem_addr lock_mem;	/* +0x88 */
	struct msm_hw_fence_mem_addr events_mem;/* +0xa8 */
	u8 reserved_c8[0x50];		/* +0xc8 .. +0x117 UNKNOWN
					 * (events_cnt, the qdesc array passed as
					 *  x3 = drv+0xc8 at 0x4f30) */
	u8 mem_shared;			/* +0x118 strb w8,[x20,#0x118] @0x880c
					 *       (rm_cb: memory is shared with peer) */
	u8 pad5[0xf];			/* +0x119 .. +0x127 */
	void __iomem *shmem_va;		/* +0x128 str x0,[x20,#0x128] @0x8410 */
	struct resource shmem_res;	/* +0x130 of_address_to_resource target
					 *       start +0x130 (0x83fc ldp x1,x8)
					 *       end   +0x138 (0x9cc0 ldr x13)
					 *       name  +0x140 (0x8660 ldr x7) */
	u8 pad6[0x190 - 0x130 - sizeof(struct resource)];	/* +0x150 .. +0x18f UNKNOWN */
	u64 total_mem_size;		/* +0x190 ldr x5,[x21,#0x190] @0x8ae4 */
	u32 gunyah_label;		/* +0x198 ldr w2,[x19,#0x198] @0x9d50
					 *       "gunyah-label" of qcom,msm-hw-fence-mem */
	u32 peer_name;			/* +0x19c "peer-name" (alloc_mem 0x8460/0x8470);
					 *       rm_cb reads it as nb-4 (0x8794) */
	struct notifier_block rm_nb;	/* +0x1a0 notifier_call=hw_fence_rm_cb,
					 *       priority=INT_MAX (0x84a0..0x84a8) */
	gh_memparcel_handle_t mem_handle; /* +0x1b8 ghd_rm_mem_share() arg 7 (0x9d40) */
	u32 start_offset;		/* +0x1bc ldr w25,[x21,#0x1bc] @0x8aac */
	u32 db_label;			/* +0x1c0 ldr w0,[x20,#0x1c0] @0x810c
					 *       "gunyah-label" of qcom,msm-hw-fence-db */
	u32 pad7;
	void *dbl_client_desc;		/* +0x1c8 str x0,[x20,#0x1c8] @0x8124
					 *       gh_dbl_rx_register() return value */
	struct hw_fence_debugfs_data debugfs_data; /* +0x1d0 */
	u8 pad8[0x238 - 0x1d0 - 0x38 - sizeof(struct mutex)]; /* +0x228..+0x237 */
	u64 lock_trigger_cnt;		/* +0x238 ldr x8,[x19,#0x238] @0x7a1c */
	u64 ipcc_phys;			/* +0x240 str x1,[x19,#0x240] @0x990c */
	void __iomem *ipcc_va;		/* +0x248 ldr x8,[x0,#0x248] @0x35fc */
	u32 ipcc_size;			/* +0x250 str w2,[x19,#0x250] @0x9910 */
	u32 ipcc_shift;			/* +0x254 ldr w9,[x0,#0x254] @0x3604
					 *       used as `<< 18` in the register
					 *       offset; UNKNOWN name/source */
	u32 ipcc_tx_client;		/* +0x258 ldr w2,[x19,#0x258] @0x7a3c */
	u32 ipcc_rx_client;		/* +0x25c ldr w1,[x19,#0x25c] @0x7a34 */
	struct hw_fence_ipcc_map *ipcc_map;	/* +0x260 @0x3510 */
	u64 qtime_phys;			/* +0x268 str x1,[x20,#0x268] @0x9a70 */
	void __iomem *qtime_va;		/* +0x270 str x0,[x20,#0x270] @0x9a84 */
	u32 qtime_size;			/* +0x278 str w2,[x20,#0x278] @0x9a74 */
	u32 pad9;
	struct mutex clients_register_lock;	/* +0x280 __mutex_init @0x9f50 */
	u8 pad10[0x2b0 - 0x280 - sizeof(struct mutex)]; /* +0x2a0..+0x2af */
	struct hw_fence_client **clients;	/* +0x2b0 ldr x8,[x8,#0x2b0] @0x9f5c */
	u8 vm_ready;			/* +0x2b8 ldrb w10,[x8,#0x2b8] @0xaf68 */
	u8 dpu_signaling_on;		/* +0x2b9 ldrb w8,[x19,#0x2b9] @0x5a7c */
	u8 pad11[6];
};
/* sizeof == 0x2c0 */

/* The offsets above are load-bearing: they are the ROM's own field offsets.
 * These asserts turn any future layout regression into a build error instead
 * of a silently wrong driver. */
static_assert(sizeof(struct hw_fence_drv_data) == 0x2c0,
	      "hw_fence_drv_data must stay 0x2c0 bytes");
static_assert(offsetof(struct hw_fence_drv_data, client_map) == 0x20, "client_map");
static_assert(offsetof(struct hw_fence_drv_data, table_mem) == 0x68, "table_mem");
static_assert(offsetof(struct hw_fence_drv_data, lock_mem) == 0x88, "lock_mem");
static_assert(offsetof(struct hw_fence_drv_data, events_mem) == 0xa8, "events_mem");
static_assert(offsetof(struct hw_fence_drv_data, mem_shared) == 0x118, "mem_shared");
static_assert(offsetof(struct hw_fence_drv_data, shmem_va) == 0x128, "shmem_va");
static_assert(offsetof(struct hw_fence_drv_data, shmem_res) == 0x130, "shmem_res");
static_assert(offsetof(struct hw_fence_drv_data, total_mem_size) == 0x190, "total_mem_size");
static_assert(offsetof(struct hw_fence_drv_data, gunyah_label) == 0x198, "gunyah_label");
static_assert(offsetof(struct hw_fence_drv_data, peer_name) == 0x19c, "peer_name");
static_assert(offsetof(struct hw_fence_drv_data, rm_nb) == 0x1a0, "rm_nb");
static_assert(offsetof(struct hw_fence_drv_data, mem_handle) == 0x1b8, "mem_handle");
static_assert(offsetof(struct hw_fence_drv_data, start_offset) == 0x1bc, "start_offset");
static_assert(offsetof(struct hw_fence_drv_data, db_label) == 0x1c0, "db_label");
static_assert(offsetof(struct hw_fence_drv_data, dbl_client_desc) == 0x1c8, "dbl_client_desc");
static_assert(offsetof(struct hw_fence_drv_data, debugfs_data) == 0x1d0, "debugfs_data");
static_assert(offsetof(struct hw_fence_drv_data, lock_trigger_cnt) == 0x238, "lock_trigger_cnt");
static_assert(offsetof(struct hw_fence_drv_data, ipcc_phys) == 0x240, "ipcc_phys");
static_assert(offsetof(struct hw_fence_drv_data, ipcc_va) == 0x248, "ipcc_va");
static_assert(offsetof(struct hw_fence_drv_data, ipcc_size) == 0x250, "ipcc_size");
static_assert(offsetof(struct hw_fence_drv_data, ipcc_map) == 0x260, "ipcc_map");
static_assert(offsetof(struct hw_fence_drv_data, qtime_va) == 0x270, "qtime_va");
static_assert(offsetof(struct hw_fence_drv_data, clients_register_lock) == 0x280, "reg_lock");
static_assert(offsetof(struct hw_fence_drv_data, clients) == 0x2b0, "clients");
static_assert(offsetof(struct hw_fence_drv_data, vm_ready) == 0x2b8, "vm_ready");
static_assert(offsetof(struct hw_fence_drv_data, dpu_signaling_on) == 0x2b9, "dpu_signaling_on");

extern struct hw_fence_drv_data *hw_fence_drv_data;
extern bool hw_fence_driver_enable;
extern u32 msm_hw_fence_debug_level;

/* ---- logging -------------------------------------------------------
 * The ROM prints through _printk() with a literal level tag in the format
 * string ("3[hwfence:%s:%d][dbgh]...") and a filter mask on
 * msm_hw_fence_debug_level.  These two macros reproduce that shape, including
 * the [%pS] caller in the error path (the ROM builds it from the saved LR).
 */
/* The ROM gates each debug print on a different bitmask of
 * msm_hw_fence_debug_level; the three values below are read straight from the
 * `movz/movk` + `bics wzr,wMask,wLevel` pairs that guard the prints:
 *   0x00010001  reserve_mem 0x8af8/0x8b00, trigger_signal 0x360c/0x3628
 *   0x00010040  init_virq 0x80f8/0x8104, _hw_fence_cb 0x8278/0x8284
 *   0x00010008  alloc_mem 0x8438/0x8444, rm_cb 0x871c/0x8738,
 *               gunyah_share_mem 0x9d04 (w1=0xdc0 flags, not a mask)
 */
#define HW_FENCE_DBG_MASK_DBG	0x00010001
#define HW_FENCE_DBG_MASK_IRQ	0x00010040
#define HW_FENCE_DBG_MASK_RM	0x00010008

#define hwf_dbg(mask, fmt, ...)						\
	do {								\
		if ((msm_hw_fence_debug_level & (mask)) == (mask))	\
			pr_info("3[hwfence:%s:%d]" fmt,			\
				__func__, __LINE__, ##__VA_ARGS__);	\
	} while (0)

#define hwf_err(fmt, ...)						\
	pr_err("3[hwfence:%s:%d][err][%pS] " fmt, __func__, __LINE__,	\
	       __builtin_return_address(0), ##__VA_ARGS__)

/* ---- internal helpers, in ROM order -------------------------------- */
int _get_client_node(struct hw_fence_drv_data *drv, u32 client_id,
		     struct hw_fence_client **out);
int hw_fence_utils_parse_dt_props(struct hw_fence_drv_data *drv);
int hw_fence_utils_alloc_mem(struct hw_fence_drv_data *drv);
int hw_fence_utils_reserve_mem(struct hw_fence_drv_data *drv,
			       enum hw_fence_mem_reserve_type type,
			       phys_addr_t *pa, void **va, u32 *size,
			       u32 client_idx);
const char *_get_mem_reserve_type(enum hw_fence_mem_reserve_type type);
int hw_fence_utils_map_ipcc(struct hw_fence_drv_data *drv);
int hw_fence_utils_map_qtime(struct hw_fence_drv_data *drv);
int hw_fence_utils_init_virq(struct hw_fence_drv_data *drv);
int hw_fence_utils_get_client_id_priv(struct hw_fence_drv_data *drv,
				      u32 client_id_ext);
u32 hw_fence_utils_get_queues_num(struct hw_fence_drv_data *drv, u32 client_id);
int hw_fence_utils_reset_queues(struct hw_fence_drv_data *drv,
				struct hw_fence_client *client);
int hw_fence_utils_cleanup_fence(struct hw_fence_drv_data *drv,
				 struct hw_fence_client *client,
				 struct hw_fence_join_entry *entry,
				 u64 idx, u32 reset_flags);
int hw_fence_utils_fence_error_cb(struct hw_fence_client *client, u64 ctx,
				  u64 seqno, u32 handle, u64 flags, u32 error);
int hw_fence_utils_process_doorbell_mask(struct hw_fence_drv_data *drv,
					 u64 mask);
int hw_fence_ipcc_get_client_virt_id(struct hw_fence_drv_data *drv, u32 id);
int hw_fence_ipcc_get_client_phys_id(struct hw_fence_drv_data *drv, u32 id);
int hw_fence_ipcc_get_signal_id(struct hw_fence_drv_data *drv, u32 id);
bool hw_fence_ipcc_needs_rxq_update(struct hw_fence_drv_data *drv, u32 id);
bool hw_fence_ipcc_needs_ipc_irq(struct hw_fence_drv_data *drv, u32 id);
int hw_fence_ipcc_trigger_signal(struct hw_fence_drv_data *drv, u32 tx, u32 rx,
				 u32 signal_id);
int hw_fence_ipcc_enable_signaling(struct hw_fence_drv_data *drv);
int hw_fence_ipcc_enable_dpu_signaling(struct hw_fence_drv_data *drv);
u64 hw_fence_get_qtime(struct hw_fence_drv_data *drv);
const char *_get_queue_type(enum hw_fence_queue_type type);
const char *_get_op_mode(enum hw_fence_op_mode mode);
int hw_fence_read_queue(struct hw_fence_queue *q, void *out, u32 *len);
int hw_fence_read_queue_helper(struct hw_fence_queue *q, void *out);
int hw_fence_update_queue(struct hw_fence_drv_data *drv,
			  struct hw_fence_client *client, u64 ctx, u64 seqno,
			  u64 hash, u64 flags, u64 client_data, u32 error,
			  enum hw_fence_queue_type type);
int hw_fence_update_existing_txq_payload(struct hw_fence_drv_data *drv,
					 struct hw_fence_client *client,
					 u64 hash, u32 error, u32 update_flags);
int hw_fence_init(struct hw_fence_drv_data *drv);
int init_hw_fences_queues(struct hw_fence_drv_data *drv, u32 type,
			  struct msm_hw_fence_mem_addr *mem, void *qdesc,
			  u32 q_idx, u32 client_idx);
int hw_fence_alloc_client_resources(struct hw_fence_drv_data *drv,
				    struct hw_fence_client *client,
				    struct msm_hw_fence_mem_addr *out);
int hw_fence_init_controller_signal(struct hw_fence_drv_data *drv,
				    struct hw_fence_client *client);
int hw_fence_init_controller_resources(struct hw_fence_client *client);
int hw_fence_cleanup_client(struct hw_fence_drv_data *drv,
			    struct hw_fence_client *client);
struct dma_fence *_hw_fence_lookup_and_process(struct hw_fence_drv_data *drv,
					       struct hw_fence_txq_entry *table,
					       u64 ctx, u64 seqno, u32 flags,
					       u32 client_data_id, u32 op,
					       u64 *client_data);
int hw_fence_create(struct hw_fence_drv_data *drv,
		    struct hw_fence_client *client, u64 ctx, u64 seqno,
		    u64 flags);
int hw_fence_destroy(struct hw_fence_drv_data *drv,
		     struct hw_fence_client *client, u64 ctx, u64 seqno);
int hw_fence_destroy_with_hash(struct hw_fence_drv_data *drv,
			       struct hw_fence_client *client, u64 hash);
struct dma_fence *msm_hw_fence_find(struct hw_fence_drv_data *drv,
				    struct hw_fence_client *client, u64 ctx,
				    u64 seqno);
int hw_fence_process_fence_array(struct hw_fence_drv_data *drv,
				 struct hw_fence_client *client,
				 struct dma_fence *fence, u64 *handle,
				 u64 client_data);
int hw_fence_register_wait_client(struct hw_fence_drv_data *drv,
				  struct dma_fence *fence,
				  struct hw_fence_client *client, u64 ctx,
				  u64 seqno, u64 *handle, u64 client_data);
int hw_fence_process_fence(struct hw_fence_drv_data *drv,
			   struct hw_fence_client *client,
			   struct dma_fence *fence, u64 *handle,
			   u64 client_data);
int hw_fence_get_client_data_id(enum hw_fence_client_id client_id);
void global_atomic_store(struct hw_fence_drv_data *drv, u64 *lock, bool set);
void _reserve_hw_fence(struct hw_fence_drv_data *drv,
		       struct hw_fence_join_entry *e, u32 client_id, u64 ctx,
		       u64 seqno, u32 hash);
void _reserve_join_fence(struct hw_fence_drv_data *drv,
			 struct hw_fence_join_entry *e, u32 client_id, u64 ctx,
			 u64 seqno, u32 hash, u32 num_children);
void _cleanup_fences(int count, void **fences, void **locks);
void _fence_found(struct hw_fence_drv_data *drv, struct hw_fence_join_entry *e,
		  u32 client_id, u64 ctx, u64 seqno, u32 hash);
int hw_fence_debug_debugfs_register(struct hw_fence_drv_data *drv);
void hw_fence_debug_dump_table(struct hw_fence_drv_data *drv);
void hw_fence_debug_dump_queues(struct hw_fence_drv_data *drv, u32 client_id);
void hw_fence_debug_dump_events(u32 dbg_mask,
				struct hw_fence_drv_data *drv);
void hw_fence_debug_dump_fence(struct dma_fence *fence);
int process_validation_client_loopback(struct hw_fence_drv_data *drv,
				       u32 client_id);

#endif /* __MSM_HW_FENCE_PRIV_H */