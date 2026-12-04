// SPDX-License-Identifier: GPL-2.0
/*
 * mz_rpmb_ctl_api.c - ioctl / message-carrier half of mz_rpmb_ctl.
 *
 * Reconstructed from vendor_dlkm/mz_rpmb_ctl.ko (ROM .text 0x0004..0x1560).
 * See mz_rpmb_ctl.h for the object split and REBUILD-mz_rpmb_ctl.md for the
 * evidence.
 */

#include "mz_rpmb_ctl.h"

/* ------------------------------------------------------------------ */
/* forward declarations                                               */
/* ------------------------------------------------------------------ */

static long rpmb_ctl_ioctl(struct file *file, unsigned int cmd,
			   unsigned long arg);
static int rpmb_ctl_open(struct inode *inode, struct file *file);
static int rpmb_ctl_release(struct inode *inode, struct file *file);

static int rpmb_opt_get_rsa_seed(struct rpmb_ctl_msg *msg);
static int rpmb_opt_get_version(struct rpmb_ctl_msg *msg);
static int rpmb_opt_verify_device(struct rpmb_ctl_msg *msg);

static int rpmb_ctl_msg_handler(void __user *arg,
				int (*handler)(struct rpmb_ctl_msg *));
static int rpmb_rac_msg_handler(void __user *arg,
				int (*handler)(struct rpmb_slot_msg *));
static int private_slot_msg_handler(void __user *arg,
				    int (*handler)(struct private_slot_info *));


/* ------------------------------------------------------------------ */
/* global objects (.data, ROM address order)                          */
/* ------------------------------------------------------------------ */

DEFINE_MUTEX(rpmb_ctl_buffer_mutex);
DEFINE_MUTEX(rpmb_slot_buffer_mutex);

/* rpmb_ctl_fops is defined after the miscdevice that points at it: that is the
 * order the ROM's .data uses, and a tentative definition keeps C happy. */
static struct file_operations rpmb_ctl_fops;

static struct miscdevice rpmb_ctl_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "mz_rpmb_ctl",
	.fops = &rpmb_ctl_fops,
};

static struct file_operations rpmb_ctl_fops = {
	.unlocked_ioctl = rpmb_ctl_ioctl,
	.open = rpmb_ctl_open,
	.release = rpmb_ctl_release,
};

/* ------------------------------------------------------------------ */
/* global objects (.bss, ROM address order)                           */
/* ------------------------------------------------------------------ */

struct rpmb_ctl_msg rpmb_ctl_buffer;
struct rpmb_slot_msg rpmb_rac_buffer;
struct private_slot_info private_slot_buffer;

static u8 slot_info[1024];
static u32 double_slot_buf[2048];
static u32 partition_slot_buf[2048];

/* ------------------------------------------------------------------ */
/* exported entry point                                               */
/* ------------------------------------------------------------------ */

/*
 * rpmb_get_seed - hand out the current boot's 20-byte RSA seed.
 * Returns -1 when the caller's buffer is shorter than the seed.
 */
int rpmb_get_seed(u8 *buf, size_t len)
{
	int ret;

	if (len < MZ_RPMB_SEED_LEN) {
		printk("[rpmb] %s len was short, len: %zu\n", "rpmb_get_seed",
		       len);
		return -1;
	}

	ret = meizu_tlcrpmb_get_rsa_seed(buf, len);
	if (ret < 0)
		printk("[rpmb] %s error\n", "rpmb_get_seed");

	return ret;
}

/* ------------------------------------------------------------------ */
/* misc device                                                        */
/* ------------------------------------------------------------------ */

