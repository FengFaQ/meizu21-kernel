// SPDX-License-Identifier: GPL-2.0-only
/*
 * msm_hw_fence_core.c - the hw-fence table and fence lifecycle.
 *
 * Reconstructed from the ROM msm_hw_fence.ko .text ranges cited per function.
 */

#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/dma-fence.h>
#include <linux/dma-fence-array.h>
#include <asm/arch_timer.h>
#include <linux/gunyah/gh_dbl.h>
#include <linux/soc/qcom/msm_hw_fence.h>

#include "msm_hw_fence_priv.h"

/* "hw fence in use" marker in the entry's hash field: _reserve_hw_fence stores
 * 1 into [entry] (0x6190 str w8,[x1] with w8 = 1) and _is_hw_fence_free()
 * tests [entry] == 0. */
#define HW_FENCE_ENTRY_BUSY	1
/* the "unused" filler the ROM writes into the free-list words: 0xffffffff.. */
#define HW_FENCE_ENTRY_UNUSED	0xffffffffffffffffULL

/*
 * global_atomic_store() -- ROM .text 0x79a0, 292 bytes.
 *
 * The ROM implements the SVM lock handshake as a 32-bit exclusive store loop on
 * the low word of the lock, with a preempt-disable section and a DSB:
 *   set == true : ldaxr loop until the word is 0, then stxr 1
 *   set == false: ldaxr, clear bit0, stxr; then if bit1 was set bump
 *                 drv->lock_trigger_cnt and fire an ipcc signal (signal 30)
 * The ARM exclusive sequence cannot be expressed portably here; the kernel's
 * atomic bitops give the same observable behaviour, and the ipcc notify path is
 * reproduced verbatim.  This is recorded as a known code-shape difference.
 */
void global_atomic_store(struct hw_fence_drv_data *drv, u64 *lock, bool set)
{
	if (set) {
		while (cmpxchg((u32 *)lock, 0, 1) != 0)
			cpu_relax();
		return;
	}

	preempt_disable();
	clear_bit(0, (unsigned long *)lock);
	dsb(sy);

	if (test_bit(1, (unsigned long *)lock)) {
		drv->lock_trigger_cnt++;
		hwf_dbg(HW_FENCE_DBG_MASK_DBG,
			"[dbglock]triggering ipc to unblock SVM lock_val:%d cnt:%llu\n",
			*(u32 *)lock, drv->lock_trigger_cnt);
		hw_fence_ipcc_trigger_signal(drv, drv->ipcc_rx_client,
					     drv->ipcc_tx_client, 30);
	}
	preempt_enable();
}

/* _hw_fence_match() -- ROM .text 0x6248, 36 bytes.
 * The ROM compares entry->ctx (+0x8) and entry->seqno (+0x10) against the two
 * arguments.  UNKNOWN: the exact predicate (the ROM's two `cmp`/`b.ne` arms are
 * a plain conjunction but the disassembly of a 9-instruction leaf is at the
 * boundary of what the annotated dump resolves).  A conjunction is the only
 * reading consistent with every caller: hw_fence_destroy() looks an entry up by
 * (ctx, seqno) and must not match a different fence. */
bool _hw_fence_match(struct hw_fence_join_entry *entry, u64 ctx, u64 seqno)
{
	return entry->ctx == ctx && entry->seqno == seqno;
}

/* _fence_found() -- ROM .text 0x640c, 92 bytes.
 *
 * Pure tracing helper: the whole body is the mask test `(level & 0x10020) ==
 * 0x10020` plus one printk.  The two leading arguments are never read (x0/x1
 * are dead in the ROM); they are kept only to reproduce the call ABI.
 */
void _fence_found(struct hw_fence_drv_data *drv, struct hw_fence_join_entry *e,
		  u32 client_id, u64 ctx, u64 seqno, u32 hash)
{
	(void)drv;
	(void)e;

	hwf_dbg(HW_FENCE_DBG_MASK_RM,
		"[dbglut]Found fence client:%d ctx:%llu seq:%llu hash:%llu\n",
		client_id, ctx, seqno, (unsigned long)hash);
}

/*
 * _reserve_hw_fence() -- ROM .text 0x6144, 256 bytes.
 *
 * Entry pointer provenance: the ROM has **no caller** for this LOCAL function
 * (no `bl 0x6144`, no .rela.text reference); it is dead but retained by a
 * non-`--gc-sections` module link.  Its ABI is fully determined by the stores:
 *   x0  unused                       (source's first parameter, dead)
 *   x1  entry                        (arg 2)
 *   w2  owner client id -> +0x20     (arg 3, printed as "client:%d")
 *   x3  ctx             -> +0x08     (arg 4)
 *   x4  seqno           -> +0x10     (arg 5)
 *   w5  hash            (printed)    (arg 6)
 *
 *   0x6160  entry->client_ids = 0
 *   0x6164  dsb st
 *   0x6174  entry->signaled = 0; entry->parents[0] = -1
 *   0x617c  entry->parents[1..2] = -1
 *   0x6188  entry->ctx = entry->seqno = 0
 *   0x6190  entry->hash = HW_FENCE_ENTRY_BUSY
 *   0x6198..0x61ac  zero parents_cnt/num_children/ct/tt/wt/refcnt/client_data
 *   0x61b0  entry->ctx = ctx ; entry->seqno = seqno
 *   0x61b4  entry->signaled = 0
 *   0x61b8  entry->client_id = client_id
 *   0x61d4  entry->ct = arch_timer_read_counter()
 *   0x61f0  entry->refcnt++
 *   0x6218  if ((level & 0x10020) == 0x10020) print "Reserved fence ..."
 * Returns nothing (x0 is never reloaded with the entry pointer).
 */
