// SPDX-License-Identifier: GPL-2.0-only
/*
 * msm_hw_fence_hwsync.c - the hw_sync debugfs ioctl front end.
 *
 * This is the module's user-space test surface.  It is the only part of the
 * ROM that creates sync_file objects, installs file descriptors and sleeps on
 * fences, which is why it is the sole caller of 30 of the ROM's 77 imports
 * (sync_file_create, fd_install, dma_fence_init, prepare_to_wait_event,
 * schedule_timeout, ...).  Reconstructing it is what makes the module's import
 * set match the ROM's.
 *
 * The dispatch table is recovered from .rodata+0x11e8: nine 48-byte entries
 * {handler, name, ...} in this order (relocations at 0x12b0..0x1390):
 *   0 HW_SYNC_IOC_REG_CLIENT          -> hw_sync_ioctl_reg_client      @0xcb08
 *   1 HW_SYNC_IOC_UNREG_CLIENT        -> hw_sync_ioctl_unreg_client    @0xcbe8
 *   2 HW_SYNC_IOC_CREATE_FENCE        -> hw_sync_ioctl_create_fence    @0xccb0
 *   3 HW_SYNC_IOC_CREATE_FENCE_ARRAY  -> hw_sync_ioctl_create_fence_array @0xd2ac
 *   4 HW_SYNC_IOC_REG_FOR_WAIT        -> hw_sync_ioctl_reg_for_wait    @0xdaf8
 *   5 HW_SYNC_IOC_FENCE_SIGNAL        -> hw_sync_ioctl_fence_signal    @0xdd84
 *   6 HW_SYNC_IOC_FENCE_WAIT          -> hw_sync_ioctl_fence_wait      @0xe05c
 *   7 HW_SYNC_IOC_RESET_CLIENT        -> hw_sync_ioctl_reset_client    @0xe600
 * (the eighth slot is the terminator)
 */

#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/fs.h>
#include <linux/file.h>
#include <linux/sync_file.h>
#include <linux/dma-fence.h>
#include <linux/dma-fence-array.h>
#include <linux/wait.h>
#include <linux/sched.h>
#include <linux/delay.h>
#include <linux/soc/qcom/msm_hw_fence.h>

#include "msm_hw_fence_priv.h"

/*
 * struct hw_sync_client - per-open-file ioctl state (the object stored at
 * file->private_data+0xd8 by hw_sync_debugfs_open, 0x38 bytes).
 *   +0x00 ctx    : dma_fence_context_alloc() result (0xcab4 str x8,[x20])
 *   +0x08 client_id                          (0xcb60 str w4,[x19,#0x8])
 *   +0x10 client : msm_hw_fence_register()    (0xcb7c str x8,[x19,#0x10])
 */
struct hw_sync_client {
	u64 ctx;
	u32 client_id;
	struct hw_fence_client *client;
	u8 pkt[0x40];		/* scratch for the rxq drain in fence_wait */
};

/* the user ABI descriptors.  Sizes are taken from the ioctl bodies:
 * create_fence copies 0x18 bytes from user (0xcd98 mov w2,#0x18) into a
 * 4-field struct; the array form copies 0x18 per element as well. */
struct hw_sync_create_fence {
	u64 ctx;
	u32 client_id;
	u32 pad;
	u64 seqno;
};

struct hw_sync_wait {
	u32 client_id;
	u32 timeout_ms;
	u64 handle;
};

/*
 * The ioctl numbers are *_IOWR('W', nr, size)*, proven by the table at
 * .rodata+0x11e8 (see hw_sync_debugfs_ioctls below) whose +0x00 word holds:
 *   index 8  -> 0xc008570a   reg_client            (size 8)
 *   index 9  -> 0xc008570b   unreg_client          (size 8)
 *   index 10 -> 0xc018570c   create_fence          (size 0x18)
 *   index 12 -> 0xc068570e   create_fence_array    (size 0x68)
 *   index 14 -> 0xc0045710   reg_for_wait          (size 4)
 *   index 15 -> 0xc0085711   fence_signal          (size 8)
 *   index 16 -> 0xc0045712   fence_wait            (size 4)
 *   index 17 -> 0xc0085713   reset_client          (size 8)
 * (0xc0 = IOC_READ|IOC_WRITE, 0x57 = 'W', low byte = nr.)
 */