static long rpmb_ctl_ioctl(struct file *file, unsigned int cmd,
			   unsigned long arg)
{
	u64 opt = 0;
	int ret;

	if (cmd != MZ_RPMB_CTL_IOCTL)
		return -1;

	ret = copy_from_user(&opt, (void __user *)arg, sizeof(opt));
	if (ret < 0) {
		printk("[rpmb] copy_from_user error.\n");
		return ret;
	}

	switch ((u32)opt - MZ_RPMB_OPT_BASE) {
	case MZ_RPMB_OPT_UNLOCK_DEVICE:
		ret = rpmb_ctl_msg_handler((void __user *)arg,
					   rpmb_ctl_opt_unlock_device);
		break;
	case MZ_RPMB_OPT_ENTER_LOST_MODE:
		ret = rpmb_ctl_msg_handler((void __user *)arg,
					   rpmb_ctl_opt_enter_lost_mode);
		break;
	case MZ_RPMB_OPT_ENTER_LOCK_MODE:
		ret = rpmb_ctl_msg_handler((void __user *)arg,
					   rpmb_ctl_opt_enter_lock_mode);
		break;
	case MZ_RPMB_OPT_GET_RSA_SEED:
		ret = rpmb_ctl_msg_handler((void __user *)arg,
					   rpmb_opt_get_rsa_seed);
		break;
	case MZ_RPMB_OPT_ROOT_DEVICE:
		ret = rpmb_ctl_msg_handler((void __user *)arg,
					   rpmb_ctl_opt_root_device);
		break;
	case MZ_RPMB_OPT_UNROOT_DEVICE:
		ret = rpmb_ctl_msg_handler((void __user *)arg,
					   rpmb_ctl_opt_unroot_device);
		break;
	case MZ_RPMB_OPT_SLOT_WRITE:
		ret = private_slot_msg_handler((void __user *)arg,
					       rpmb_slot_opt_write);
		break;
	case MZ_RPMB_OPT_SLOT_READ:
		ret = private_slot_msg_handler((void __user *)arg,
					       rpmb_slot_opt_read);
		break;
	case MZ_RPMB_OPT_GET_VERSION:
		ret = rpmb_ctl_msg_handler((void __user *)arg,
					   rpmb_opt_get_version);
		break;
	case MZ_RPMB_OPT_DEV_LOCK_STATE:
		ret = rpmb_ctl_msg_handler((void __user *)arg,
					   rpmb_ctl_opt_dev_lock_state);
		break;
	case MZ_RPMB_OPT_GET_ROOT_STATE:
		ret = rpmb_ctl_msg_handler((void __user *)arg,
					   rpmb_ctl_opt_get_root_state);
		break;
	case MZ_RPMB_OPT_READ_RAC:
		ret = rpmb_rac_msg_handler((void __user *)arg,
					   rpmb_slot_opt_read_rac);
		break;
	case MZ_RPMB_OPT_WRITE_RAC:
		ret = rpmb_rac_msg_handler((void __user *)arg,
					   rpmb_slot_opt_write_rac);
		break;
	case MZ_RPMB_OPT_CLEAR_RAC:
		ret = rpmb_rac_msg_handler((void __user *)arg,
					   rpmb_slot_opt_clear_rac);
		break;
	case MZ_RPMB_OPT_VERIFY_DEVICE:
		ret = rpmb_ctl_msg_handler((void __user *)arg,
					   rpmb_opt_verify_device);
		break;
	default:
		printk("[rpmb] opt number error.\n");
		break;
	}

	return ret;
}

static int rpmb_ctl_open(struct inode *inode, struct file *file)
{
	printk("[rpmb] %s open\n", "mz_rpmb_ctl");

	return 0;
}

static int rpmb_ctl_release(struct inode *inode, struct file *file)
{
	printk("[rpmb] %s release\n", "mz_rpmb_ctl");

	return 0;
}

/*
 * Copy a whole message in, run the handler against the module's private
 * buffer and copy the reply back.  The copy helper results are compared as
 * signed values exactly like the ROM does, so a partial copy is not treated
 * as an error.
 */
static int rpmb_ctl_msg_handler(void __user *arg,
				int (*handler)(struct rpmb_ctl_msg *))
{
	int ret;

	mutex_lock(&rpmb_ctl_buffer_mutex);

	ret = copy_from_user(&rpmb_ctl_buffer, arg, sizeof(rpmb_ctl_buffer));
	if (ret < 0) {
		printk("[rpmb] copy from user error.\n");
		goto out;
	}

	ret = handler(&rpmb_ctl_buffer);
	if (ret < 0) {
		printk("[rpmb] %s handler ret was error.\n",
		       "rpmb_ctl_msg_handler");
		goto out;
	}

	ret = copy_to_user(arg, &rpmb_ctl_buffer, sizeof(rpmb_ctl_buffer));
	if (ret < 0)
		printk("[rpmb] copy to user error.\n");

out:
	mutex_unlock(&rpmb_ctl_buffer_mutex);

	return ret;
}