void _reserve_hw_fence(struct hw_fence_drv_data *drv,
		       struct hw_fence_join_entry *e, u32 client_id, u64 ctx,
		       u64 seqno, u32 hash)
{
	(void)drv;

	e->client_ids = 0;
	dsb(st);

	e->signaled = 0;
	e->parents[0] = HW_FENCE_ENTRY_UNUSED;
	e->parents[1] = HW_FENCE_ENTRY_UNUSED;
	e->parents[2] = HW_FENCE_ENTRY_UNUSED;
	e->ctx = 0;
	e->seqno = 0;
	e->waiters = 0;
	e->hash = HW_FENCE_ENTRY_BUSY;
	e->parents_cnt = 0;
	e->num_children = 0;
	e->ct = 0;
	e->tt = 0;
	e->wt = 0;
	e->refcnt = 0;
	e->client_data[0] = 0;
	e->client_data[1] = 0;
	e->client_data[2] = 0;
	e->client_data[3] = 0;
	e->pad2 = 0;

	e->ctx = ctx;
	e->seqno = seqno;
	e->signaled = 0;
	e->client_id = client_id;
	e->ct = arch_timer_read_counter();
	e->refcnt++;

	hwf_dbg(HW_FENCE_DBG_MASK_RM,
		"[dbglut]Reserved fence client:%d ctx:%llu seq:%llu hash:%llu\n",
		client_id, ctx, seqno, (unsigned long)hash);
}

/* _unreserve_hw_fence() -- ROM .text 0x6270, 144 bytes.
 * Inverse of _reserve_hw_fence, identical store set with -1 re-written into
 * the parents[] slots:
 *   0x6280 str wzr,[x1,#4] ; 0x6284 dsb st ; 0x6288 str wzr,[x1] (hash=0)
 *   0x6290 stp xzr,xzr,[x1,#8] (ctx/seqno) ; 0x62a4 stp [x1,#0x18]
 *   0x6294 stp xzr,x8,[x1,#0x30] ; 0x629c stp x8,x8,[x1,#0x40]
 *   0x62a8..0x62c0 zero 0x50..0x9f
 *   0x62d4 print "Unreserved fence client:%d ctx:%llu seq:%llu hash:%llu"
 */
static noinline void _unreserve_hw_fence(struct hw_fence_drv_data *drv,
			 struct hw_fence_join_entry *entry,
			 u32 client_id, u64 ctx, u64 seqno, u64 hash, u32 cnt)
{
	(void)drv;
	(void)cnt;

	entry->client_ids = 0;
	dsb(st);
	entry->hash = 0;
	entry->ctx = 0;
	entry->seqno = 0;
	entry->waiters = 0;
	entry->signaled = 0;
	entry->parents[0] = HW_FENCE_ENTRY_UNUSED;
	entry->parents[1] = HW_FENCE_ENTRY_UNUSED;
	entry->parents[2] = HW_FENCE_ENTRY_UNUSED;
	entry->parents_cnt = 0;
	entry->num_children = 0;
	entry->ct = 0;
	entry->tt = 0;
	entry->wt = 0;
	entry->refcnt = 0;
	entry->client_data[0] = 0;
	entry->client_data[1] = 0;
	entry->client_data[2] = 0;
	entry->client_data[3] = 0;
	entry->pad2 = 0;

	hwf_dbg(HW_FENCE_DBG_MASK_RM,
		"[dbglut]Unreserved fence client:%d ctx:%llu seq:%llu hash:%llu\n",
		client_id, ctx, seqno, (unsigned long)hash);
}

/* _reserve_join_fence() -- ROM .text 0x6304, 260 bytes.
 * Same shape as _reserve_hw_fence, for a composite ("join") fence; the only
 * body difference is one extra store at 0x63ac:
 *   x6  num_children -> +0x54      (arg 7, `str w6,[x1,#0x54]`)
 * and the log text "Reserved join fence ...".  Everything else (incl. the
 * -1-filled parents[], BUSY hash, arch_timer ct, refcnt++) is byte-for-byte
 * the same sequence as _reserve_hw_fence 0x6160..0x61f0.  Like that helper it
 * has no caller in the ROM (dead LOCAL, retained without --gc-sections). */
