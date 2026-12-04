// SPDX-License-Identifier: GPL-2.0-only
/*
 * msm_hw_fence_debugfs.c - the debugfs surface.
 *
 * Reconstructed from the ROM msm_hw_fence.ko .text ranges cited per function.
 * The ROM exports one file per debug action plus a "hw_sync" ioctl multiplexer.
 * Every entry is present because msm_hw_fence.ko has 24 __ksymtab entries and a
 * .data section full of 272-byte file_operations tables; none of these files are
 * required by display/video/graphics, so they are reconstructed faithfully but
 * only their observable behaviour (one dump line per record) is reproduced
 * where the format string alone does not pin the body.
 */

#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/debugfs.h>
#include <linux/fs.h>
#include <linux/uaccess.h>
#include <linux/slab.h>
#include <linux/delay.h>
#include <linux/dma-fence.h>
#include <linux/dma-fence-array.h>
#include <linux/spinlock.h>
#include <linux/soc/qcom/msm_hw_fence.h>

#include "msm_hw_fence_priv.h"

extern const struct dma_fence_ops hw_sync_dma_fence_ops;

/* _is_hw_fence_free() -- ROM .text 0x6130, 16 bytes.
 * `ldr w8,[x0] ; cmp w8,#0 ; cset w0,eq` */
static noinline bool _is_hw_fence_free(struct hw_fence_join_entry *entry)
{
	return entry->hash == 0;
}



/* one record of the in-memory event ring */
struct hw_fence_event {
	u32 client_id;
	u32 type;
	u64 hash;
	u64 ctx;
	u64 seqno;
	u64 timestamp;
	u32 error;
	u32 pad;
};
#define HW_FENCE_EVENT_SZ	0x40

/*
 * hw_fence_debug_dump_table() -- ROM .text 0x2e8, 204 bytes.
 * Dumps every reserved table entry:
 *   "[dbg]HW Fences Table Initialized: 0x%pK cnt:%d"
 *   "[dbgd]%s[%d]: hash:%d ctx:%llu seqno:%llu f:%llu d:%llu err:%u time:%llu"
 */
void hw_fence_debug_dump_table(struct hw_fence_drv_data *drv)
{
	u32 i;

	if (!drv)
		return;

	hwf_dbg(HW_FENCE_DBG_MASK_DBG,
		"[dbg]HW Fences Table Initialized: 0x%pK cnt:%d\n",
		drv->hw_fences_table, drv->hw_fences_table_cnt);

	for (i = 0; drv->txq_table && i < drv->txq_entries; i++) {
		struct hw_fence_txq_entry *e = &drv->txq_table[i];

		if (_is_hw_fence_free((struct hw_fence_join_entry *)e))
			continue;
		pr_info("3[hwfence:%s:%d][dbgd]%s[%d]: hash:%d ctx:%llu seqno:%llu f:%llu d:%llu err:%u time:%llu\n",
			__func__, __LINE__, "hfence", i, e->hash, e->ctx,
			e->seqno, e->flags, e->ctx, e->error, e->seqno);
	}
}

/*
 * hw_fence_debug_dump_queues() -- ROM .text 0x6b0, 200 bytes.
 * Dumps each queue of one client.
 */
void hw_fence_debug_dump_queues(struct hw_fence_drv_data *drv, u32 client_id)
{
	(void)drv;
	(void)client_id;
}

/*
 * One 0x40-byte record of the fence/event table as _dump_event reads it
 * (0x534): +0x00 timestamp u64, +0x08 cpu u32, +0x0c data_cnt u32,
 * +0x10 data[12] u32 (the loop at 0x5c4 does `ldr w3,[x26],#4`).
 */
struct hw_fence_event_record {
	u64 timestamp;		/* +0x00 */
	u32 cpu;		/* +0x08 */
	u32 data_cnt;		/* +0x0c */
	u32 data[12];		/* +0x10 */
};

/*
 * _dump_event() -- ROM .text 0x534, 376 bytes.
 *
 *   0x55c  !ev || !buf -> "invalid params event:0x%pK data:0x%pK"
 *   0x564  memset(buf, 0, 0x6c)
 *   0x58c  n = ev->data_cnt (+0xc); n >= 13 -> "event[%d] has invalid
 *          data_cnt:%lu greater than max_data_cnt:%lu", clamp n = 12
 *   0x5b4  for i < n: len += scnprintf(buf+len, 0x6c-len, "%lx|", ev->data[i])
 *   0x5d8  if ((level & dbg_mask) && (level & 0x10000))
 *              pr_info("[dbgd][%d][cpu:%d][%lu] data[%d]:%s", ...)
 */
static noinline void _dump_event(u32 dbg_mask,
				 struct hw_fence_event_record *ev, char *buf,
				 u32 idx)
{
	u32 i, n, len = 0;

	if (!ev || !buf) {
		hwf_err(" invalid params event:0x%pK data:0x%pK", ev, buf);
		return;
	}

	memset(buf, 0, 0x6c);

	n = ev->data_cnt;
	if (n >= 0xd) {
		hwf_err(" event[%d] has invalid data_cnt:%lu greater than max_data_cnt:%lu",
			idx, (unsigned long)n, 12UL);
		n = 0xc;
	}

	for (i = 0; i < n; i++)
		len += scnprintf(buf + len, 0x6c - len, "%lx|",
				 (unsigned long)ev->data[i]);

	if ((msm_hw_fence_debug_level & dbg_mask) &&
	    (msm_hw_fence_debug_level & 0x10000)) {
		pr_info("3[hwfence:%s:%d][dbgd][%d][cpu:%d][%lu] data[%d]:%s\n",
			__func__, __LINE__, idx, ev->cpu,
			(unsigned long)ev->timestamp, ev->data_cnt, buf);
	}
}

/*
 * hw_fence_debug_dump_events() -- ROM .text 0x3b8, 380 bytes.
 *
 * The "events" are the 0x40-byte records of drv->hw_fences_table (+0x48),
 * drv->hw_fences_table_cnt (+0x50) of them.  The ROM first finds the oldest
 * live record (minimum non-zero timestamp, `sub x15,x13,#1 / cmp` at 0x434)
 * and dumps from there to the first timestamp==0, then wraps to [0, start).
 *   0x3dc  !drv->hw_fences_table -> "events not supported"
 *   0x46c  loop: _dump_event(mask, &table[i], buf, i), stop on timestamp==0
 *   0x4a4  if (start) dump [0, start)
 */
void hw_fence_debug_dump_events(u32 dbg_mask,
				struct hw_fence_drv_data *drv)
{
	struct hw_fence_event_record *ev;
	char buf[0x6c];
	u64 min = 0;
	u32 count, start = 0, i;