static int rpmb_rac_msg_handler(void __user *arg,
				int (*handler)(struct rpmb_slot_msg *))
{
	int ret;

	mutex_lock(&rpmb_slot_buffer_mutex);

	ret = copy_from_user(&rpmb_rac_buffer, arg, sizeof(rpmb_rac_buffer));
	if (ret < 0) {
		printk("[rpmb] %s copy from user error.\n",
		       "rpmb_rac_msg_handler");
		goto out;
	}

	ret = handler(&rpmb_rac_buffer);
	if (ret < 0) {
		printk("[rpmb] %s handler ret was error.\n",
		       "rpmb_rac_msg_handler");
		goto out;
	}

	ret = copy_to_user(arg, &rpmb_rac_buffer, sizeof(rpmb_rac_buffer));
	if (ret < 0)
		printk("[rpmb] %s copy to user error.\n",
		       "rpmb_rac_msg_handler");

out:
	mutex_unlock(&rpmb_slot_buffer_mutex);

	return ret;
}

static int private_slot_msg_handler(void __user *arg,
				    int (*handler)(struct private_slot_info *))
{
	int ret;

	mutex_lock(&rpmb_slot_buffer_mutex);

	ret = copy_from_user(&private_slot_buffer, arg,
			     sizeof(private_slot_buffer));
	if (ret < 0) {
		printk("[rpmb] %s copy from user error.\n",
		       "private_slot_msg_handler");
		goto out;
	}

	ret = handler(&private_slot_buffer);
	if (ret < 0) {
		printk("[rpmb] %s handler ret was error.\n",
		       "private_slot_msg_handler");
		goto out;
	}

	ret = copy_to_user(arg, &private_slot_buffer,
			   sizeof(private_slot_buffer));
	if (ret < 0)
		printk("[rpmb] %s copy to user error.\n",
		       "private_slot_msg_handler");

out:
	mutex_unlock(&rpmb_slot_buffer_mutex);

	return ret;
}

/* ------------------------------------------------------------------ */
/* handlers taking struct rpmb_ctl_msg                                */
/* ------------------------------------------------------------------ */

static int rpmb_opt_verify_device(struct rpmb_ctl_msg *msg)
{
	msg->head.retval = 0;
	msg->verify_device = 0;

	return 0;
}

static int rpmb_opt_get_rsa_seed(struct rpmb_ctl_msg *msg)
{
	int ret;

	ret = meizu_tlcrpmb_get_rsa_seed(msg->rsa_seed, MZ_RPMB_SEED_LEN);
	if (ret < 0) {
		/* the ROM reports the failure under the rpmb_get_seed name */
		printk("[rpmb] %s error\n", "rpmb_get_seed");
		printk("[rpmb] %s\n", "rpmb_opt_get_rsa_seed");
	}

	msg->head.retval = ret;

	return ret;
}

static int rpmb_opt_get_version(struct rpmb_ctl_msg *msg)
{
	msg->head.retval = 0;
	msg->api_version = 2;

	return 0;
}

int rpmb_ctl_opt_dev_lock_state(struct rpmb_ctl_msg *msg)
{
	char status[MZ_RPMB_SEED_LEN] = { 0 };
	int ret;

	ret = meizu_tlcrpmb_get_lock_status(status, sizeof(status));
	if (ret >= 0) {
		if (!strcmp(status, "lock"))
			msg->lock_state = MZ_RPMB_RSP_LOCK;
		else if (!strcmp(status, "lost"))
			msg->lock_state = MZ_RPMB_RSP_LOST;
		else
			msg->lock_state = MZ_RPMB_RSP_UNLOCK;
	}

	msg->head.retval = ret;

	return ret;
}

int rpmb_ctl_opt_enter_lock_mode(struct rpmb_ctl_msg *msg)
{
	int ret;

	ret = meizu_tlcrpmb_enter_lock_mode();
	if (ret)
		printk("[rpmb]%s ERROR: errno = %d.\n",
		       "rpmb_ctl_opt_enter_lock_mode", ret);

	msg->head.retval = ret;

	return ret;
}

int rpmb_ctl_opt_enter_lost_mode(struct rpmb_ctl_msg *msg)
{
	int ret;

	ret = meizu_tlcrpmb_enter_lost_mode();
	if (ret)
		printk("[rpmb]%s ERROR: errno = %d.\n",
		       "rpmb_ctl_opt_enter_lost_mode", ret);

	msg->head.retval = ret;

	return ret;
}

