// SPDX-License-Identifier: GPL-2.0-only
/*
 * sync_fence.c - QCOM Speculative Sync Driver ("spec sync").
 *
 * Reconstructed from the ROM sync_fence.ko.  Every function below carries the
 * ROM .text offsets it was recovered from; addresses are byte offsets inside
 * the ROM's .text/.init.text/.exit.text (see
 * 07-verify/agent-work/work_rebuild/sync_fence.rom.dis.txt).
 *
 * The driver exposes /dev/spec_sync (class "sync").  A user client
 *  1. creates a "speculative" fence array (ioctl 0xc00c3e04): an array of
 *     num_fences slots pre-filled with one shared dummy dma_fence, wrapped in a
 *     sync_file; the returned fd is the "spec fd";
 *  2. later binds real sync_file fds into that array (ioctl 0xc0103e03), which
 *     swaps every dummy for the real fence and sets
 *     SPEC_FENCE_FLAG_FENCE_ARRAY_BOUND, waking spec_sync_wait_bind_array().
 */

#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/dma-fence.h>
#include <linux/dma-fence-array.h>
#include <linux/file.h>
#include <linux/fs.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/sched.h>
#include <linux/slab.h>
#include <linux/soc/qcom/qcom_sync_file.h>
#include <linux/sync_file.h>
#include <linux/uaccess.h>
#include <linux/wait.h>

#define SPEC_SYNC_DEV_NAME	"spec_sync"	/* .rodata.str1.1+0x1f0 */
#define SPEC_SYNC_CLASS_NAME	"sync"		/* .rodata.str1.1+0x172 */

/*
 * Upper bound for the fence count of one array.  ROM 0x2a0..0x2a8 accepts
 * num_fences in [1, 0x20] (sub w8,w2,#0x21 ; cmn w8,#0x21 ; b.ls error).
 */
#define SPEC_SYNC_MAX_FENCES	0x20

/*
 * Identity of the shared dummy fence.  The two constants are immediates in the
 * ROM: init_module 0x14c..0x174 materialises them with
 *   mov x3,#0xdada / movk x3,#0xfafa,lsl16 / movk x3,#0xdada,lsl32 /
 *   movk x3,#0xfafa,lsl48                                   -> 0xfafadadafafadada
 *   mov x4,#0xce00 / ... #0xefa9 ...                        -> 0xefa9ce00efa9ce00
 * and passes them to dma_fence_init(); spec_sync_ioctl 0x43c..0x47c rebuilds
 * the same two values to detect slots that a previous bind already replaced.
 * Their origin in the vendor source is UNKNOWN; reproduced bit-for-bit.
 */
#define SPEC_DUMMY_FENCE_CONTEXT	0xfafadadafafadadaULL
#define SPEC_DUMMY_FENCE_SEQNO		0xefa9ce00efa9ce00ULL

/*
 * ioctl command numbers, read straight from the immediates in the dispatcher
 * (0x188..0x1b8): mov w8,#0x3e03 / movk w8,#0xc010 etc.
 */
#define SPEC_SYNC_IOCTL_BIND_ARRAY	0xc0103e03
#define SPEC_SYNC_IOCTL_CREATE_ARRAY	0xc00c3e04
#define SPEC_SYNC_IOCTL_STATUS		0xc0083e05

/* payload sizes prove these three layouts (copy_from_user at 0x240 = 12 B,
 * 0x360 = 16 B; the 8-byte ioctl only copies 4 bytes back out). */
struct spec_sync_create_array_param {
	int num_fences;
	int flags;
	int out_fd;
};

struct spec_sync_bind_array_param {
	int out_bind_fd;
	u32 flags;		/* copied in, never read by the ROM */
	u64 user_fds;		/* user pointer to int[num_fences] */
};

struct spec_sync_status_param {
	u32 status;
	u32 reserved;
};

/* One tracked speculative array: 24-byte kzalloc (0x9c8, 0xd2, 0x18) with the
 * fence pointer first so that the list walk can use container_of (0x1114
 * ldr x22,[x21,#-0x8]! ). */
struct spec_fence_track {
	struct dma_fence *fence;
	struct list_head list;
};

/* The shared dummy fence: dma_fence at +0, its spinlock at +0x40, 0x48 bytes
 * (init_module 0x134..0x180). */
struct spec_dummy_fence {
	struct dma_fence base;
	spinlock_t lock;
};

/*
 * Driver state, .bss `sync_dev`, 216 (0xd8) bytes.  Offsets are the ones the
 * ROM addresses; see the comment on each member.
 */