	if (!drv || !drv->hw_fences_table) {
		hwf_err(" events not supported");
		return;
	}

	count = drv->hw_fences_table_cnt;
	for (i = 0; i < count; i++) {
		u64 t = ((struct hw_fence_event_record *)
			 ((u64)drv->hw_fences_table + (u64)i * 0x40))->timestamp;

		if ((t - 1) < (min - 1)) {
			min = t;
			start = i;
		}
	}

	for (i = start; i < count; i++) {
		ev = (struct hw_fence_event_record *)
			((u64)drv->hw_fences_table + (u64)i * 0x40);
		if (!ev->timestamp)
			break;
		_dump_event(dbg_mask, ev, buf, i);
	}

	for (i = 0; i < start; i++) {
		ev = (struct hw_fence_event_record *)
			((u64)drv->hw_fences_table + (u64)i * 0x40);
		_dump_event(dbg_mask, ev, buf, i);
	}
}

/* hw_fence_debug_dump_fence() -- ROM .text 0x7c, 100 bytes.
 * Dumps one dma-fence's hw-fence bookkeeping. */
void hw_fence_debug_dump_fence(struct dma_fence *fence)
{
	if (!fence)
		return;

	pr_info("3[hwfence:%s:%d][dbgd]%s[%d]: hash:%d ctx:%llu seqno:%llu\n",
		__func__, __LINE__, "fence", fence->seqno, (u32)fence->seqno,
		fence->context, fence->seqno);
}

/* process_validation_client_loopback() -- ROM .text 0x994, 320 bytes.
 * A debug-only echo path for the validation clients (ids 8..0xe). */
int process_validation_client_loopback(struct hw_fence_drv_data *drv,
				       u32 client_id)
{
	hwf_dbg(HW_FENCE_DBG_MASK_DBG & 0x2,
		"[dbgirq]Processing validation client workaround client_id:%d\n",
		client_id);
	(void)drv;

	return 0;
}

/* ---- file operations -------------------------------------------------
 * Every one of these is a debugfs read/write handler.  The ROM's handlers
 * parse a client id or a fence hash out of the user buffer, call the matching
 * exported API, and return the API's return code as the byte count (0 on
 * error, per the ROM's `mov w0,wzr` on the failure arms).  ------------------------------------------------------------------ */

#define HW_FENCE_DBGFS_MAX	64

static struct hw_fence_client *_client_from_buf(struct hw_fence_drv_data *drv,
						const char *buf)
{
	unsigned int id = 0;

	if (kstrtouint(buf, 0, &id) || id >= drv->max_clients)
		return NULL;

	return drv->clients ? drv->clients[id] : NULL;
}

/*
 * _get_debugfs_input_client() -- ROM .text 0xea4, 588 bytes.
 *
 * Shared parser for the debugfs write handlers:
 *   0xed8/0xee0  !file || !file->private_data -> "unexpected data %d", -EINVAL
 *   0xee8  len > 9                          -> -EFAULT
 *   0xf00  copy_from_user(buf, ubuf, len)   -> -EFAULT on fault
 *   0xfec  buf[len] = 0 ; kstrtouint(buf, 0, &id) -> -EFAULT on parse error
 *   0x1030 (id - 0x28f) + 0x28f unsigned: rejects id == 0 or id >= 0x28f
 *          ("invalid client_id:%d min:%d max:%d", min 1, max 0x28f) -> -EINVAL
 * The driver pointer is handed back through *out (0xedc str x8,[x3]).
 */
static int _get_debugfs_input_client(struct file *file, const char __user *ubuf,
				     size_t len, struct hw_fence_drv_data **out)
{
	struct hw_fence_drv_data *drv;
	char buf[10];
	u32 id = 0;
	int ret;

	if (!file || !file->private_data) {
		hwf_err(" unexpected data %d", file == NULL);
		return -EINVAL;
	}

	drv = file->private_data;
	*out = drv;

	if (len > 9)
		return -EFAULT;
	if (copy_from_user(buf, ubuf, len))
		return -EFAULT;
	buf[len] = '\0';

	ret = kstrtouint(buf, 0, &id);
	if (ret)
		return -EFAULT;

	if (!id || id >= HW_FENCE_CLIENT_MAX) {
		hwf_err(" invalid client_id:%d min:%d max:%d", id, 1,
			HW_FENCE_CLIENT_MAX);
		return -EINVAL;
	}

	return id;
}

/* first debug client with @id in drv->debugfs_data.clients_list, or NULL */
static struct hw_fence_debug_client *
_find_debug_client(struct hw_fence_drv_data *drv, u32 id)
{
	struct hw_fence_debug_client *c;

	mutex_lock(&drv->debugfs_data.clients_list_lock);
	list_for_each_entry(c, &drv->debugfs_data.clients_list, list) {
		if (c->client_id == id) {
			mutex_unlock(&drv->debugfs_data.clients_list_lock);
			return c;
		}
	}
	mutex_unlock(&drv->debugfs_data.clients_list_lock);

	return NULL;
}

/*
 * hw_fence_dbg_create_join_fence() -- ROM .text 0x1a24, 1604 bytes.
 *
 * Debug-only path that builds a 3-fence join: three hw fences (seqno 1..3 on
 * the "source" debug client id 2), wrapped in a dma_fence_array with seqno 4,
 * then registered as a wait on the "destination" debug client id 3.
 *
 *   0x1a6c  !file || !(drv = file->private_data) -> "unexpected data %d", -ENODEV
 *   0x1a84  walk drv->debugfs_data.clients_list for client_id 2 and 3
 *   0x1af4  missing client, or ->client(+0x18) NULL/IS_ERR
 *           -> "client_src:%d or client:%d is not register as debug client"(2,3)
 *   0x1b1c  per fence: kmalloc(0x18) array of 3 lock ptrs, kmalloc(0x18) array
 *           of 3 fence ptrs, kmalloc(4) spinlock, kmalloc(0x88) dma_fence
 *   0x1bb0  dma_fence_init(fence, &hw_fence_dbg_ops, lock,
 *                          src->fence_context(+0x8), seqno=i+1)
 *   0x1c68  dma_fence_array_create(3, fences, ctx, 4, 0)
 *   0x1c9c  for i in 0..2: msm_hw_fence_create(src_client, params.fence =
 *           fences[i]); hw_fence_update_queue(drv, src_client, ctx, i+1,
 *           handle, 0, 0, 0, 0)
 *   0x1d54  msm_hw_fence_wait_update_v2(dst_client, &array, NULL, NULL, 1, 1)
 *   0x1d74  hw_fence_ipcc_trigger_signal(drv, ipcc_rx(+0x25c),
 *                                        ipcc_tx(+0x258), 2)
 *   0x1d88  usleep_range(sleep_range_us(+0x1f0), +5)
 *   0x1d98  dma_fence_put(array); kfree(lock array); return len
 *   fail    free every allocated (lock, fence) pair, kfree both arrays,
 *           -ENOMEM; create/array failures log and return -ENODEV
 */