int rpmb_ctl_opt_unlock_device(struct rpmb_ctl_msg *msg)
{
	int ret;

	ret = meizu_tlcrpmb_unlock_device(msg->rsa_signature,
					  MZ_RPMB_SIGNATURE_LEN);
	if (ret)
		printk("[rpmb]%s ERROR: errno = %d.\n",
		       "rpmb_ctl_opt_unlock_device", ret);

	msg->head.retval = ret;

	return ret;
}

int rpmb_ctl_opt_get_root_state(struct rpmb_ctl_msg *msg)
{
	int ret;

	ret = meizu_tlcrpmb_is_dev_rooted();
	if (ret < 0) {
		msg->root_state = MZ_RPMB_RSP_NOT_ROOTED;
		printk("[rpmb] ERROR: Get Root State Failed.\n");
	} else if (ret) {
		msg->root_state = MZ_RPMB_RSP_ROOTED;
		ret = 0;
	} else {
		msg->root_state = MZ_RPMB_RSP_NOT_ROOTED;
	}

	msg->head.retval = ret;

	return ret;
}

int rpmb_ctl_opt_root_device(struct rpmb_ctl_msg *msg)
{
	int ret;

	ret = meizu_tlcrpmb_root_device(msg->rsa_signature,
					MZ_RPMB_SIGNATURE_LEN);
	if (ret < 0)
		printk("[rpmb] ERROR: Root device failed.\n");

	msg->head.retval = ret;

	return ret;
}

int rpmb_ctl_opt_unroot_device(struct rpmb_ctl_msg *msg)
{
	int ret;

	ret = meizu_tlcrpmb_unroot_device();
	if (ret < 0)
		printk("[rpmb] ERROR: Unroot device failed.\n");

	msg->head.retval = ret;

	return ret;
}

/* ------------------------------------------------------------------ */
/* handlers taking struct rpmb_slot_msg                               */
/* ------------------------------------------------------------------ */

int rpmb_slot_opt_read_rac(struct rpmb_slot_msg *msg)
{
	int ret;

	ret = meizu_tlcrpmb_read_rac(msg->info.buf, MZ_RPMB_SIGNATURE_LEN);
	if (ret < 0)
		printk("[rpmb] ERROR: Read root authentication code failed.\n");

	msg->head.retval = ret;

	return ret;
}

int rpmb_slot_opt_write_rac(struct rpmb_slot_msg *msg)
{
	int ret;

	memcpy(slot_info, &msg->info, sizeof(msg->info));
	ret = meizu_tlcrpmb_write_rac(slot_info, sizeof(msg->info));
	if (ret < 0)
		printk("[rpmb] ERROR: Write root authentication code failed.\n");

	msg->head.retval = ret;

	return ret;
}

int rpmb_slot_opt_clear_rac(struct rpmb_slot_msg *msg)
{
	int ret;

	ret = meizu_tlcrpmb_clear_rac();
	if (ret < 0)
		printk("[rpmb] ERROR: Clear root authentication code failed.\n");

	msg->head.retval = ret;

	return ret;
}

/* ------------------------------------------------------------------ */
/* handlers taking struct private_slot_info                           */
/* ------------------------------------------------------------------ */