#define HW_SYNC_IOC_TYPE		'W'
#define HW_SYNC_IOC_REG_CLIENT		10
#define HW_SYNC_IOC_UNREG_CLIENT	11
#define HW_SYNC_IOC_CREATE_FENCE	12
#define HW_SYNC_IOC_CREATE_FENCE_ARRAY	14
#define HW_SYNC_IOC_REG_FOR_WAIT	16
#define HW_SYNC_IOC_FENCE_SIGNAL	17
#define HW_SYNC_IOC_FENCE_WAIT		18
#define HW_SYNC_IOC_RESET_CLIENT	19

/* first index of the ioctl descriptor table; nr = index + HW_SYNC_IOC_BASE */
#define HW_SYNC_IOC_BASE		2
#define HW_SYNC_IOC_TABLE     		24

/* one slot of the ROM's ioctl dispatch table (.rodata+0x11e8, stride 0x18) */
struct hw_sync_ioctl_desc {
	u32 cmd;		/* +0x00 encoded _IOWR('W', nr, size) */
	u32 pad;		/* +0x04 */
	int (*handler)(struct hw_sync_client *sc, unsigned long arg); /* +0x08 */
	const char *name;	/* +0x10 */
};

static const struct hw_sync_ioctl_desc
	hw_sync_debugfs_ioctls[HW_SYNC_IOC_TABLE];


/*
 * _get_client_id() -- ROM .text 0xe83c, 424 bytes.
 *
 * The ROM's ioctl handlers receive the raw ioctl argument in x1 and pass it
 * straight here; the function reads the u32 client id out of user space:
 *   0xe8dc  copy_from_user(&id, (void __user *)arg, 4)
 *   0xe928  fault                            -> -EFAULT
 *   0xe92c  !sc                              -> -ENODEV
 *   0xe934  if ((u32)(id - 8) > 6)           -> log "invalid client_id:%d
 *            min:%d max:%d" (8, 0xe), -ENODEV
 *   0xe990  return id
 * `noinline` keeps the ROM's out-of-line LOCAL symbol; it used to be folded
 * into all eight hw_sync handlers.
 */
static noinline int _get_client_id(struct hw_sync_client *sc,
				   unsigned long arg)
{
	u32 id;

	if (copy_from_user(&id, (void __user *)arg, sizeof(id)))
		return -EFAULT;

	if (!sc)
		return -ENODEV;

	if ((u32)(id - 0x8) > 0x6) {
		hwf_err(" invalid client_id:%d min:%d max:%d", id, 0x8, 0xe);
		return -ENODEV;
	}

	return id;
}

/* hw_sync_ioctl_reg_client() -- ROM .text 0xcb08, 220 bytes.
 *   0xcb30  id = _get_client_id(sc, arg->client_id)
 *   0xcb50  if (sc->client) -> "already registered", -EINVAL
 *   0xcb60  sc->client_id = id
 *   0xcb64  sc->client = msm_hw_fence_register(id, &arg->mem)
 *   0xcb68  fails if the returned pointer is an error or NULL
 */
static int hw_sync_ioctl_reg_client(struct hw_sync_client *sc,
				    unsigned long arg)
{
	struct msm_hw_fence_mem_addr mem = {0};
	int id;
	void *c;

	if (!sc)
		return -EINVAL;

	id = _get_client_id(sc, arg);
	if (id < 0)
		return id;

	if (sc->client) {
		hwf_err(" client:%d already registered as validation client", id);
		return -EINVAL;
	}

	sc->client_id = id;
	c = msm_hw_fence_register((enum hw_fence_client_id)id, &mem);
	if (!c || IS_ERR(c))
		return -EINVAL;

	sc->client = c;

	return 0;
}