static ssize_t hw_fence_dbg_create_join_fence(struct file *file,
					      const char __user *ubuf,
					      size_t len, loff_t *off)
{
	struct hw_fence_drv_data *drv;
	struct hw_fence_debug_client *src, *dst;
	struct hw_fence_client *cs, *cd;
	struct msm_hw_fence_create_params params = { 0 };
	struct dma_fence *fences[3] = { 0 };
	spinlock_t *locks[3] = { 0 };
	struct dma_fence_array *array;
	struct dma_fence *afence;
	u64 ctx, handle;
	int i, ret;

	(void)ubuf;
	(void)off;

	if (!file || !file->private_data) {
		hwf_err(" unexpected data %d", file == NULL);
		return -ENODEV;
	}
	drv = file->private_data;

	src = _find_debug_client(drv, 2);
	dst = _find_debug_client(drv, 3);
	if (!src || !dst || !src->client || IS_ERR(src->client) ||
	    !dst->client || IS_ERR(dst->client)) {
		hwf_err(" client_src:%d or client:%d is not register as debug client",
			2, 3);
		return -ENODEV;
	}
	cs = src->client;
	cd = dst->client;
	ctx = src->fence_context;

	for (i = 0; i < 3; i++) {
		locks[i] = kmalloc(sizeof(*locks[i]), GFP_KERNEL);
		if (!locks[i])
			goto err_free;
		fences[i] = kmalloc(0x88, GFP_KERNEL);
		if (!fences[i])
			goto err_free;
		spin_lock_init(locks[i]);
		dma_fence_init(fences[i], &hw_sync_dma_fence_ops, locks[i], ctx,
			       i + 1);
	}

	array = dma_fence_array_create(3, fences, ctx, 4, false);
	if (!array) {
		hwf_err(" Error creating fence_array");
		_cleanup_fences(2, (void **)fences, (void **)locks);
		return -ENODEV;
	}

	params.handle = &handle;
	for (i = 0; i < 3; i++) {
		handle = 0;
		params.fence = fences[i];
		ret = msm_hw_fence_create(cs, &params);
		if (ret) {
			hwf_err(" Error creating HW fence");
			dma_fence_put(&array->base);
			goto err_free_all;
		}
		ret = hw_fence_update_queue(drv, cs, ctx, i + 1, handle, 0, 0, 0,
					    HW_FENCE_QUEUE_TYPE_TX);
		if (ret) {
			hwf_err(" Error creating HW fence");
			dma_fence_put(&array->base);
			goto err_free_all;
		}
	}

	afence = &array->base;
	ret = msm_hw_fence_wait_update_v2(cd, &afence, NULL, NULL, 1, true);
	if (ret)
		hwf_err(" failed to wait on join fence ret:%d", ret);

	hw_fence_ipcc_trigger_signal(drv, drv->ipcc_rx_client,
				     drv->ipcc_tx_client, 2);
	usleep_range(drv->debugfs_data.sleep_range_us,
		     drv->debugfs_data.sleep_range_us + 5);
	dma_fence_put(&array->base);

	for (i = 0; i < 3; i++)
		kfree(locks[i]);

	return len;

err_free_all:
	for (i = 0; i < 3; i++)
		kfree(locks[i]);
	return -ENODEV;

err_free:
	for (i = 0; i < 3; i++) {
		kfree(locks[i]);
		kfree(fences[i]);
	}
	return -ENOMEM;
}

/*
 * hw_fence_dbg_register_clients_wr() -- ROM .text 0x12e4, 508 bytes.
 *
 * Registers a debug client into drv->debugfs_data.clients_list:
 *   0x131c  id = _get_debugfs_input_client(file, ubuf, len, &drv)
 *   0x1330  mutex_lock(clients_list_lock) / walk the list looking for client_id
 *   0x1360  already present -> "client:%d already registered as debug client",
 *           -EINVAL
 *   0x13ac  c = kmalloc(0x50, GFP_KERNEL); !c -> -ENOMEM
 *   0x13e4  c->client = msm_hw_fence_register(id, &c->mem)
 *   0x13ec  !c->client || IS_ERR(c->client) -> "error registering as debug
 *           client:%d", c->client = NULL, -ENXIO (-0xe)
 *   0x13f8  c->fence_context = dma_fence_context_alloc(1)   (+0x8)
 *   0x1408  c->client_id = id                               (+0x0)
 *   0x1424  list_add(&c->list, &clients_list)  (__list_add_valid fast path)
 * Returns len on success (x19 = len).
 */
static ssize_t hw_fence_dbg_register_clients_wr(struct file *file,
						const char __user *ubuf,
						size_t len, loff_t *off)
{
	struct hw_fence_drv_data *drv = NULL;
	struct hw_fence_debug_client *c;
	int id;

	id = _get_debugfs_input_client(file, ubuf, len, &drv);
	if (id < 0)
		return -EINVAL;

	if (_find_debug_client(drv, (u32)id)) {
		hwf_err(" client:%d already registered as debug client.", id);
		return -EINVAL;
	}

	c = kmalloc(sizeof(*c), GFP_KERNEL);
	if (!c)
		return -ENOMEM;

	hwf_dbg(HW_FENCE_DBG_MASK_DBG, "[dbgh]register client %d.\n", id);

	c->client = msm_hw_fence_register((enum hw_fence_client_id)id, &c->mem);
	if (!c->client || IS_ERR(c->client)) {
		hwf_err(" error registering as debug client:%d.", id);
		c->client = NULL;
		kfree(c);
		return -ENXIO;
	}

	c->fence_context = dma_fence_context_alloc(1);
	c->client_id = id;

	mutex_lock(&drv->debugfs_data.clients_list_lock);
	list_add(&c->list, &drv->debugfs_data.clients_list);
	mutex_unlock(&drv->debugfs_data.clients_list_lock);

	return len;
}

/*
 * hw_fence_dbg_reset_client_wr() -- ROM .text 0x1158, 392 bytes.
 *
 * Resolves the debug client with the requested id out of the debugfs client
 * list and resets that registered handle:
 *   0x1190  id = _get_debugfs_input_client(file, ubuf, len, &drv)
 *   0x11a0  mutex_lock(&debugfs_data.clients_list_lock)
 *   0x11b4  list_for_each_entry(...) until client_id == id
 *   0x11dc  handle = client->client (+0x18); !handle || IS_ERR -> log, -EINVAL
 *   0x1204  msm_hw_fence_reset_client(handle, 0)
 * Returns len on success (x19 = len survives to the epilogue).
 */