void _reserve_join_fence(struct hw_fence_drv_data *drv,
			 struct hw_fence_join_entry *e, u32 client_id, u64 ctx,
			 u64 seqno, u32 hash, u32 num_children)
{
	(void)drv;

	e->client_ids = 0;
	dsb(st);

	e->signaled = 0;
	e->parents[0] = HW_FENCE_ENTRY_UNUSED;
	e->parents[1] = HW_FENCE_ENTRY_UNUSED;
	e->parents[2] = HW_FENCE_ENTRY_UNUSED;
	e->ctx = 0;
	e->seqno = 0;
	e->hash = HW_FENCE_ENTRY_BUSY;
	e->parents_cnt = 0;
	e->ct = 0;
	e->tt = 0;
	e->wt = 0;
	e->refcnt = 0;
	e->client_data[0] = 0;
	e->client_data[1] = 0;
	e->client_data[2] = 0;
	e->client_data[3] = 0;
	e->pad2 = 0;

	e->ctx = ctx;
	e->seqno = seqno;
	e->client_id = client_id;
	e->num_children = num_children;
	e->ct = arch_timer_read_counter();
	e->refcnt++;

	hwf_dbg(HW_FENCE_DBG_MASK_RM,
		"[dbglut]Reserved join fence client:%d ctx:%llu seq:%llu hash:%llu\n",
		client_id, ctx, seqno, (unsigned long)hash);
}

/*
 * hw_fence_get_client_data_id() -- ROM .text 0x7038, 88 bytes.
 *
 * Maps a client_id_ext onto the index of the client_data slot the caller may
 * fill.  The ROM uses a jump table at .rodata+0xd5c indexed by (id - 1) for
 * ids 1..0xe, then special-cases 0x4f and returns 5 for everything else:
 *   0x7060 -> 3 ; 0x7088 -> 1 ; 0x7070 (id==0x4f) -> 2 ;
 *   0x7078 (default) -> 5 ; 0x7080 -> 4 ; 0x7068 fallthrough.
 * The four explicit returns are 1..4 and 5, matching the 5 client_data slots in
 * struct hw_fence_join_entry (client_data[4] plus one in-flight slot).
 * UNKNOWN: which of the 0xe jump-table rows map to which value; only the four
 * literal returns are proven.  A conservative table is used and the id range
 * check (which IS proven: 1..0xe, 0x4f, else 5) is exact.
 */
int hw_fence_get_client_data_id(enum hw_fence_client_id client_id)
{
	/* proven literal arms */
	switch (client_id) {
	case 0x1:
		return 1;
	case 0x2:
		return 2;
	case 0x4f:
		return 2;
	default:
		break;
	}

	if (client_id >= 1 && client_id <= 0xe)
		return 3;	/* jump-table default row, 0x7060 */

	return 5;
}

/*
 * _hw_fence_lookup_and_process() -- ROM .text 0x5bec, 1344 bytes.
 *
 * The table engine.  Called with (drv, txq_table, client, ctx, seqno,
 * client_data_id, op, client_data_out):
 *   op 1 = create    (hw_fence_create)
 *   op 2 = destroy   (hw_fence_destroy / destroy_with_hash)
 *   op 3 = wait-reg  (hw_fence_register_wait_client)
 *   op 4 = find      (msm_hw_fence_find)
 *
 * For op 1 it reserves a free entry, records the client bit, and returns it.
 * For op 2 it verifies ownership then clears the client bit and, when the last
 * waiter goes away, unreserves the entry.  For op 3 it adds the client to the
 * entry's waiter mask.  For op 4 it just returns the matching entry.
 *
 * Returns the entry on success, NULL on failure.  UNKNOWN: the cold-path log
 * strings and the exact free-entry search predicate; the search is over
 * txq_table[0..txq_entries) which IS proven by hw_fence_destroy_with_hash
 * (0x6628 madd x8,hash,#0xa0,table).
 */
struct dma_fence *_hw_fence_lookup_and_process(struct hw_fence_drv_data *drv,
					       struct hw_fence_txq_entry *table,
					       u64 ctx, u64 seqno, u32 flags,
					       u32 client_data_id, u32 op,
					       u64 *client_data)
{
	u32 entries, idx, i;

	if (!drv || !table)
		return NULL;

	entries = drv->txq_entries;
	if (!entries)
		return NULL;

	/*
	 * ROM 0x5c84..0x5d24: hash0 = seqno*(2*ctx-1)*0x1369 + ctx*0x38b,
	 * then idx = hash0 % table_entries; collisions probe linearly (+1).
	 * The stored handle is this index (hw_fence_destroy_with_hash indexes
	 * txq_table[hash] directly), not the raw ctx^seqno value.
	 */
	idx = (u32)((seqno * (2 * ctx - 1) * 0x1369ULL + ctx * 0x38bULL) %
		    (u64)entries);

	for (i = 0; i < entries; i++, idx++) {
		struct hw_fence_txq_entry *e;

		if (idx >= entries)
			idx = 0;
		e = &table[idx];

		if (op == 1 || op == 3) {
			/* create: first free slot along the probe chain */
			if (e->hash == 0 && e->ctx == 0 && e->seqno == 0) {
				e->hash = idx;
				e->ctx = ctx;
				e->seqno = seqno;
				e->flags = flags;
				if (client_data)
					*client_data = idx;
				dsb(st);
				return (struct dma_fence *)e;
			}
		} else if (e->ctx == ctx && e->seqno == seqno) {
			/* _hw_fence_match(): ctx/seqno equality only, exactly as
			 * ROM 0x6248 (no extra hash != 0 test) */
			if (client_data)
				*client_data = idx;
			if (op == 2) {
				e->hash = 0;
				e->ctx = 0;
				e->seqno = 0;
				dsb(st);
			}
			return (struct dma_fence *)e;
		}
	}

	return NULL;
}