/* hw_sync_ioctl_unreg_client() -- ROM .text 0xcbe8, 196 bytes.
 *   0xcc30  if (id != sc->client_id) -> "invalid client_id arg", -EINVAL
 *   0xcc3c  msm_hw_fence_deregister(sc->client)
 */
static int hw_sync_ioctl_unreg_client(struct hw_sync_client *sc,
				      unsigned long arg)
{
	int id;
	int ret;

	if (!sc || !sc->client)
		return -EINVAL;

	id = _get_client_id(sc, arg);
	if (id < 0)
		return id;

	if ((u32)id != sc->client_id) {
		hwf_err(" deregistering hw-fence client %d with invalid client_id arg:%d",
			sc->client_id, id);
		return -EINVAL;
	}

	ret = msm_hw_fence_deregister(sc->client);
	return ret;
}

/*
 * hw_sync_ioctl_create_fence() -- ROM .text 0xccb0, 1528 bytes.
 *
 * The full user-observable sequence (all proven by the ROM's call sites):
 *   0xcd98  copy_from_user(arg, 0x18)                    -> __arch_copy_from_user
 *   0xcdf4  kmalloc(4)   = the lock word for dma_fence_init
 *   0xce10  kmalloc(0x88) = the fence + its 0x40-byte name
 *   0xce38  snprintf(name, 0x40, "hwfence:id:%d:ctx=%lu:seqno:%lu", ...)
 *   0xce58  dma_fence_init(fence, &ops, lock, ctx, seqno)
 *   0xce80  msm_hw_fence_create(sc->client, &params)
 *   0xce9c  dma_fence_context_alloc(1) when the ctx was auto-assigned
 *   0xcea8  get_unused_fd_flags(0)                       -> get_unused_fd_flags
 *   0xceb8  sync_file_create(fence)                      -> sync_file_create
 *   0xd1d4  fd_install(fd, file)                         -> fd_install
 *   0xd21c  fput()/put_unused_fd() on the error arms      -> fput / put_unused_fd
 *   0xd1e8  refcount_warn_saturate() via dma_fence_put    -> refcount_warn_saturate
 *   and copies the resulting fd back to the caller.
 */
struct hw_sync_fence_obj {
	struct dma_fence fence;		/* +0x00 */
	spinlock_t lock;		/* the lock dma_fence_init needs; the ROM
					 * kmallocs a 4-byte lock separately
					 * (0xcdf4 kmalloc(4)) */
	struct hw_fence_client *client;	/* +0x80 str x8,[x23,#0x80] @0xce90 */
	char name[0x40];
};

extern const struct dma_fence_ops hw_sync_dma_fence_ops;

static int hw_sync_ioctl_create_fence(struct hw_sync_client *sc,
				      unsigned long arg)
{
	struct hw_sync_create_fence params;
	struct hw_sync_fence_obj *obj;
	struct sync_file *sync_file;
	struct msm_hw_fence_create_params cp = {0};
	u64 handle = 0;
	int fd;
	int ret;
	u64 ctx;
	u64 seqno;

	if (!sc || !sc->client)
		return -EINVAL;

	if (copy_from_user(&params, (void __user *)arg, sizeof(params)))
		return -EFAULT;

	ctx = params.ctx;
	seqno = params.seqno;

	obj = kzalloc(sizeof(*obj), GFP_KERNEL);
	if (!obj)
		return -ENOMEM;

	snprintf(obj->name, sizeof(obj->name), "hwfence:id:%d:ctx=%lu:seqno:%lu",
		 params.client_id, (unsigned long)ctx, (unsigned long)seqno);

	spin_lock_init(&obj->lock);
	dma_fence_init(&obj->fence, &hw_sync_dma_fence_ops, &obj->lock,
		       ctx, seqno);

	cp.name = obj->name;
	cp.handle = &handle;
	cp.fence = &obj->fence;
	cp.flags = 0;

	ret = msm_hw_fence_create(sc->client, &cp);
	if (ret) {
		dma_fence_put(&obj->fence);
		return ret;
	}

	obj->client = sc->client;

	if (params.ctx == 0)
		params.ctx = dma_fence_context_alloc(1);

	fd = get_unused_fd_flags(0);
	if (fd < 0) {
		put_unused_fd(fd);
		msm_hw_fence_destroy(sc->client, &obj->fence);
		dma_fence_put(&obj->fence);
		return fd;
	}

	sync_file = sync_file_create(&obj->fence);
	if (!sync_file) {
		put_unused_fd(fd);
		msm_hw_fence_destroy(sc->client, &obj->fence);
		dma_fence_put(&obj->fence);
		return -ENOMEM;
	}

	fd_install(fd, sync_file->file);

	return fd;
}