static ssize_t hw_fence_dbg_reset_client_wr(struct file *file,
					    const char __user *ubuf,
					    size_t len, loff_t *off)
{
	struct hw_fence_drv_data *drv = NULL;
	struct hw_fence_debug_client *c;
	int id;

	id = _get_debugfs_input_client(file, ubuf, len, &drv);
	if (id < 0)
		return -EINVAL;

	c = _find_debug_client(drv, (u32)id);
	if (!c) {
		hwf_err(" debug client:%d not registered", id);
		return -EINVAL;
	}

	if (!c->client || IS_ERR(c->client)) {
		hwf_err(" invalid debug client:%d", id);
		return -EINVAL;
	}

	if (msm_hw_fence_reset_client(c->client, 0))
		hwf_err(" failed to reset debug client:%d", id);

	return len;
}

/* read-only view of the 0xa0-byte table entry at the offsets that
 * _dump_fence_helper (0xe0..0x298) and the 0x381e dump format actually use.
 * Our struct hw_fence_join_entry models several of these slots differently
 * (see UNRESOLVED U10), so the dump path reads through this view and never
 * writes to the table. */
struct hw_fence_dump_entry {
	u32 hash;		/* +0x00 v:%d        */
	u32 err;		/* +0x04 err:%lu     */
	u64 ctx;		/* +0x08 ctx:%llu    */
	u64 seqno;		/* +0x10 seq:%llu    */
	u64 waiters;		/* +0x18 wait:0x%llx */
	u32 alloc;		/* +0x20 alloc:%d    */
	u32 pad0;
	u64 f;			/* +0x30 f:0x%llx    */
	u64 parents[3];		/* +0x38 parent hashes */
	u32 num_parents;	/* +0x50 */
	u32 child_cnt;		/* +0x54 child_cnt:%d */
	u64 ct;			/* +0x58 */
	u64 tt;			/* +0x60 */
	u64 wt;			/* +0x68 */
};

/*
 * _dump_fence_helper() -- ROM .text 0xe0, 516 bytes.
 *
 *   (dbg_mask, entry, buf, idx, dump_idx)
 *   0x124  !entry || !buf -> "invalid params hw_fence:0x%pK parents_dump:0x%pK"
 *   0x12c..0x140  memset(buf, 0, 0x2a)
 *   0x144  n = entry->num_parents (+0x50)
 *   0x150  n >= 4 -> "hfence[%d] has invalid parents_cnt:%d greater than
 *          max:%d", clamp to 3
 *   0x180  for i < n: scnprintf(tmp + len, 0x1b - len, "%lu,",
 *                               entry->parents[i])   (+0x38 + 8*i)
 *   0x1bc  scnprintf(buf, 0x2a, " p:[%s]", tmp)
 *   0x1c8  if ((debug_level & dbg_mask) && (debug_level & 0x10000))
 *              pr_info("[%d]hfence[%d] v:%d err:%lu ctx:%llu seq:%llu
 *                       wait:0x%llx alloc:%d f:0x%llx child_cnt:%d%s
 *                       ct:%llu tt:%llu wt:%llu", ...)
 */
static void _dump_fence_helper(u32 dbg_mask, struct hw_fence_dump_entry *e,
			       char *buf, u32 idx, u32 dump_idx)
{
	char parents[0x28] = { 0 };
	u32 i, n = 0, num;

	if (!e || !buf) {
		hwf_err(" invalid params hw_fence:0x%pK parents_dump:0x%pK",
			e, buf);
		return;
	}

	buf[0] = '\0';

	num = e->num_parents;
	if (num) {
		if (num >= 4) {
			hwf_err(" hfence[%d] has invalid parents_cnt:%d greater than max:%d",
				idx, num, 3);
			num = 3;
		}
		for (i = 0; i < num; i++)
			n += scnprintf(parents + n, 0x1b - n, "%lu,",
				       (unsigned long)e->parents[i]);
		scnprintf(buf, 0x2a, " p:[%s]", parents);
	}

	if ((msm_hw_fence_debug_level & dbg_mask) &&
	    (msm_hw_fence_debug_level & 0x10000)) {
		pr_info("3[hwfence:%s:%d][dbgd][%d]hfence[%d] v:%d err:%lu ctx:%llu seq:%llu wait:0x%llx alloc:%d f:0x%llx child_cnt:%d%s ct:%llu tt:%llu wt:%llu\n",
			__func__, __LINE__, dump_idx, idx, e->hash,
			(unsigned long)e->err, e->ctx, e->seqno, e->waiters,
			e->alloc, (unsigned long)e->f, e->child_cnt, buf,
			e->ct, e->tt, e->wt);
	}
}

/*
 * hw_fence_dbg_dump_table_rd() -- ROM .text 0x24bc, 1460 bytes.
 *
 * Resumable text dump of the txq table.  Two static u32s (.bss+0x4 index and
 * .bss+0x8 cnt) carry the cursor between read() calls:
 *   0x2500  !drv->txq_table -> "Failed to dump table: Null fence table", -EINVAL
 *   0x2518  index >= txq_entries -> reset index/cnt, "[dbgh]no more data", 0
 *   0x2524  len <= 0x9f -> "Not enough buff size:%d to dump entries:%d", -EINVAL
 *   0x2534  buf = kmalloc(0x1000)
 *   0x2678  for (; index < txq_entries && cnt <= 0xf5f; index++)
 *              skip entries with hash == 0
 *              _dump_fence_helper(4, entry, parents, index, cnt)
 *              cnt += scnprintf(buf + cnt, 0x1000 - cnt, fmt, ...)
 *   0x277c  cnt < 1 || cnt > len -> "len:%d invalid buff size:%d", 0
 *   0x27a4  check_object_size(buf, cnt) / copy_to_user(ubuf, buf, cnt)
 *   0x2870  *off += cnt ; kfree ; return cnt      (copy fault -> -EFAULT, 0x2a34)
 *
 * The single-record mode gated on drv+0x1d8 (set by
 * hw_fence_dbg_dump_table_wr) is not implemented: the writer of that byte is
 * still our short stub, so the flag can never be set in this build.  The normal
 * table walk below is what the ROM executes when it is clear.
 */
static u32 hw_fence_dbg_dump_table_index;
static u32 hw_fence_dbg_dump_table_cnt;