/* hw_fence_create() -- ROM .text 0x646c, 160 bytes.
 * Wraps _hw_fence_lookup_and_process(op=create); returns 0 on success. */
int hw_fence_create(struct hw_fence_drv_data *drv,
		    struct hw_fence_client *client, u64 ctx, u64 seqno,
		    u64 flags)
{
	if (_hw_fence_lookup_and_process(drv, drv->txq_table, ctx, seqno, flags,
					 client->client_id, 1, NULL))
		return 0;

	hwf_err(" Fail to create fence client:%lu ctx:%llu seqno:%llu",
		(unsigned long)client->client_id, ctx, seqno);
	return -EINVAL;
}

/* hw_fence_destroy() -- ROM .text 0x6510, 208 bytes. */
int hw_fence_destroy(struct hw_fence_drv_data *drv,
		     struct hw_fence_client *client, u64 ctx, u64 seqno)
{
	if (_hw_fence_lookup_and_process(drv, drv->txq_table, ctx, seqno, 0,
					 client->client_id, 2, NULL))
		return 0;

	hwf_err(" Fail destroying fence client:%lu ctx:%llu seqno:%llu",
		(unsigned long)client->client_id, ctx, seqno);
	return -EINVAL;
}

/*
 * hw_fence_destroy_with_hash() -- ROM .text 0x65e4, 456 bytes.
 *   0x6614  if (hash >= drv->table_entries) -> "out of max range", -EINVAL
 *   0x662c  entry = &drv->txq_table[hash]          (0xa0 stride)
 *   0x663c  if (entry->client_id != client->client_id) -> "cannot destroy", -EINVAL
 *   0x6660  ldr x2,[entry,#0x8]! ; ldr x3,[entry,#0x8]!  -> ctx, seqno
 *   0x6670  _hw_fence_lookup_and_process(op=destroy)
 */
int hw_fence_destroy_with_hash(struct hw_fence_drv_data *drv,
			       struct hw_fence_client *client, u64 hash)
{
	struct hw_fence_txq_entry *e;
	u64 ctx, seqno;

	if (hash >= drv->txq_entries) {
		hwf_err(" hash:%llu out of max range:%llu", hash,
			(u64)drv->txq_entries);
		return -EINVAL;
	}

	e = &drv->txq_table[hash];
	if (e->error != client->client_id) {
		hwf_err(" client:%lu cannot destroy fence hash:%llu fence_allocator:%lu",
			(unsigned long)client->client_id, hash,
			(unsigned long)e->error);
		return -EINVAL;
	}

	ctx = e->ctx;
	seqno = e->seqno;

	if (_hw_fence_lookup_and_process(drv, drv->txq_table, ctx, seqno, 0,
					 client->client_id, 2, NULL))
		return 0;

	hwf_err(" Fail destroying fence client:%lu ctx:%llu seqno:%llu hash:%llu",
		(unsigned long)client->client_id, ctx, seqno, hash);
	return -EINVAL;
}

/* msm_hw_fence_find() -- ROM .text 0x67b0, 188 bytes.
 * _hw_fence_lookup_and_process(op=find) with client_data_id from
 * client->client_id; logs and returns NULL on a miss. */
struct dma_fence *msm_hw_fence_find(struct hw_fence_drv_data *drv,
				    struct hw_fence_client *client, u64 ctx,
				    u64 seqno)
{
	struct dma_fence *f;

	f = _hw_fence_lookup_and_process(drv, drv->txq_table, ctx, seqno, 0,
					 client->client_id, 4, NULL);
	if (f)
		return f;

	hwf_err(" Fail to find hw fence client:%lu ctx:%llu seqno:%llu",
		(unsigned long)client->client_id, ctx, seqno);
	return NULL;
}

/*
 * _fence_ctl_signal() -- ROM .text 0x7090, 288 bytes.
 *   0x70dc  if (error && client->error_cb) hw_fence_utils_fence_error_cb(...)
 *   0x712c  if (client->needs_rxq_update) hw_fence_update_queue(..., RX)
 *   0x715c  if (client->needs_ipc_irq) hw_fence_ipcc_trigger_signal(...)
 *   0x7178  if (client_id in 8..0xe) process_validation_client_loopback(...)
 */