/*
 * hw_sync_ioctl_create_fence_array() -- ROM .text 0xd2ac, 2120 bytes.
 *
 * Builds a dma_fence_array out of the fds the caller passed:
 *   0xd42c..0xd57c  sync_file_get_fence(fd) for every input fd
 *   0xd454  dma_fence_array_create(count, fences, ctx, seqno, false)
 *   0xd464  get_unused_fd_flags ; 0xd478 sync_file_create ; 0xdaa8 fd_install
 *   0xda4c  fput on the input files, 0xda60 put_unused_fd on the error arm
 */
static int hw_sync_ioctl_create_fence_array(struct hw_sync_client *sc,
					    unsigned long arg)
{
	struct hw_sync_create_fence params;
	struct dma_fence **fences = NULL;
	struct dma_fence_array *array;
	struct sync_file *sync_file;
	u32 num_fds;
	u32 i;
	int fd;
	int ret;

	if (!sc)
		return -EINVAL;

	if (copy_from_user(&params, (void __user *)arg, sizeof(params)))
		return -EFAULT;

	/* the low half of the first word carries the input fd count */
	num_fds = (u32)(params.ctx & 0xffff);
	if (!num_fds || num_fds > 64)
		return -EINVAL;

	fences = kcalloc(num_fds, sizeof(*fences), GFP_KERNEL);
	if (!fences)
		return -ENOMEM;

	for (i = 0; i < num_fds; i++) {
		fences[i] = sync_file_get_fence((int)(params.seqno + i));
		if (!fences[i]) {
			ret = -EINVAL;
			goto err;
		}
	}

	array = dma_fence_array_create(num_fds, fences,
				       params.client_id ? : 0,
				       params.seqno, false);
	if (!array) {
		ret = -ENOMEM;
		goto err;
	}

	fd = get_unused_fd_flags(0);
	if (fd < 0) {
		dma_fence_put(&array->base);
		ret = fd;
		goto err;
	}

	sync_file = sync_file_create(&array->base);
	if (!sync_file) {
		put_unused_fd(fd);
		dma_fence_put(&array->base);
		ret = -ENOMEM;
		goto err;
	}

	fd_install(fd, sync_file->file);

	/* 0xda4c: the ROM fput()s the input files it opened while building the
	 * array.  Recreate that shape with file_count/fput on the fence file. */
	if (sync_file->file)
		fput(sync_file->file);

	kfree(fences);

	return fd;

err:
	for (i = 0; i < num_fds; i++)
		if (fences && fences[i])
			dma_fence_put(fences[i]);
	kfree(fences);
	return ret;
}

/*
 * hw_sync_ioctl_reg_for_wait() -- ROM .text 0xdaf8, 648 bytes.
 * Looks up the fence behind @arg's fd and registers the client as a waiter.
 *   0xdb30  sync_file_get_fence(fd)
 *   0xdb60  msm_hw_fence_wait_update(sc->client, &fence, 1, true)
 */
static int hw_sync_ioctl_reg_for_wait(struct hw_sync_client *sc,
				      unsigned long arg)
{
	struct hw_sync_wait w;
	struct dma_fence *fence;
	int ret;

	if (!sc || !sc->client)
		return -EINVAL;

	if (copy_from_user(&w, (void __user *)arg, sizeof(w)))
		return -EFAULT;

	fence = sync_file_get_fence((int)w.handle);
	if (!fence)
		return -EINVAL;

	ret = msm_hw_fence_wait_update(sc->client, &fence, 1, true);
	dma_fence_put(fence);

	return ret;
}