struct spec_sync_device {
	struct class *class;			/* 0x00 */
	dev_t dev;				/* 0x08 */
	struct device *device;			/* 0x10 */
	struct cdev *cdev;			/* 0x18 */
	struct mutex lock;			/* 0x20 mutex_init "&sync_dev.lock" */
						/* (struct mutex is 48 B here: the
						 * vendored struct mutex carries
						 * u64 android_oem_data1[2]) */
	struct dma_fence *dummy_fence;		/* 0x50 */
	atomic_t device_opened;			/* 0x58 */
	char owner[32];				/* 0x5c */
	u32 status;				/* 0x7c see note in probe */
	struct mutex l_lock;			/* 0x80 mutex_init "&sync_dev.l_lock" */
	struct list_head tracker_list;		/* 0xb0 */
	wait_queue_head_t wait_queue;		/* 0xc0 init_waitqueue_head */
};

static struct spec_sync_device sync_dev;

static int spec_sync_open(struct inode *inode, struct file *file);
static int spec_sync_release(struct inode *inode, struct file *file);
static long spec_sync_ioctl(struct file *file, unsigned int cmd,
			    unsigned long arg);

/* .rodata+0x00, 272 bytes, one relocation each at +0x00/+0x50/+0x70/+0x80:
 * owner, unlocked_ioctl, open, release.  Non-static in the ROM (GLOBAL). */
const struct file_operations spec_sync_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = spec_sync_ioctl,
	.open = spec_sync_open,
	.release = spec_sync_release,
};

/*
 * spec_fence_get_name_dummy() - ROM .text 0x1268, 12 bytes.
 * adrp/add of "dummy_fence" (.rodata.str1.1+0x3ec) then ret.
 */
static const char *spec_fence_get_name_dummy(struct dma_fence *fence)
{
	return "dummy_fence";
}

/* .rodata+0x110, 72 bytes: only get_driver_name (+0x08) and get_timeline_name
 * (+0x10) are non-NULL, both pointing at spec_fence_get_name_dummy. */
static const struct dma_fence_ops dummy_spec_fence_ops = {
	.get_driver_name = spec_fence_get_name_dummy,
	.get_timeline_name = spec_fence_get_name_dummy,
};

/*
 * spec_sync_wait_bind_array() - ROM .text 0x04, 336 bytes, the module's only
 * export (__ksymtab, CRC fdc5771b).  Prototype comes from
 * include/linux/soc/qcom/qcom_sync_file.h.
 *
 * 0x28/0x34: EINVAL unless the fence is flagged as a spec fence-array
 * 0x3c:      already bound -> 0
 * 0x48..0x64/0x78..0xcc: wait_event_timeout(&sync_dev.wait_queue, BOUND,
 *            msecs_to_jiffies(timeout_ms)); the "already bound && !jiffies"
 *            case is forced to a non-zero return so it is not reported as a
 *            timeout (___wait_cond_timeout).
 * 0xe0/0x130: zero timeout left -> pr_err + -ETIMEDOUT
 */
int spec_sync_wait_bind_array(struct dma_fence_array *fence_array,
			      u32 timeout_ms)
{
	int ret;

	if (!fence_array ||
	    !test_bit(SPEC_FENCE_FLAG_FENCE_ARRAY, &fence_array->base.flags)) {
		pr_err("%s: invalid fence!\n", __func__);
		return -EINVAL;
	}

	if (test_bit(SPEC_FENCE_FLAG_FENCE_ARRAY_BOUND, &fence_array->base.flags))
		return 0;

	ret = wait_event_timeout(sync_dev.wait_queue,
				 test_bit(SPEC_FENCE_FLAG_FENCE_ARRAY_BOUND,
					  &fence_array->base.flags),
				 msecs_to_jiffies(timeout_ms));
	if (!ret) {
		pr_err("%s: timed out waiting for bind fence-array %d\n",
		       __func__, timeout_ms);
		return -ETIMEDOUT;
	}

	return 0;
}
EXPORT_SYMBOL(spec_sync_wait_bind_array);