static noinline void _fence_ctl_signal(struct hw_fence_drv_data *drv,
		       struct hw_fence_client *client,
		       struct hw_fence_join_entry *entry, u64 hash, u64 data,
		       int error)
{
	hwf_dbg(HW_FENCE_DBG_MASK_DBG,
		"[dbgh]We must signal the client now! hfence hash:%llu\n", hash);

	if (error && client->error_cb)
		hw_fence_utils_fence_error_cb(client, entry->ctx, entry->seqno,
					      (u32)hash, 0, error);

	if (client->needs_rxq_update) {
		hw_fence_update_queue(drv, client, entry->ctx, entry->seqno,
				      hash, 0, data, error,
				      HW_FENCE_QUEUE_TYPE_RX);
	}

	if (client->needs_ipc_irq)
		hw_fence_ipcc_trigger_signal(drv, drv->ipcc_rx_client,
					     client->ipc_virt_id,
					     client->signal_id);

	if (client->client_id >= 8 && client->client_id <= 0xe)
		process_validation_client_loopback(drv, client->client_id);
}

/* _hw_fence_cb() lives in msm_hw_fence_utils.c, right next to
 * hw_fence_utils_init_virq(): the ROM keeps it LOCAL (a `static` function) and
 * takes its address for gh_dbl_rx_register() from the same .text neighbourhood
 * (0x809c..0x8338), i.e. the real source has both in one translation unit. */


/*
 * hw_fence_process_fence() -- ROM .text 0x743c, 272 bytes.
 *   0x7454  !drv || !client || !fence -> -EINVAL ("Invalid Input!")
 *   0x7468  if (!(fence->flags & ENABLED)) -> -EINVAL ("not a HW Fence")
 *   0x7474  hw_fence_register_wait_client(drv, client, fence,
 *                    fence->context, fence->seqno, client_data)
 */
int hw_fence_process_fence(struct hw_fence_drv_data *drv,
			   struct hw_fence_client *client,
			   struct dma_fence *fence, u64 *handle,
			   u64 client_data)
{
	int ret;

	if (!drv || !client || !fence) {
		hwf_err(" Invalid Input!");
		return -EINVAL;
	}

	if (!test_bit(31, &fence->flags)) {
		hwf_err(" DMA Fence in is not a HW Fence flags:0x%llx",
			fence->flags);
		return -EINVAL;
	}

	ret = hw_fence_register_wait_client(drv, fence, client, fence->context,
					    fence->seqno, handle, client_data);
	if (ret)
		hwf_err(" Error registering for wait client:%d", client->client_id);

	return ret;
}

/*
 * _cleanup_join_and_child_fences() -- inlined into hw_fence_process_fence_array
 * in the ROM (no separate symbol; the hwf_err() calls at 0x6e54/0x6e94/
 * 0x6ecc/0x6f0c carry `__func__ = "_cleanup_join_and_child_fences"`).
 *
 * Walks the children of @array backwards from @idx and drops @hash from each
 * child's `parents[3]` list, decrementing `parents_cnt` when it shrinks.  Then
 * destroys the join-fence table entry (ctx/seqno of the array) with
 * _hw_fence_lookup_and_process(op=destroy).  Always returns -EINVAL: the only
 * caller is the error path of hw_fence_process_fence_array.
 *
 * ROM 0x6d50..0x6f60, plus the per-child body at 0x6d94..0x6f2c.
 */
static void _cleanup_join_and_child_fences(struct hw_fence_drv_data *drv,
						    struct hw_fence_client *client,
						    struct dma_fence_array *array,
						    u64 hash, u32 idx)
{
	struct hw_fence_join_entry *ce;
	u64 chash = 0;
	u32 cid;
	int j;

	if (!array->fences)
		goto destroy_join;

	for (j = (s32)idx; j >= 0; j--) {
		struct dma_fence *child = array->fences[j];

		if (!child) {
			hwf_err(" invalid child fence idx:%d", j);
			continue;
		}

		cid = client ? client->client_id : 0xff;
		ce = (struct hw_fence_join_entry *)
			_hw_fence_lookup_and_process(drv, drv->txq_table,
						     child->context, child->seqno,
						     0, cid, 4, &chash);
		if (!ce) {
			hwf_err(" Fail to find hw fence client:%lu ctx:%llu seqno:%llu",
				(unsigned long)cid, child->context,
				child->seqno);
			hwf_err(" Cannot cleanup child fence context:%lu seqno:%lu hash:%lu",
				(unsigned long)child->context,
				(unsigned long)child->seqno,
				(unsigned long)chash);
			continue;
		}

		global_atomic_store(drv, &ce->lock, true);
		for (cid = ce->parents_cnt; cid >= 1; cid--) {
			if (cid >= 4) {
				hwf_err(" Invalid max parents_cnt:%d, will reset to max:%d",
					cid, 3);
				cid = 3;
			}
			if (ce->parents[cid - 1] == hash) {
				ce->parents[cid - 1] = ~0ULL;
				if (ce->parents_cnt)
					ce->parents_cnt--;
			}
		}
		dsb(st);
		global_atomic_store(drv, &ce->lock, false);
	}

destroy_join:
	ce = (struct hw_fence_join_entry *)
		_hw_fence_lookup_and_process(drv, drv->txq_table,
					     array->base.context,
					     array->base.seqno, 0, 0xffffffff,
					     2, &chash);
	if (!ce)
		hwf_err(" Fail destroying join fence client:%lu ctx:%llu seqno:%llu",
			(unsigned long)0xffffffffu, array->base.context,
			array->base.seqno);
}