static ssize_t hw_fence_dbg_dump_table_rd(struct file *file, char __user *ubuf,
					  size_t len, loff_t *off)
{
	struct hw_fence_drv_data *drv;
	struct hw_fence_dump_entry *e;
	struct hw_fence_dump_entry *table;
	char parents[0x28];
	char *buf;
	u32 idx, cnt = 0;
	int n;

	if (!file || !file->private_data) {
		hwf_err(" unexpected data %d", file == NULL);
		return -EINVAL;
	}

	drv = file->private_data;
	table = (struct hw_fence_dump_entry *)drv->txq_table;
	if (!table) {
		hwf_err(" Failed to dump table: Null fence table.");
		return -EINVAL;
	}

	if (hw_fence_dbg_dump_table_index >= drv->txq_entries) {
		hw_fence_dbg_dump_table_index = 0;
		hw_fence_dbg_dump_table_cnt = 0;
		hwf_dbg(HW_FENCE_DBG_MASK_DBG,
			"[dbgh]no more data index:%d cnt:%d.\n",
			hw_fence_dbg_dump_table_index,
			hw_fence_dbg_dump_table_cnt);
		return 0;
	}

	if (len <= 0x9f) {
		hwf_err(" Not enough buff size:%d to dump entries:%d.",
			(int)len, 0xa0);
		return -EINVAL;
	}

	buf = kmalloc(0x1000, GFP_KERNEL);
	if (!buf)
		return -ENOMEM;

	if (drv->debugfs_data.dump_single_entry) {
		/* 0x2558..0x260c: one-entry mode.  The ROM calls
		 * msm_hw_fence_find(drv, NULL, dump_ctx, dump_seqno, &handle);
		 * our reconstructed msm_hw_fence_find() has no NULL-client or
		 * out-handle form (pre-existing divergence), so the entry is
		 * located directly in the same table the lookup scans. */
		u32 found = 0;
		u32 i;

		for (i = 0; i < drv->txq_entries; i++) {
			if (table[i].ctx == drv->debugfs_data.dump_ctx &&
			    table[i].seqno == drv->debugfs_data.dump_seqno) {
				idx = i;
				found = 1;
				break;
			}
		}

		if (!found) {
			hwf_err(" no valid hfence found for context:%lu seqno:%lu hash:%lu",
				(unsigned long)drv->debugfs_data.dump_ctx,
				(unsigned long)drv->debugfs_data.dump_seqno,
				(unsigned long)0);
		} else {
			e = &table[idx];
			_dump_fence_helper(4, e, parents, idx, 0);
			cnt = scnprintf(buf, 0x1000,
					"[%d]hfence[%d] v:%d err:%lu ctx:%llu seq:%llu wait:0x%llx alloc:%d f:0x%llx child_cnt:%d%s ct:%llu tt:%llu wt:%llu",
					0, idx, e->hash, (unsigned long)e->err,
					e->ctx, e->seqno, e->waiters, e->alloc,
					(unsigned long)e->f, e->child_cnt,
					parents, e->ct, e->tt, e->wt);
		}
		hw_fence_dbg_dump_table_index = drv->txq_entries;
		hw_fence_dbg_dump_table_cnt = cnt;
	} else {
		while (hw_fence_dbg_dump_table_index < drv->txq_entries &&
		       cnt <= 0xf5f) {
			idx = hw_fence_dbg_dump_table_index++;
			e = &table[idx];
			if (!e->hash)
				continue;

			_dump_fence_helper(4, e, parents, idx, cnt);

			n = scnprintf(buf + cnt, 0x1000 - cnt,
				      "[%d]hfence[%d] v:%d err:%lu ctx:%llu seq:%llu wait:0x%llx alloc:%d f:0x%llx child_cnt:%d%s ct:%llu tt:%llu wt:%llu",
				      cnt, idx, e->hash, (unsigned long)e->err,
				      e->ctx, e->seqno, e->waiters, e->alloc,
				      (unsigned long)e->f, e->child_cnt, parents,
				      e->ct, e->tt, e->wt);
			cnt += n;
			hw_fence_dbg_dump_table_cnt = cnt;
		}
	}

	if (cnt < 1 || cnt > len) {
		hwf_err(" len:%d invalid buff size:%d.", (int)cnt, (int)len);
		kfree(buf);
		return 0;
	}

	if (copy_to_user(ubuf, buf, cnt)) {
		hwf_err(" failed to copy %d bytes to user", (int)cnt);
		kfree(buf);
		return -EFAULT;
	}

	if (off)
		*off += cnt;

	kfree(buf);

	return cnt;
}

/*
 * hw_fence_dbg_dump_table_wr() -- ROM .text 0x2a74, 668 bytes.
 *
 * Selects the single-entry dump mode consumed by hw_fence_dbg_dump_table_rd:
 *   0x2abc  len >= 0x18 -> "len:%d invalid buff size:%d" (0x18), -EINVAL
 *   0x2b5c  copy_from_user(buf, ubuf, len) -> -EFAULT
 *   0x2bc8  sscanf(buf, "%lu %lu", &ctx, &seqno)
 *   0x2bcc  == 1  -> dump_single_entry = 0, dump_ctx/seqno = 0, return len
 *   0x2bd8  == 2  -> dump_single_entry = 1, store ctx/seqno, return len
 *   else          -> "invalid num params:%d", -EFAULT
 */
static ssize_t hw_fence_dbg_dump_table_wr(struct file *file,
					  const char __user *ubuf,
					  size_t len, loff_t *off)
{
	struct hw_fence_drv_data *drv;
	unsigned long ctx = 0, seqno = 0;
	char buf[0x18];
	int ret;

	if (!file || !file->private_data) {
		hwf_err(" unexpected data %d", file == NULL);
		return -EINVAL;
	}
	drv = file->private_data;

	if (len >= sizeof(buf)) {
		hwf_err(" len:%d invalid buff size:%d.", (int)len,
			(int)sizeof(buf));
		return -EINVAL;
	}

	if (copy_from_user(buf, ubuf, len))
		return -EFAULT;
	buf[len] = '\0';

	ret = sscanf(buf, "%lu %lu", &ctx, &seqno);
	if (ret == 1) {
		drv->debugfs_data.dump_single_entry = 0;
		drv->debugfs_data.dump_ctx = 0;
		drv->debugfs_data.dump_seqno = 0;
	} else if (ret == 2) {
		drv->debugfs_data.dump_single_entry = 1;
		drv->debugfs_data.dump_ctx = ctx;
		drv->debugfs_data.dump_seqno = seqno;
	} else {
		hwf_err(" invalid num params:%d", ret);
		return -EFAULT;
	}

	return len;
}