/*
 * clear_fence_array_tracker() - ROM .text 0x1094, 464 bytes.
 *
 * Walks sync_dev.tracker_list under sync_dev.l_lock and drops every tracked
 * array.  @force is true from spec_sync_release() (last close: force the arrays
 * to complete) and false from spec_sync_bind_array() (drop the bookkeeping of
 * arrays that are now bound).
 *
 * The ROM's exact per-entry sequence (0x1118..0x1234):
 *   - if the SIGNALED bit is clear and ops->signaled() reports the array as
 *     already signaled, signal it (0x1150);
 *   - if @force:
 *       !array->fences           -> array->num_fences = 0 (0x1170)
 *       array not signaled       -> if (atomic_dec_and_test(&array->num_pending))
 *                                   dma_fence_signal()  (0x1214)
 *     else (not forced) a signaled entry is skipped (0x11a0);
 *   - dma_fence_put(), list_del() + poison (0x11a4..0x1204) and kfree().
 *
 * The array->num_fences store is odd for a consumer of dma_fence_array, but it
 * is what the ROM does; it is reproduced as-is rather than "fixed".
 */
static void clear_fence_array_tracker(bool force)
{
	struct spec_fence_track *track, *next;
	struct dma_fence_array *array;
	bool signaled;

	mutex_lock(&sync_dev.l_lock);
	list_for_each_entry_safe(track, next, &sync_dev.tracker_list, list) {
		array = (struct dma_fence_array *)track->fence;

		signaled = test_bit(DMA_FENCE_FLAG_SIGNALED_BIT,
				    &array->base.flags);
		if (!signaled) {
			signaled = array->base.ops->signaled &&
				   array->base.ops->signaled(&array->base);
			if (signaled)
				dma_fence_signal(&array->base);
		}

		if (force) {
			if (!array->fences)
				array->num_fences = 0;

			if (!signaled &&
			    atomic_dec_and_test(&array->num_pending))
				dma_fence_signal(&array->base);
		} else if (!signaled) {
			continue;
		}

		dma_fence_put(&array->base);
		list_del(&track->list);
		kfree(track);
	}
	mutex_unlock(&sync_dev.l_lock);
}

/*
 * spec_fence_init_locked() - inlined into spec_sync_open() (ROM 0xe8c..0xf9c).
 *
 * The name is the ROM's: the "number of device fds are limited to" diagnostic
 * at 0xf6c passes .rodata.str1.1+0x232, i.e. __func__ of this function, while
 * spec_sync_open()'s own diagnostic at 0xf7c passes +0x0ff.
 *
 * 0xe94: at most two concurrent opens (limit literal 2 at 0xf74)
 * 0xe9c/0xeb0: only the first opener is recorded in sync_dev.owner
 */
static int spec_fence_init_locked(char *comm)
{
	if (atomic_read(&sync_dev.device_opened) > 1) {
		pr_err("%s: number of device fds are limited to %d, device opened:%d\n",
		       __func__, 2, atomic_read(&sync_dev.device_opened));
		return -EEXIST;
	}

	if (!atomic_read(&sync_dev.device_opened)) {
		memset(sync_dev.owner, 0, sizeof(sync_dev.owner));
		strscpy(sync_dev.owner, comm, sizeof(sync_dev.owner));
	}

	return 0;
}

/*
 * spec_sync_open() - ROM .text 0xe34, 428 bytes.
 */
static int spec_sync_open(struct inode *inode, struct file *file)
{
	char comm[TASK_COMM_LEN];
	int ret;

	if (!inode || !file || !inode->i_cdev) {	/* 0xe58..0xe68 */
		pr_err("%s: NULL pointer passed\n", __func__);
		return -EINVAL;
	}

	mutex_lock(&sync_dev.lock);
	get_task_comm(comm, current);			/* 0xe7c */

	ret = spec_fence_init_locked(comm);
	if (ret) {
		pr_err("%s: Spec device exists owner:%s caller:%s\n",
		       __func__, sync_dev.owner, comm);
		mutex_unlock(&sync_dev.lock);
		return ret;
	}

	atomic_inc(&sync_dev.device_opened);		/* 0xfc0 */
	file->private_data = &sync_dev;			/* 0xf04 */
	mutex_unlock(&sync_dev.lock);
	return 0;
}

/*
 * spec_sync_release() - ROM .text 0xfe4, 176 bytes.
 * 0x1004: no open recorded -> -ENODEV; 0x106c: last close drops the trackers.
 */
static int spec_sync_release(struct inode *inode, struct file *file)
{
	struct spec_sync_device *dev = file->private_data;

	mutex_lock(&sync_dev.lock);
	if (!atomic_read(&dev->device_opened)) {
		pr_err("%s: no device to release!!\n", __func__);
		mutex_unlock(&sync_dev.lock);
		return -ENODEV;
	}

	atomic_dec(&dev->device_opened);
	if (!atomic_read(&dev->device_opened))
		clear_fence_array_tracker(true);

	mutex_unlock(&sync_dev.lock);
	return 0;
}