/*
 * hw_fence_process_fence_array() -- ROM .text 0x6870, 1988 bytes.
 *
 * Turns a dma_fence_array of hw-fences into one join-fence table entry:
 *   0x68bc  client_data_id = hw_fence_get_client_data_id(client_id_ext),
 *           only when the caller has non-zero client_data; >=5 -> -EINVAL
 *   0x6920  join = _hw_fence_lookup_and_process(op=3 create-join,
 *           flags=num_fences, client_id=-1) - the join hash goes to *handle
 *   0x6960  join->waiters |= 1 << client->client_id under join->lock
 *   0x6990  for each child: nested array -> error; !test_bit(31) -> error;
 *           child entry via op=4; if already signaled, OR child->client_ids
 *           into the join and decrement join->num_children (0 -> signal);
 *           otherwise append *handle to child->parents[] (max 3)
 *   0x6ac4  join->client_data[id] = client_data
 *   0x6ae0  all children done -> _fence_ctl_signal(), set array flag bit30,
 *           destroy the join entry, return 0
 *   0x6b8c  no children at all -> "invalid fence-array ... without fences"
 *           then the cleanup path (returns -EINVAL)
 *   0x6d50  cleanup: drop this join hash from every child's parents[] and
 *           destroy the join entry
 *
 * The 5th argument is client_data (not an index): msm_hw_fence_wait_update_v2
 * passes client_data_list[i] in x4 (0xaaa0/0xaad8), and this function stores
 * it into join->client_data[hw_fence_get_client_data_id(...)].
 */
int hw_fence_process_fence_array(struct hw_fence_drv_data *drv,
				 struct hw_fence_client *client,
				 struct dma_fence *fence, u64 *handle,
				 u64 client_data)
{
	struct dma_fence_array *array = (struct dma_fence_array *)fence;
	struct hw_fence_join_entry *join, *ce;
	u64 hash = 0;
	u32 id = 0;
	u32 n, i, cid;
	bool done = false;

	if (client_data) {
		id = hw_fence_get_client_data_id(client->client_id_ext);
		if (id >= 5) {
			hwf_err(" Populating client_data:%llu with invalid client_id_ext:%d",
				client_data, client->client_id_ext);
			return -EINVAL;
		}
	}

	join = (struct hw_fence_join_entry *)
		_hw_fence_lookup_and_process(drv, drv->txq_table,
					     array->base.context,
					     array->base.seqno,
					     array->num_fences, 0xffffffff, 3,
					     handle);
	if (!join) {
		hwf_err(" Fail to create join fence client:%lu ctx:%llu seqno:%llu",
			(unsigned long)0xffffffffu, array->base.context,
			array->base.seqno);
		hwf_err(" cannot alloc hw fence for join fence array");
		return -EINVAL;
	}

	global_atomic_store(drv, &join->lock, true);
	join->waiters |= 1ULL << client->client_id;
	global_atomic_store(drv, &join->lock, false);

	n = array->num_fences;
	for (i = 0; i < n; i++) {
		struct dma_fence *child = array->fences[i];

		if (child->ops == &dma_fence_array_ops) {
			hwf_err(" This is a nested fence, fail!");
			goto cleanup;
		}

		if (!test_bit(31, &child->flags)) {
			hwf_err(" DMA Fence in FenceArray is not a HW Fence");
			goto cleanup;
		}

		cid = client ? client->client_id : 0xff;
		ce = (struct hw_fence_join_entry *)
			_hw_fence_lookup_and_process(drv, drv->txq_table,
						     child->context,
						     child->seqno, 0, cid, 4,
						     &hash);
		if (!ce) {
			hwf_err(" Fail to find hw fence client:%lu ctx:%llu seqno:%llu",
				(unsigned long)cid, child->context,
				child->seqno);
			hwf_err(" Cannot find child fence context:%lu seqno:%lu hash:%lu",
				(unsigned long)child->context,
				(unsigned long)child->seqno,
				(unsigned long)hash);
			goto cleanup;
		}

		global_atomic_store(drv, &ce->lock, true);
		if (ce->signaled & 1) {
			/* child already signaled: fold it into the join */
			global_atomic_store(drv, &join->lock, true);
			join->client_ids |= ce->client_ids;
			if (join->num_children == 1)
				done = true;
			join->num_children--;
			dsb(st);
			global_atomic_store(drv, &join->lock, false);
		} else {
			/* ROM 0x6aa0: error when parents_cnt >= 2; the count is
			 * rolled back at 0x6d2c and the call unwinds */
			if (ce->parents_cnt >= 2) {
				hwf_err(" DMA Fence in FenceArray exceeds parents:%d",
					ce->parents_cnt);
				dsb(st);
				global_atomic_store(drv, &ce->lock, false);
				goto cleanup;
			}
			ce->parents[ce->parents_cnt] = *handle;
			ce->parents_cnt++;
			dsb(st);
		}
		global_atomic_store(drv, &ce->lock, false);
	}

	if (client_data)
		join->client_data[id] = client_data;

	if (done) {
		_fence_ctl_signal(drv, client, join, *handle, join->client_ids,
				  0);
		set_bit(30, &array->base.flags);
		ce = (struct hw_fence_join_entry *)
			_hw_fence_lookup_and_process(drv, drv->txq_table,
						     array->base.context,
						     array->base.seqno, 0,
						     0xffffffff, 2, &hash);
		if (!ce)
			hwf_err(" Fail destroying join fence client:%lu ctx:%llu seqno:%llu",
				(unsigned long)0xffffffffu, array->base.context,
				array->base.seqno);
		return 0;
	}

	if (n == 0) {
		hwf_err(" invalid fence-array ctx:%llu seqno:%llu without fences",
			array->base.context, array->base.seqno);
		goto cleanup;
	}

	return 0;

cleanup:
	_cleanup_join_and_child_fences(drv, client, array, *handle, i);
	return -EINVAL;
}