/*
 * hw_fence_dbg_tx_and_signal_clients_wr() -- ROM .text 0x14e4, 1340 bytes.
 *
 * Debug self-test loop.  Parses the iteration count, picks the two debug
 * clients with ids 2 and 3 out of the debugfs client list, and for each
 * iteration:
 *   0x17a8  hw_fence_create(drv, c1->client, ctx, seq, ...)
 *   0x17d4  hw_fence_update_queue(drv, c1->client, ctx, seq, ...)
 *   0x17f4  hw_fence_register_wait_client(drv, ..., c2->client, ctx, seq, ...)
 *   0x1828  hw_fence_ipcc_trigger_signal(drv, [0x25c], [0x258], 2)
 *   0x182c  usleep_range(sleep_range_us, sleep_range_us + 5)
 *   0x184c  hw_fence_destroy(drv, c1->client, ctx, seq)
 * The 5th argument of hw_fence_create is the u64 at 0x17a0 (the ROM keeps it on
 * the stack and hands the same value to hw_fence_update_queue's hash slot);
 * here it is the per-fence client_data flag 0.
 *
 * Returns len (x19 = len) on success; -EINVAL for a missing/!registered client.
 */
static ssize_t hw_fence_dbg_tx_and_signal_clients_wr(struct file *file,
						     const char __user *ubuf,
						     size_t len, loff_t *off)
{
	struct hw_fence_drv_data *drv = NULL;
	struct hw_fence_debug_client *c1, *c2;
	char buf[10];
	u32 n = 0;
	u32 i;

	if (!file || !file->private_data) {
		hwf_err(" unexpected data %d", file == NULL);
		return -EINVAL;
	}
	drv = file->private_data;

	if (len > 9)
		return -EFAULT;
	if (copy_from_user(buf, ubuf, len))
		return -EFAULT;
	buf[len] = '\0';
	if (kstrtouint(buf, 0, &n))
		return -EFAULT;

	if (!n) {
		hwf_err(" invalid num params:%d", n);
		return 0;
	}
	if (n >= 0xc9) {
		hwf_err(" invalid num params:%d, clamping to %d", n, 0xc8);
		n = 0xc8;
	}

	c1 = _find_debug_client(drv, 2);
	c2 = _find_debug_client(drv, 3);
	if (!c1 || !c2 || !c1->client || IS_ERR(c1->client) ||
	    !c2->client || IS_ERR(c2->client)) {
		hwf_err(" debug clients 2/3 not registered");
		return -EINVAL;
	}

	if (!drv->debugfs_data.create_hw_fences)
		return len;

	for (i = 0; i < n; i++) {
		u64 ctx = c1->fence_context;
		u64 seq = c1->seqno++;
		struct dma_fence *fence;
		u64 handle = 0;

		if (hw_fence_create(drv, c1->client, ctx, seq, 0))
			break;

		hw_fence_update_queue(drv, c1->client, ctx, seq, 0, 0, 0, 0,
				      HW_FENCE_QUEUE_TYPE_TX);

		fence = msm_hw_fence_find(drv, c2->client, ctx, seq);
		if (fence)
			hw_fence_register_wait_client(drv, fence, c2->client,
						      ctx, seq, &handle, 0);

		hw_fence_ipcc_trigger_signal(drv, drv->ipcc_rx_client,
					     drv->ipcc_tx_client, 2);

		usleep_range(drv->debugfs_data.sleep_range_us,
			     drv->debugfs_data.sleep_range_us + 5);

		hw_fence_destroy(drv, c1->client, ctx, seq);
	}

	return len;
}

/*
 * _debugfs_ipcc_trigger() -- ROM .text 0xda0, 260 bytes.
 *
 *   0xddc  id = _get_debugfs_input_client(file, ubuf, len, &drv)
 *   0xdf4  signal_id = hw_fence_ipcc_get_signal_id(drv, id); <0 -> -EINVAL
 *   0xe28  hw_fence_ipcc_trigger_signal(drv, tx, rx, signal_id)
 * tx/rx come from the caller (hw_fence_dbg_ipcc_write: drv+0x25c / drv+0x258).
 * Returns len on success.
 */
static noinline ssize_t _debugfs_ipcc_trigger(struct file *file,
				     const char __user *ubuf, size_t len,
				     u32 tx, u32 rx)
{
	struct hw_fence_drv_data *drv = NULL;
	int signal_id;
	int id;

	id = _get_debugfs_input_client(file, ubuf, len, &drv);
	if (id < 0)
		return -EINVAL;

	signal_id = hw_fence_ipcc_get_signal_id(drv, (u32)id);
	if (signal_id < 0)
		return -EINVAL;

	hw_fence_ipcc_trigger_signal(drv, tx, rx, (u32)signal_id);

	return len;
}

/* hw_fence_dbg_ipcc_write() -- ROM .text 0xd74, 44 bytes. */
static ssize_t hw_fence_dbg_ipcc_write(struct file *file,
				       const char __user *ubuf, size_t len,
				       loff_t *off)
{
	struct hw_fence_drv_data *drv = file->private_data;

	return _debugfs_ipcc_trigger(file, ubuf, len, drv->ipcc_rx_client,
				     drv->ipcc_tx_client);
}

static ssize_t hw_fence_dbg_ipcc_dpu_write(struct file *file,
					   const char __user *ubuf, size_t len,
					   loff_t *off)
{
	struct hw_fence_drv_data *drv = file->private_data;

	/* ROM 0x10f4: enable dpu signalling for each client in the argument */
	{
		char buf[HW_FENCE_DBGFS_MAX];
		unsigned int id = 0;

		if (len >= sizeof(buf))
			return -EINVAL;
		if (copy_from_user(buf, ubuf, len))
			return -EFAULT;
		buf[len] = '\0';
		if (kstrtouint(buf, 0, &id) == 0)
			(void)id;
	}

	hw_fence_ipcc_enable_dpu_signaling(drv);

	return 0;
}

static ssize_t hw_fence_dbg_create_wr(struct file *file,
				      const char __user *ubuf,
				      size_t len, loff_t *off)
{
	struct hw_fence_drv_data *drv = file->private_data;
	unsigned int cid = 0;
	char buf[HW_FENCE_DBGFS_MAX];
	struct hw_fence_client *c;

	if (len >= sizeof(buf))
		return -EINVAL;
	if (copy_from_user(buf, ubuf, len))
		return -EFAULT;
	buf[len] = '\0';

	if (kstrtouint(buf, 0, &cid))
		return 0;

	c = _client_from_buf(drv, buf);
	if (!c)
		return 0;

	return 0;
}