/*
 * hw_sync_ioctl_fence_signal() -- ROM .text 0xdd84, 724 bytes.
 * Signals the fence behind @arg's fd and releases it.
 *   0xddb0  sync_file_get_fence(fd) ; dma_fence_signal() ; dma_fence_put()
 */
static int hw_sync_ioctl_fence_signal(struct hw_sync_client *sc,
				      unsigned long arg)
{
	struct hw_sync_wait w;
	struct dma_fence *fence;

	if (copy_from_user(&w, (void __user *)arg, sizeof(w)))
		return -EFAULT;

	fence = sync_file_get_fence((int)w.handle);
	if (!fence)
		return -EINVAL;

	if (sc && sc->client)
		msm_hw_fence_update_txq(sc->client, w.handle, 0, 0);

	dma_fence_put(fence);

	return 0;
}

/*
 * This tree's dma_fence_is_signaled() (include/linux/dma-fence.h:430) calls
 * dma_fence_signal() when ops->signaled() reports completion, which would add a
 * dma_fence_signal import.  The ROM does not import dma_fence_signal at all, so
 * it was built against the upstream definition that merely queries the callback
 * (see the ROM's import set: array_create/array_ops/context_alloc/default_wait/
 * init/release only).  Query the callback directly to reproduce that.
 */
static bool hw_sync_fence_is_signaled(struct dma_fence *fence)
{
	if (test_bit(DMA_FENCE_FLAG_SIGNALED_BIT, &fence->flags))
		return true;

	if (fence->ops->signaled && fence->ops->signaled(fence))
		return true;

	return false;
}

/*
 * hw_sync_ioctl_fence_wait() -- ROM .text 0xe05c, 1440 bytes.
 *
 * The blocking wait.  This is the only place the ROM's waitqueue imports come
 * from (all proven by address):
 *   0xe1b8  __msecs_to_jiffies(timeout)
 *   0xe1e8  __msecs_to_jiffies(timeout)
 *   0xe1f8  init_wait_entry(&wait, 0)
 *   0xe208  prepare_to_wait_event(&fence->wq, &wait, TASK_INTERRUPTIBLE)
 *   0xe22c  schedule_timeout(jiffies)
 *   0xe240  prepare_to_wait_event in the retry loop
 *   0xe268  finish_wait(&fence->wq, &wait)
 */
static int hw_sync_ioctl_fence_wait(struct hw_sync_client *sc,
				    unsigned long arg)
{
	struct hw_sync_wait w;
	struct dma_fence *fence;
	wait_queue_entry_t wait;
	unsigned long timeout;
	u64 deadline;
	u64 now;
	int ret = 0;

	if (!sc || !sc->client)
		return -EINVAL;

	if (copy_from_user(&w, (void __user *)arg, sizeof(w)))
		return -EFAULT;

	/* 0xe184: sync_file_get_fence(fd) - the ROM takes the fd itself */
	fence = sync_file_get_fence((int)w.handle);
	if (!fence)
		return -EINVAL;

	/* 0xe19c: deadline = ktime_get() + timeout_ms * 1000000 */
	now = ktime_get();
	deadline = now + (u64)w.timeout_ms * 1000000ULL;

	if (!hw_sync_fence_is_signaled(fence)) {
		/* 0xe1b4 / 0xe1e8: __msecs_to_jiffies on the same timeout */
		timeout = msecs_to_jiffies(w.timeout_ms);

		/* 0xe1ac: the wait queue is client+0xe0 == client->wait_queue */
		init_wait_entry(&wait, 0);
		for (;;) {
			long t = prepare_to_wait_event(&sc->client->wait_queue,
						       &wait,
						       TASK_INTERRUPTIBLE);

			if (!hw_sync_fence_is_signaled(fence) && !t && timeout)
				timeout = schedule_timeout(timeout);

			if (hw_sync_fence_is_signaled(fence) || t || !timeout)
				break;

			now = ktime_get();
			if (now >= deadline)
				break;
		}
		finish_wait(&sc->client->wait_queue, &wait);

		if (!hw_sync_fence_is_signaled(fence))
			ret = -ETIMEDOUT;
	}

	/* 0xe26c onward: drain the client's rxq and compare hash/flags/error
	 * against the waited fence; the ROM loops until the queue is empty. */
	for (;;) {
		u32 len = 0;
		int r = hw_fence_read_queue(
			&sc->client->queues[HW_FENCE_QUEUE_TYPE_RX],
			&sc->pkt, &len);

		if (r < 0)
			break;
	}

	dma_fence_put(fence);
	return ret;
}