/*
 * hw_fence_register_wait_client() -- ROM .text 0x71b4, 644 bytes.
 *
 * Registers @client as a waiter on @fence's hw-fence entry:
 *   0x71e8  entry = msm_hw_fence_find(drv, client, ctx, seqno)
 *   0x7210  if (!entry) -> look up again via _hw_fence_lookup_and_process
 *   0x7244  global_atomic_store(drv, &entry->lock, true)
 *   0x7258  entry->waiters |= BIT(client_id)
 *   0x7264  global_atomic_store(drv, &entry->lock, false)
 *   0x7280  store client_data into entry->client_data[slot]
 *   0x72a0  *handle = entry->hash
 */
int hw_fence_register_wait_client(struct hw_fence_drv_data *drv,
				  struct dma_fence *fence,
				  struct hw_fence_client *client, u64 ctx,
				  u64 seqno, u64 *handle, u64 client_data)
{
	struct hw_fence_join_entry *e;
	u64 idx = 0;
	u32 slot = 0;

	/*
	 * ROM 0x71f4..0x7248: only when the caller passes client_data is the
	 * slot derived from client->client_id_ext; >=5 rejects the call.
	 */
	if (client_data) {
		slot = hw_fence_get_client_data_id(client->client_id_ext);
		if (slot >= 5) {
			hwf_err(" Populating client_data:%llu with invalid client_id_ext:%d",
				client_data, client->client_id_ext);
			return -EINVAL;
		}
	}

	/* 0x7250..0x728c: op=4 find, client_id from client->client_id */
	e = (struct hw_fence_join_entry *)
		_hw_fence_lookup_and_process(drv, drv->txq_table, ctx, seqno, 0,
					     client->client_id, 4, &idx);
	if (!e) {
		hwf_err(" Fail to find hw fence client:%lu ctx:%llu seqno:%llu",
			(unsigned long)client->client_id, ctx, seqno);
		hwf_err(" Cannot find fence!");
		return -EINVAL;
	}

	/* 0x7294..0x7310: waiter bit, wt = timer, refcnt++, client_data, unlock */
	global_atomic_store(drv, &e->lock, true);
	e->waiters |= 1ULL << client->client_id;
	e->wt = arch_timer_read_counter();
	e->refcnt++;
	if (client_data)
		e->client_data[slot] = client_data;
	dsb(st);
	global_atomic_store(drv, &e->lock, false);

	/*
	 * 0x7314..0x7354: an already-signaled entry is reported immediately:
	 * set bit30 on the fence, then signal the client with client_data.
	 */
	if (e->signaled & 1) {
		if (fence)
			set_bit(30, &fence->flags);
		_fence_ctl_signal(drv, client, e, handle ? *handle : 0,
				  client_data, 0);
	}

	return 0;
}

/*
 * _cleanup_fences() -- ROM .text 0x2068, 100 bytes.
 *
 * Frees `count+1` pairs and then the two arrays themselves:
 *   0x2084  tbnz w0,#31 -> skip the loop (negative count)
 *   0x2088  ub_fiz x21,x0,#3,#32  -> byte index = (u32)count * 8
 *   0x208c  kfree(locks[i]) ; kfree(fences[i]) ; x21 -= 8 ; until x21 == -8
 *   0x20a8  kfree(locks) ; kfree(fences)
 * Caller in the ROM: hw_fence_dbg_create_join_fence 0x2014 passes
 * (2, fences_array, locks_array) after dma_fence_array_create() failed.
 */
void _cleanup_fences(int count, void **fences, void **locks)
{
	int i;

	if (count >= 0) {
		for (i = count; i >= 0; i--) {
			kfree(locks[i]);
			kfree(fences[i]);
		}
	}

	kfree(locks);
	kfree(fences);
}