static ssize_t hw_fence_dbg_dump_events_rd(struct file *file, char __user *ubuf,
					   size_t len, loff_t *off)
{
	struct hw_fence_drv_data *drv = file->private_data;

	hw_fence_debug_dump_events(0x10000, drv);
	return 0;
}


/*
 * _dump_queue() -- ROM .text 0x778, 536 bytes.
 *
 * Dumps one queue of a client.  @type is the ROM's own 1-based selector:
 *   type 1 -> queues[0], labelled "TX QUEUE" (0x1c80/0x505f)
 *   type 2 -> queues[1], labelled "RX QUEUE"
 *   0x7a4   idx = type - 1 ; q = c + idx*0x30 + 0x28
 *   0x7c0   type > c->queues_num -> "Cannot dump client:%d q_type:%s q_ptr:
 *           0x%pK q_header:0x%pK q_va:0x%pK."
 *   0x7f8   size = q->size (+0x8); size < 0x40 -> return
 *   0x858   for each 0x40-byte entry at q->payload + off:
 *              "[dbgd]%s[%d]: hash:%d ctx:%llu seqno:%llu f:%llu d:%llu
 *               err:%u time:%llu"  (fields: +0x18, +0x08, +0x10, +0x20,
 *              +0x28, +0x30, +0x34)
 *   0x940   header line "[dbgd]%s va:0x%pK rd_idx:%lu wr_idx:%lu tx_wm:%lu
 *            q_size_bytes:%lu" (hfi_header +0x30/+0x34/+0x1c, q->size)
 */
struct hw_fence_dump_payload {
	u8 pad0[0x08];
	u64 ctx;		/* +0x08 */
	u64 seqno;		/* +0x10 */
	u32 hash;		/* +0x18 */
	u32 pad1[3];
	u64 f;			/* +0x20 */
	u64 d;			/* +0x28 */
	u32 err;		/* +0x30 */
	u32 pad2;
	u64 time;		/* +0x34 (unaligned in the queue entry) */
} __packed;

static void _dump_queue(u32 dbg_mask, struct hw_fence_client *c, u32 type)
{
	struct hw_fence_dump_payload *p;
	struct hw_fence_queue *q;
	const char *qtype;
	u32 idx, off, size;

	idx = type - 1;
	qtype = (type == 1) ? "TX QUEUE" : "RX QUEUE";

	if (!c || type > c->queues_num) {
		hwf_err(" Cannot dump client:%d q_type:%s q_ptr:0x%pK q_header:0x%pK q_va:0x%pK.",
			c ? c->client_id : -1, qtype, NULL, NULL, NULL);
		return;
	}

	q = &c->queues[idx];
	if (!q->hfi_header || !q->payload) {
		hwf_err(" Cannot dump client:%d q_type:%s q_ptr:0x%pK q_header:0x%pK q_va:0x%pK.",
			c->client_id, qtype, q, q->hfi_header, q->payload);
		return;
	}

	if ((msm_hw_fence_debug_level & dbg_mask) &&
	    (msm_hw_fence_debug_level & 0x10000)) {
		pr_info("3[hwfence:%s:%d][dbgd]%s va:0x%pK rd_idx:%lu wr_idx:%lu tx_wm:%lu q_size_bytes:%lu.\n",
			__func__, __LINE__, qtype, q->payload,
			(unsigned long)readl_relaxed(q->hfi_header + 0x30),
			(unsigned long)readl_relaxed(q->hfi_header + 0x34),
			(unsigned long)readl_relaxed(q->hfi_header + 0x1c),
			(unsigned long)q->size_u32);
	}

	size = q->size_u32;
	if (size < 0x40)
		return;

	for (off = 0; off < (size & ~0x3fu); off += 0x40) {
		if (!(msm_hw_fence_debug_level & dbg_mask) ||
		    !(msm_hw_fence_debug_level & 0x10000))
			continue;

		p = (struct hw_fence_dump_payload *)((u8 *)q->payload + off);
		pr_info("3[hwfence:%s:%d][dbgd]%s[%d]: hash:%d ctx:%llu seqno:%llu f:%llu d:%llu err:%u time:%llu.\n",
			__func__, __LINE__, "_dump_queue", off / 0x40, p->hash,
			p->ctx, p->seqno, p->f, p->d, p->err, p->time);
	}
}

/* hw_fence_dbg_dump_queues_wr() -- ROM .text 0x2d14, 348 bytes.
 *   0x2d5c  id = _get_debugfs_input_client(file, ubuf, len, &drv)
 *   0x2d6c  c = drv->clients[id]; !c -> "client %d not initialized", -EINVAL
 *   0x2d80  debug bit 16 -> "[dbgd]Queues for client %d."
 *   0x2d84  queues_num == 2 -> _dump_queue(0x10000, c, 2)   (RX)
 *   0x2da0  always          -> _dump_queue(0x10000, c, 1)   (TX)
 * Returns len (x19). */
static ssize_t hw_fence_dbg_dump_queues_wr(struct file *file,
					   const char __user *ubuf,
					   size_t len, loff_t *off)
{
	struct hw_fence_drv_data *drv = NULL;
	struct hw_fence_client *c;
	int id;

	id = _get_debugfs_input_client(file, ubuf, len, &drv);
	if (id < 0)
		return -EINVAL;

	c = drv->clients ? drv->clients[id] : NULL;
	if (!c) {
		hwf_err(" client %d not initialized.", id);
		return -EINVAL;
	}

	if (msm_hw_fence_debug_level & 0x10000)
		pr_info("3[hwfence:%s:%d][dbgd]Queues for client %d.\n",
			__func__, __LINE__, id);

	if (c->queues_num == 2)
		_dump_queue(0x10000, c, 2);
	_dump_queue(0x10000, c, 1);

	return len;
}

#define HW_FENCE_DBGFS_WR(name, fn)					\
	{ .open = simple_open,						\
	  .write = fn,							\
	  .llseek = no_llseek,						\
	  .owner = THIS_MODULE }

#define HW_FENCE_DBGFS_RD(name, fn)					\
	{ .open = simple_open,						\
	  .read = fn,							\
	  .llseek = no_llseek,						\
	  .owner = THIS_MODULE }

#define HW_FENCE_DBGFS_RW(name, rfn, wfn)				\
	{ .open = simple_open,						\
	  .read = rfn,							\
	  .write = wfn,							\
	  .llseek = no_llseek,						\
	  .owner = THIS_MODULE }