/*
 * spec_sync_create_array() - ioctl 0xc00c3e04, inlined into spec_sync_ioctl()
 * (ROM 0x1bc..0x2e0 and 0x908..0xbe0).
 *
 * Builds a dma_fence_array whose num_fences slots all point at the shared dummy
 * fence, wraps it in a sync_file, installs the fd and tracks the array so a
 * later bind can find it.  param.out_fd is written back (0xa48) and the whole
 * 12-byte parameter block copied out (0xabc).
 */
static long spec_sync_create_array(void __user *argp)
{
	struct spec_sync_create_array_param param;
	struct dma_fence_array *array;
	struct dma_fence **fences;
	struct spec_fence_track *track;
	struct sync_file *sync_file;
	int fd, i;

	if (copy_from_user(&param, argp, sizeof(param)))	/* 0x240 */
		return -EFAULT;

	fd = get_unused_fd_flags(O_CLOEXEC);			/* 0x290 */
	if (fd < 0) {
		pr_err("%s: failed to get_unused_fd_flags\n", __func__);
		return fd;
	}

	/* ROM 0x2a0..0x2a8 folds this into one unsigned range test, which only
	 * matches "(u32)(num - 1) >= MAX": 0 and every value above MAX (and every
	 * negative int) is rejected, 1..MAX passes. */
	if ((u32)(param.num_fences - 1) >= SPEC_SYNC_MAX_FENCES) {
		pr_err("%s: invalid arguments num_fences:%d\n",
		       __func__, param.num_fences);
		put_unused_fd(fd);
		return -ERANGE;
	}

	fences = kzalloc(param.num_fences * sizeof(*fences), GFP_KERNEL);
	if (!fences) {
		put_unused_fd(fd);
		return -ENOMEM;
	}

	for (i = 0; i < param.num_fences; i++)			/* 0x908 */
		fences[i] = dma_fence_get(sync_dev.dummy_fence);

	/* flags bit1 = 0 -> signal_on_any (0x968: tst w8,#2 / cset eq) */
	array = dma_fence_array_create(param.num_fences, fences,
				       dma_fence_context_alloc(1), 0,
				       !(param.flags & 0x2));
	if (!array) {						/* 0xb04 */
		for (i = 0; i < param.num_fences; i++)
			dma_fence_put(sync_dev.dummy_fence);
		kfree(fences);
		put_unused_fd(fd);
		return -EINVAL;
	}

	set_bit(DMA_FENCE_FLAG_ENABLE_SIGNAL_BIT, &array->base.flags);
	set_bit(SPEC_FENCE_FLAG_FENCE_ARRAY, &array->base.flags);

	sync_file = sync_file_create(&array->base);		/* 0x9c0 */
	if (!sync_file) {
		pr_err("%s: sync_file_create fail\n", __func__);
		dma_fence_put(&array->base);
		put_unused_fd(fd);
		return -EINVAL;
	}

	track = kzalloc(sizeof(*track), GFP_KERNEL);		/* 0x9c8 */
	if (!track) {
		fput(sync_file->file);				/* 0xb98 */
		dma_fence_put(&array->base);
		put_unused_fd(fd);
		return -ENOMEM;
	}

	fd_install(fd, sync_file->file);			/* 0x9f0 */
	track->fence = &array->base;
	mutex_lock(&sync_dev.l_lock);				/* 0xa08 */
	list_add_tail(&track->list, &sync_dev.tracker_list);
	mutex_unlock(&sync_dev.l_lock);

	param.out_fd = fd;
	if (copy_to_user(argp, &param, sizeof(param)))		/* 0xabc */
		return -EFAULT;

	return 0;
}

/*
 * spec_sync_bind_array() - ioctl 0xc0103e03, inlined into spec_sync_ioctl()
 * (ROM 0x2e4..0x630 and 0x750..0xbf0).
 *
 * Replaces every dummy slot of a tracked array with the real fence behind
 * user_fds[i], then publishes SPEC_FENCE_FLAG_FENCE_ARRAY_BOUND and wakes the
 * waiters.  A failed lookup mid-way aborts the bind, marks the array's fence
 * with -EINVAL and signals it.
 */