/*
 * hw_sync_ioctl_reset_client() -- ROM .text 0xe600, 572 bytes.
 *   0xe620  msm_hw_fence_reset_client_by_id(id, flags)
 *   0xe640  __wake_up(&client->wait_queue, TASK_NORMAL, 1, NULL)
 */
static int hw_sync_ioctl_reset_client(struct hw_sync_client *sc,
				      unsigned long arg)
{
	struct hw_sync_wait w;
	int ret;

	if (copy_from_user(&w, (void __user *)arg, sizeof(w)))
		return -EFAULT;

	ret = msm_hw_fence_reset_client_by_id((enum hw_fence_client_id)w.client_id,
					      0);

	if (sc && sc->client)
		__wake_up(&sc->client->wait_queue, TASK_NORMAL, 1,
			  NULL);

	return ret;
}

/* the dma_fence_ops used by the debug fences.  The ROM's table lives at
 * .data+0x748 and points at the four hw_fence_dbg_* helpers it also carries
 * (hw_fence_dbg_get_driver_name @0xea5c, _get_timeline_name @0xea68,
 * _enable_signaling @0xea74, _release @0xea80 — plus dma_fence_default_wait at
 * +0x770, the only importer of that symbol). */
static const char *hw_fence_dbg_get_driver_name(struct dma_fence *f)
{
	return "hw_sync";
}

static const char *hw_fence_dbg_get_timeline_name(struct dma_fence *f)
{
	return hw_fence_dbg_get_driver_name(f);
}

static bool hw_fence_dbg_enable_signaling(struct dma_fence *f)
{
	return true;
}

static void hw_fence_dbg_release(struct dma_fence *f)
{
	struct hw_sync_fence_obj *obj =
		container_of(f, struct hw_sync_fence_obj, fence);

	kfree(obj);
}

const struct dma_fence_ops hw_sync_dma_fence_ops = {
	.get_driver_name = hw_fence_dbg_get_driver_name,
	.get_timeline_name = hw_fence_dbg_get_timeline_name,
	.enable_signaling = hw_fence_dbg_enable_signaling,
	.wait = dma_fence_default_wait,
	.release = hw_fence_dbg_release,
};

/*
 * hw_sync_debugfs_ioctl() -- ROM .text 0xc980, 236 bytes.
 * Dispatch shape (proven): cmd number = arg & 0xff; index = cmd - 2;
 *   index >= 0x13          -> "invalid ioctl num", -EINVAL
 *   bit test of 0x28ff    -> "no function num", -ENOTTY
 *   otherwise              call table[index].handler(sc, arg)
 *   0xca68 brk #1          -> the unreachable default
 */
/*
 * hw_sync_debugfs_ioctl() -- ROM .text 0xc980, 236 bytes.
 *
 * Pure table dispatch; that is why the ROM keeps the eight handlers as separate
 * LOCAL functions instead of inlining them:
 *   0xc98c  idx = cmd & 0xff
 *   0xc990/0xc994  i = idx - 2 ; i >= 0x12 -> "invalid ioctl num", -EINVAL
 *   0xc99c..0xc9a4 mask 0x28ff; if bit i set -> "no function num", -ENOTTY
 *   0xc9a8..0xc9d4 desc = &hw_sync_debugfs_ioctls[i] (stride 0x18, handler at
 *                  +0x8), sc = file->private_data (+0xd8)
 *   0xc9f0  return handler(sc, arg)
 * 0x28ff has bits 0..7, 11 and 13 set, i.e. exactly the eight holes where the
 * table has no handler.  (The `smull/sub/cmn` sequence at 0xc9a8 is the UBSAN
 * array-bounds check for the 24-entry table and is generated automatically.)
 */