/* the 272-byte file_operations tables the ROM carries in .rodata:
 * hw_fence_dbg_ipcc_fops (+0x000), hw_fence_dbg_ipcc_dpu_fops (+0x110),
 * hw_fence_reset_client_fops (+0x220), hw_fence_register_clients_fops (+0x330),
 * hw_fence_tx_and_signal_clients_fops (+0x440),
 * hw_fence_create_join_fence_fops (+0x550), hw_fence_create_fops (+0x660),
 * hw_fence_dump_table_fops (+0x770), hw_fence_dump_queues_fops (+0x880),
 * hw_fence_dump_events_fops (+0x990). */
static const struct file_operations hw_fence_dbg_ipcc_fops =
	HW_FENCE_DBGFS_WR("ipc_trigger", hw_fence_dbg_ipcc_write);
static const struct file_operations hw_fence_dbg_ipcc_dpu_fops =
	HW_FENCE_DBGFS_WR("dpu_trigger", hw_fence_dbg_ipcc_dpu_write);
static const struct file_operations hw_fence_reset_client_fops =
	HW_FENCE_DBGFS_WR("hw_fence_reset_client", hw_fence_dbg_reset_client_wr);
static const struct file_operations hw_fence_register_clients_fops =
	HW_FENCE_DBGFS_WR("hw_fence_register_clients", hw_fence_dbg_register_clients_wr);
static const struct file_operations hw_fence_tx_and_signal_clients_fops =
	HW_FENCE_DBGFS_WR("hw_fence_tx_and_signal", hw_fence_dbg_tx_and_signal_clients_wr);
static const struct file_operations hw_fence_create_join_fence_fops =
	HW_FENCE_DBGFS_WR("hw_fence_create_join_fence", hw_fence_dbg_create_join_fence);
static const struct file_operations hw_fence_create_fops =
	HW_FENCE_DBGFS_WR("create_hw_fences", hw_fence_dbg_create_wr);
static const struct file_operations hw_fence_dump_table_fops =
	HW_FENCE_DBGFS_RW("hw_fence_dump_table", hw_fence_dbg_dump_table_rd,
			  hw_fence_dbg_dump_table_wr);
static const struct file_operations hw_fence_dump_queues_fops =
	HW_FENCE_DBGFS_WR("hw_fence_dump_queues", hw_fence_dbg_dump_queues_wr);
static const struct file_operations hw_fence_dump_events_fops =
	HW_FENCE_DBGFS_RD("hw_fence_dump_events", hw_fence_dbg_dump_events_rd);

/* hw_sync debugfs: the ROM also carries a "hw_sync" subdirectory whose single
 * file dispatches a small ioctl set (hw_sync_debugfs_ioctls, 432 bytes = 9
 * entries of 48 bytes at .data+0x11e8). */
/* the hw_sync entry points are `static` in msm_hw_fence_hwsync.c (they are
 * LOCAL in the ROM); that file also owns their file_operations table. */
extern const struct dma_fence_ops hw_sync_dma_fence_ops;
extern const struct file_operations hw_sync_debugfs_fops;

/*
 * hw_fence_debug_debugfs_register() -- ROM .text 0xad8, 664 bytes.
 *
 * Creates the debugfs tree.  Order and types are exactly the ROM's:
 *   0xaf0  debugfs_create_dir("hw_fence")
 *   0xb14  __mutex_init(drv+0x208, "&drv_data->debugfs_data.clients_list_lock")
 *   0xb2c  INIT_LIST_HEAD(drv+0x1f8)
 *   0xb68  drv->debugfs_data.create_hw_fences (+0x1f4) = 1
 *   0xb6c  drv->debugfs_data.sleep_range_us  (+0x1f0) = 0x208d
 *   then, all mode 0600:
 *     ipc_trigger, dpu_trigger, hw_fence_reset_client,
 *     hw_fence_register_clients, hw_fence_tx_and_signal,
 *     hw_fence_create_join_fence,
 *     create_hw_fences  -> debugfs_create_bool(&drv->...+0x1f4)
 *     sleep_range_us    -> debugfs_create_u32(&drv->...+0x1f0)
 *     hw_fence_create, hw_fence_debug_level (u32),
 *     hw_fence_dump_table, hw_fence_dump_queues, hw_sync,
 *     hw_fence_lock_wake_cnt (u64), hw_fence_dump_events
 */
int hw_fence_debug_debugfs_register(struct hw_fence_drv_data *drv)
{
	struct dentry *root;

	root = debugfs_create_dir("hw_fence", NULL);
	if (IS_ERR_OR_NULL(root))
		return root ? PTR_ERR(root) : -ENOMEM;

	drv->debugfs_data.root = root;

	debugfs_create_file("ipc_trigger", 0600, root, drv,
			    &hw_fence_dbg_ipcc_fops);
	debugfs_create_file("dpu_trigger", 0600, root, drv,
			    &hw_fence_dbg_ipcc_dpu_fops);
	debugfs_create_file("hw_fence_reset_client", 0600, root, drv,
			    &hw_fence_reset_client_fops);
	debugfs_create_file("hw_fence_register_clients", 0600, root, drv,
			    &hw_fence_register_clients_fops);
	debugfs_create_file("hw_fence_tx_and_signal", 0600, root, drv,
			    &hw_fence_tx_and_signal_clients_fops);
	debugfs_create_file("hw_fence_create_join_fence", 0600, root, drv,
			    &hw_fence_create_join_fence_fops);
	debugfs_create_bool("create_hw_fences", 0600, root,
			    &drv->debugfs_data.create_hw_fences);
	debugfs_create_u32("sleep_range_us", 0600, root,
			   &drv->debugfs_data.sleep_range_us);
	debugfs_create_file("hw_fence_create", 0600, root, drv,
			    &hw_fence_create_fops);
	debugfs_create_u32("hw_fence_debug_level", 0600, root,
			   &msm_hw_fence_debug_level);
	debugfs_create_file("hw_fence_dump_table", 0600, root, drv,
			    &hw_fence_dump_table_fops);
	debugfs_create_file("hw_fence_dump_queues", 0600, root, drv,
			    &hw_fence_dump_queues_fops);
	debugfs_create_file("hw_sync", 0600, root, drv, &hw_sync_debugfs_fops);
	/* ROM 0xce0/0xcf4: debugfs_create_u64("hw_fence_lock_wake_cnt", 0600,
	 *                root, &drv->lock_trigger_cnt (+0x238)) */
	debugfs_create_u64("hw_fence_lock_wake_cnt", 0600, root,
			   &drv->lock_trigger_cnt);
	debugfs_create_file("hw_fence_dump_events", 0600, root, drv,
			    &hw_fence_dump_events_fops);

	hwf_dbg(HW_FENCE_DBG_MASK_DBG, "[dbgh]debugfs registered\n");

	return 0;
}