int rpmb_slot_opt_read(struct private_slot_info *msg)
{
	int ret;

	switch (msg->slot_magic) {
	case MZ_RPMB_SLOT_MAGIC_COMMON:
		mutex_lock(&slot_buffer_mutex);
		if (msg->slot_number - 64 > 511) {
			printk("[rpmb]ERROR: Private slot number need 64~511, but %d.\n",
			       msg->slot_number);
			mutex_unlock(&slot_buffer_mutex);
			ret = -1;
			printk("[rpmb]ERROR: Read PRIVATE_COMMON_SLOT_MAGIC code failed.\n");
			break;
		}
		memset(partition_slot_buf, 0, sizeof(partition_slot_buf));
		ret = private_slot_rw(0, msg->slot_number,
				      partition_slot_buf, 0x400);
		memcpy(msg->buf, partition_slot_buf, 0x400);
		mutex_unlock(&slot_buffer_mutex);
		if (ret < 0)
			printk("[rpmb]ERROR: Read PRIVATE_COMMON_SLOT_MAGIC code failed.\n");
		break;
	case MZ_RPMB_SLOT_MAGIC_RECOVERY:
		mutex_lock(&slot_buffer_mutex);
		memset(partition_slot_buf, 0, sizeof(partition_slot_buf));
		ret = private_slot_rw(0, MZ_RPMB_SLOT_RECOVERY,
				      partition_slot_buf, 0x400);
		memcpy(msg->buf, partition_slot_buf, 0x400);
		mutex_unlock(&slot_buffer_mutex);
		if (ret < 0)
			printk("[rpmb]ERROR: Read RECOVERY_SLOT code failed.\n");
		break;
	case MZ_RPMB_SLOT_MAGIC_SENSOR:
		mutex_lock(&slot_buffer_mutex);
		memset(double_slot_buf, 0, sizeof(double_slot_buf));
		ret = param_slot_rw(0, MZ_RPMB_SLOT_SENSOR, double_slot_buf,
				    0x800);
		memcpy(msg->buf, double_slot_buf, 0x800);
		mutex_unlock(&slot_buffer_mutex);
		if (ret < 0)
			printk("[rpmb]ERROR: Read SEMSOR_SLOT code failed.\n");
		break;
	default:
		ret = -1;
		printk("[rpmb_ctl]ERROR:no magic number matched, read slot failed.\n");
		break;
	}

	msg->head.retval = ret;

	return ret;
}

int rpmb_slot_opt_write(struct private_slot_info *msg)
{
	int ret;

	switch (msg->slot_magic) {
	case MZ_RPMB_SLOT_MAGIC_COMMON:
		mutex_lock(&slot_buffer_mutex);
		if (msg->slot_number - 64 > 511) {
			printk("[rpmb]ERROR: Private slot number need 64~511, but %d.\n",
			       msg->slot_number);
			mutex_unlock(&slot_buffer_mutex);
			ret = -1;
			printk("[rpmb]ERROR: write PRIVATE_COMMON_SLOT_MAGIC code failed.\n");
			break;
		}
		memset(partition_slot_buf, 0, sizeof(partition_slot_buf));
		memcpy(partition_slot_buf, msg->buf, 0x400);
		ret = private_slot_rw(1, msg->slot_number,
				      partition_slot_buf, 0x400);
		mutex_unlock(&slot_buffer_mutex);
		if (ret < 0)
			printk("[rpmb]ERROR: write PRIVATE_COMMON_SLOT_MAGIC code failed.\n");
		break;
	case MZ_RPMB_SLOT_MAGIC_RECOVERY:
		mutex_lock(&slot_buffer_mutex);
		memset(partition_slot_buf, 0, sizeof(partition_slot_buf));
		memcpy(partition_slot_buf, msg->buf, 0x400);
		ret = private_slot_rw(1, MZ_RPMB_SLOT_RECOVERY,
				      partition_slot_buf, 0x400);
		mutex_unlock(&slot_buffer_mutex);
		if (ret < 0)
			printk("[rpmb]ERROR: write RECOVERY_SLOT code failed.\n");
		break;
	case MZ_RPMB_SLOT_MAGIC_SENSOR:
		mutex_lock(&slot_buffer_mutex);
		memset(double_slot_buf, 0, sizeof(double_slot_buf));
		memcpy(double_slot_buf, msg->buf, 0x800);
		ret = param_slot_rw(1, MZ_RPMB_SLOT_SENSOR, double_slot_buf,
				    0x800);
		mutex_unlock(&slot_buffer_mutex);
		if (ret < 0)
			printk("[rpmb]ERROR: write SENSOR_SLOT code failed.\n");
		break;
	default:
		ret = -1;
		printk("[rpmb_ctl]ERROR:no magic number or slot offset matched, write slot failed.\n");
		break;
	}

	msg->head.retval = ret;

	return ret;
}

/* ------------------------------------------------------------------ */
/* module                                                             */
/* ------------------------------------------------------------------ */

static int __init rpmb_ctl_init(void)
{
	int ret;

	ret = misc_register(&rpmb_ctl_misc);
	if (ret < 0)
		printk("[rpmb] register %s device Error.\n", "mz_rpmb_ctl");

	return ret;
}

static void __exit rpmb_ctl_exit(void)
{
	misc_deregister(&rpmb_ctl_misc);
}

module_init(rpmb_ctl_init);
module_exit(rpmb_ctl_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Even<chenyuwen@meizu.com>");