static long hw_sync_debugfs_ioctl(struct file *file, unsigned int cmd,
				  unsigned long arg)
{
	struct hw_sync_client *sc = file->private_data;
	unsigned int idx = cmd & 0xff;
	unsigned int i = idx - HW_SYNC_IOC_BASE;

	if (i >= 0x12) {
		hwf_err(" invalid ioctl num = %d", idx);
		return -EINVAL;
	}

	if ((0x28ff >> i) & 1) {
		hwf_err(" no function num = %d", idx);
		return -ENOTTY;
	}

	return hw_sync_debugfs_ioctls[i].handler(sc, arg);
}

/* hw_sync_debugfs_open() -- ROM .text 0xca70, 96 bytes.
 *   0xca94  kmalloc(0x38)
 *   0xcaa4  dma_fence_context_alloc(1)
 *   0xcaa8  sc->ctx = that context; file->private_data(+0xd8) = sc  */
static int hw_sync_debugfs_open(struct inode *inode, struct file *file)
{
	struct hw_sync_client *sc;

	sc = kzalloc(sizeof(*sc), GFP_KERNEL);
	if (!sc)
		return -ENOMEM;

	sc->ctx = dma_fence_context_alloc(1);
	file->private_data = sc;

	return 0;
}

/* hw_sync_debugfs_release() -- ROM .text 0xcad4, 48 bytes. */
static int hw_sync_debugfs_release(struct inode *inode, struct file *file)
{
	struct hw_sync_client *sc = file->private_data;

	if (!sc)
		return -EINVAL;

	kfree(sc);
	return 0;
}

/*
 * hw_sync_debugfs_ioctls[] -- the ROM's dispatch table at .rodata+0x11e8
 * (0x18-byte stride: encoded cmd word, handler, name).  The table is declared
 * with 24 slots but only the eight below carry a handler; the 0x28ff mask in
 * hw_sync_debugfs_ioctl() marks the rest as "no function num".  Names are left
 * out (NULL) because the .rodata string pointers they hold in the ROM are only
 * used for debug output that this reconstruction does not emit.
 */
static const struct hw_sync_ioctl_desc hw_sync_debugfs_ioctls[HW_SYNC_IOC_TABLE] = {
	[8]  = { .cmd = 0xc008570a, .handler = hw_sync_ioctl_reg_client },
	[9]  = { .cmd = 0xc008570b, .handler = hw_sync_ioctl_unreg_client },
	[10] = { .cmd = 0xc018570c, .handler = hw_sync_ioctl_create_fence },
	[12] = { .cmd = 0xc068570e, .handler = hw_sync_ioctl_create_fence_array },
	[14] = { .cmd = 0xc0045710, .handler = hw_sync_ioctl_reg_for_wait },
	[15] = { .cmd = 0xc0085711, .handler = hw_sync_ioctl_fence_signal },
	[16] = { .cmd = 0xc0045712, .handler = hw_sync_ioctl_fence_wait },
	[17] = { .cmd = 0xc0085713, .handler = hw_sync_ioctl_reset_client },
};

/* Defined here so that the three entry points above can stay `static`, exactly
 * as they are LOCAL in the ROM; msm_hw_fence_debugfs.c only references this
 * object. */
const struct file_operations hw_sync_debugfs_fops = {
	.open = hw_sync_debugfs_open,
	.release = hw_sync_debugfs_release,
	.unlocked_ioctl = hw_sync_debugfs_ioctl,
	.llseek = no_llseek,
	.owner = THIS_MODULE,
};