static long spec_sync_bind_array(void __user *argp)
{
	struct spec_sync_bind_array_param param;
	struct dma_fence_array *array;
	struct dma_fence *fence, *new_fence;
	struct spec_fence_track *track;
	bool found = false;
	bool err = false;
	int *fds;
	int i, ret = 0;

	if (copy_from_user(&param, argp, sizeof(param)))	/* 0x360 */
		return -EFAULT;

	fence = sync_file_get_fence(param.out_bind_fd);		/* 0x3b0 */
	if (!fence) {
		pr_err("%s: dma fence failure out_fd:%d\n",
		       __func__, param.out_bind_fd);
		return -EINVAL;
	}
	array = (struct dma_fence_array *)fence;

	/* dma_fence_is_signaled() expanded at 0x3bc..0x3f0 */
	if (test_bit(DMA_FENCE_FLAG_SIGNALED_BIT, &fence->flags))
		goto already_signaled;
	if (fence->ops->signaled && fence->ops->signaled(fence)) {
		dma_fence_signal(fence);
already_signaled:
		pr_err("%s: spec fence is already signaled, out_fd:%d\n",
		       __func__, param.out_bind_fd);
		ret = -EINVAL;
		goto out_put;
	}

	/* 0x3f4..0x430: the array must still be on the tracker list */
	mutex_lock(&sync_dev.l_lock);
	list_for_each_entry(track, &sync_dev.tracker_list, list) {
		if (track->fence == fence) {
			found = true;
			break;
		}
	}
	mutex_unlock(&sync_dev.l_lock);
	if (!found) {
		pr_err("%s: spec fence not found in the registered list out_fd:%d\n",
		       __func__, param.out_bind_fd);
		ret = -EINVAL;
		goto out_put;
	}

	/* 0x43c..0x488: every slot must still be the dummy fence */
	for (i = 0; i < array->num_fences; i++) {
		if (array->fences[i]->context != SPEC_DUMMY_FENCE_CONTEXT ||
		    array->fences[i]->seqno != SPEC_DUMMY_FENCE_SEQNO) {
			pr_err("%s: fence array already populated, spec fd:%d status:%d flags:0x%x\n",
			       __func__, param.out_bind_fd,
			       dma_fence_get_status(fence), (u32)fence->flags);
			ret = -EINVAL;
			goto out_put;
		}
	}

	fds = kzalloc(array->num_fences * sizeof(*fds), GFP_KERNEL);
	if (!fds) {
		ret = -ENOMEM;
		goto out_put;
	}

	if (copy_from_user(fds, (void __user *)param.user_fds,
			   array->num_fences * sizeof(*fds))) {
		ret = -EFAULT;
		goto out;
	}

	spin_lock(array->base.lock);				/* 0x58c */
	for (i = 0; i < array->num_fences; i++) {
		new_fence = sync_file_get_fence(fds[i]);
		if (!new_fence) {
			pr_warn("%s: bind fences are invalid !! user_fd:%d out_bind_fd:%d\n",
				__func__, fds[i], param.out_bind_fd);
			ret = -EINVAL;
			err = true;
			break;
		}
		array->fences[i] = new_fence;
		dma_fence_put(sync_dev.dummy_fence);
	}

	if (!err) {
		clear_bit(DMA_FENCE_FLAG_ENABLE_SIGNAL_BIT,
			  &array->base.flags);
		spin_unlock(array->base.lock);
		dma_fence_enable_sw_signaling(&array->base);
		clear_fence_array_tracker(false);
	} else {
		/* lock still held on this path (0x750..0x7a0) */
		dma_fence_set_error(&array->base, -EINVAL);
		spin_unlock(array->base.lock);
		dma_fence_signal(&array->base);
		clear_fence_array_tracker(false);
	}

	/* both paths publish the bound flag and wake the waiters (0x760) */
	set_bit(SPEC_FENCE_FLAG_FENCE_ARRAY_BOUND, &array->base.flags);
	wake_up_all(&sync_dev.wait_queue);

out:
	kfree(fds);
out_put:
	dma_fence_put(fence);
	return ret;
}

/*
 * spec_sync_ioctl() - ROM .text 0x158, 3288 bytes.
 *
 * The ROM's dispatch (0x188..0x1b8) tests status first, then bind, then
 * create as the fall-through, and lays the bodies out in the order create,
 * bind, status -- the case order below.
 */