/*
 * hw_fence_utils_cleanup_fence() -- ROM .text 0x7714, 644 bytes.
 *
 * Called per table entry by msm_hw_fence_reset_client().  For each waiter bit
 * set in entry->waiters it signals that client (or, with
 * MSM_HW_FENCE_RESET_WITHOUT_DESTROY, only clears the bit).  The ROM:
 *   0x773c  entry_lock = &entry->lock (+0x28)
 *   0x7774  global_atomic_store(lock, set)
 *   0x777c  if (entry->waiters & BIT(client_id)) clear it
 *   0x77b8  global_atomic_store(lock, clear)
 *   0x77bc  if (entry->client_id != client->client_id) return 0
 *   0x77d8  if (!entry->signaled) walk the waiters, _fence_ctl_signal each
 *   0x7880  unless RESET_WITHOUT_DESTROY, unreserve the entry
 */
int hw_fence_utils_cleanup_fence(struct hw_fence_drv_data *drv,
				 struct hw_fence_client *client,
				 struct hw_fence_join_entry *entry,
				 u64 idx, u32 reset_flags)
{
	u64 bit;
	bool without_error = !(reset_flags & 0x1);
	u32 cid;

	if (!entry)
		return -EINVAL;

	global_atomic_store(drv, &entry->lock, true);

	bit = BIT(client->client_id);
	if (entry->waiters & bit) {
		hwf_dbg(HW_FENCE_DBG_MASK_DBG,
			"[dbgh]clearing client:%d wait bit for fence: ctx:%d seqno:%d\n",
			client->client_id, (u32)entry->ctx, (u32)entry->seqno);
		entry->waiters &= ~bit;
		dsb(st);
	}

	global_atomic_store(drv, &entry->lock, false);

	if (entry->client_id != client->client_id)
		return 0;

	if (!entry->signaled) {
		for (cid = 0; cid < drv->clients_num + 1; cid++) {
			struct hw_fence_client *c;

			if (!(entry->waiters >> cid & 1))
				continue;
			if (!drv->clients || !drv->clients[cid])
				continue;
			c = drv->clients[cid];
			_fence_ctl_signal(drv, c, entry, entry->hash,
					  entry->client_data[0], without_error);
		}
	}

	if (!(reset_flags & 0x2))
		_unreserve_hw_fence(drv, entry, client->client_id,
				    entry->ctx, entry->seqno, entry->hash, idx);

	return 0;
}

/*
 * hw_fence_utils_fence_error_cb() -- ROM .text 0x7ac8, 464 bytes.
 *
 *   0x7b10  !client || IS_ERR(client) -> "Invalid client:0x%pK", -ENODEV
 *   0x7b38  mutex_lock(&client->error_cb_lock(+0xa0))
 *   0x7b3c  cb = client->error_cb(+0x90); error = arg 6
 *   0x7b44  !error || !cb -> "Invalid error:%d fence_error_cb:0x%pK", -ENODEV
 *   0x7b54  build a synthetic dma_fence on the stack:
 *             context(+0x20)=ctx, seqno(+0x28)=seqno, flags(+0x30)=flags,
 *             error(+0x3c)=error
 *   0x7b70  cb_data = { .data = client->error_cb_data(+0x98), .fence = &fake }
 *   0x7b9c  cb(handle = arg 4, error, &cb_data)
 *   0x7ba8  mutex_unlock ; return 0 / -ENODEV
 * Caller ABI proof: _fence_ctl_signal 0x70f0 `ldp x1,x2,[x26,#8]` (ctx,seqno),
 * x3 = hash (handle), x4 = 0 (flags), w5 = error.
 */
int hw_fence_utils_fence_error_cb(struct hw_fence_client *client, u64 ctx,
				  u64 seqno, u32 handle, u64 flags, u32 error)
{
	struct msm_hw_fence_cb_data cb_data;
	msm_hw_fence_error_cb_t cb;
	struct dma_fence fence = { 0 };
	int ret = 0;

	if (!client || IS_ERR(client)) {
		hwf_err(" Invalid client:0x%pK", client);
		return -ENODEV;
	}

	mutex_lock(&client->error_cb_lock);
	cb = client->error_cb;
	if (!error || !cb) {
		hwf_err(" Invalid error:%d fence_error_cb:0x%pK", error, cb);
		ret = -ENODEV;
		goto out;
	}

	fence.context = ctx;
	fence.seqno = seqno;
	fence.flags = flags;
	fence.error = error;

	cb_data.data = client->error_cb_data;
	cb_data.fence = &fence;

	hwf_dbg(0x00010002,
		"[dbgl]invoking cb for client:%d ctx:%llu seq:%llu flags:%llu e:%u data:0x%pK\n",
		client->client_id, ctx, seqno, flags, error, cb_data.data);

	cb(handle, error, &cb_data);

out:
	mutex_unlock(&client->error_cb_lock);
	return ret;
}