static long spec_sync_ioctl(struct file *file, unsigned int cmd,
			    unsigned long arg)
{
	void __user *argp = (void __user *)arg;

	switch (cmd) {
	case SPEC_SYNC_IOCTL_CREATE_ARRAY:
		return spec_sync_create_array(argp);
	case SPEC_SYNC_IOCTL_BIND_ARRAY:
		return spec_sync_bind_array(argp);
	case SPEC_SYNC_IOCTL_STATUS: {
		struct spec_sync_status_param param;
		struct spec_sync_device *dev = file->private_data;

		param.status = dev->status;			/* 0x640 */
		param.reserved = 0;
		if (copy_to_user(argp, &param, sizeof(param.status))) /* 0x6cc */
			return -EFAULT;
		return 0;
	}
	default:
		return -ENOTTY;
	}
}

/*
 * spec_sync_register_device() - inlined into spec_sync_init()
 * (ROM .init.text 0x04..0x278).  The four __key symbols in .bss+0xd8..0xdb are
 * named after this function, which is what proves the inlining.
 */
static int spec_sync_register_device(void)
{
	struct spec_dummy_fence *dummy;
	int ret;

	sync_dev.class = class_create(THIS_MODULE, SPEC_SYNC_CLASS_NAME);
	if (!sync_dev.class) {					/* 0x44 */
		pr_err("%s: %s: class_create fail.\n", __func__, __func__);
		return -ENODEV;
	}

	ret = alloc_chrdev_region(&sync_dev.dev, 0, 1, SPEC_SYNC_DEV_NAME);
	if (ret) {						/* 0x68 */
		pr_err("%s: %s: alloc_chrdev_region fail.\n",
		       __func__, __func__);
		goto err_class;
	}

	sync_dev.device = device_create(sync_dev.class, NULL, sync_dev.dev,
					&sync_dev, SPEC_SYNC_DEV_NAME);
	if (IS_ERR(sync_dev.device)) {				/* 0x90 */
		pr_err("%s: %s: device_create fail.\n", __func__, __func__);
		goto err_chrdev;
	}

	sync_dev.cdev = cdev_alloc();				/* 0x9c */
	if (!sync_dev.cdev) {
		pr_err("%s: %s: cdev_alloc fail.\n", __func__, __func__);
		goto err_device;
	}
	cdev_init(sync_dev.cdev, &spec_sync_fops);		/* 0xb4 */
	sync_dev.cdev->owner = THIS_MODULE;			/* 0xc8 */
	ret = cdev_add(sync_dev.cdev, sync_dev.dev, 1);		/* 0xcc */
	if (ret) {
		pr_err("%s: %s: cdev_add fail.\n", __func__, __func__);
		goto err_cdev;
	}

	sync_dev.status = 1;					/* 0xf0 */
	mutex_init(&sync_dev.lock);				/* 0xf4 */
	mutex_init(&sync_dev.l_lock);				/* 0x10c */
	INIT_LIST_HEAD(&sync_dev.tracker_list);			/* 0x128 */
	init_waitqueue_head(&sync_dev.wait_queue);		/* 0x130 */

	dummy = kzalloc(sizeof(*dummy), GFP_KERNEL);		/* 0x134 */
	if (!dummy)
		goto err_cdev;

	spin_lock_init(&dummy->lock);				/* 0x17c */
	dma_fence_init(&dummy->base, &dummy_spec_fence_ops, &dummy->lock,
		       SPEC_DUMMY_FENCE_CONTEXT, SPEC_DUMMY_FENCE_SEQNO);
	sync_dev.dummy_fence = &dummy->base;			/* 0x184 */
	return 0;

err_cdev:
	cdev_del(sync_dev.cdev);				/* 0x220 */
err_device:
	device_destroy(sync_dev.class, sync_dev.dev);		/* 0x22c */
err_chrdev:
	unregister_chrdev_region(sync_dev.dev, 1);		/* 0x23c */
err_class:
	class_destroy(sync_dev.class);				/* 0x244 */
	return -ENODEV;
}

static int __init spec_sync_init(void)
{
	int ret = spec_sync_register_device();

	if (ret)						/* 0x25c */
		pr_err("%s: %s: speculative sync driver register fail.\n",
		       __func__, __func__);

	return ret;
}

static void __exit spec_sync_exit(void)
{
	cdev_del(sync_dev.cdev);
	device_destroy(sync_dev.class, sync_dev.dev);
	unregister_chrdev_region(sync_dev.dev, 1);
	class_destroy(sync_dev.class);
	dma_fence_put(sync_dev.dummy_fence);
}

module_init(spec_sync_init);
module_exit(spec_sync_exit);

MODULE_DESCRIPTION("QCOM Speculative Sync Driver");
MODULE_LICENSE("GPL v2");
