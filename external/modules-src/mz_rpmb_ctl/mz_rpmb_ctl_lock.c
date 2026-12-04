// SPDX-License-Identifier: GPL-2.0
/*
 * mz_rpmb_ctl_lock.c - boot seed + lock-tag half of mz_rpmb_ctl.
 *
 * Reconstructed from vendor_dlkm/mz_rpmb_ctl.ko (ROM .text 0x1568..0x1a18).
 * This object owns random_buffer/is_null/lock_buffer in .bss, the two lock
 * layer mutexes in .data and the first copy of remote_rsa_pk in .rodata.
 */

#include "mz_rpmb_ctl.h"

static const struct RSAPublicKey remote_rsa_pk = {
	.len = 64,
	.n0inv = 0x844d3829,
	.n = {
		0xb2f61be7, 0x0ab53743, 0x37d54829, 0xe47505d3,
		0x8e6e014f, 0x65e44eee, 0xfbedbf2b, 0xbb0aa1e1,
		0x2de2b324, 0x495a2ee4, 0xfe7319dc, 0x42b6771a,
		0x1f4f98aa, 0xf514a5ca, 0x7b521fd8, 0x9b2a1678,
		0x6f657e08, 0x57d47c4c, 0x341426e3, 0x85019129,
		0xa491a042, 0xa3fcbd74, 0xea1ab5af, 0x1e97e35a,
		0xa909d9f0, 0x23b4f929, 0x6f53d6ff, 0x2f6996a0,
		0x4a9376d0, 0xa9610ffd, 0x60d89770, 0xd3775b9c,
		0x3e9b62fb, 0x99ba104f, 0x0dfaec10, 0x67f6c405,
		0xefec4d0c, 0x22bed95d, 0x771fb96c, 0x569c0b5b,
		0x3a35113a, 0xce564a61, 0xfac92a02, 0x05dd0823,
		0xe8043204, 0x77e152af, 0xc2bc9d9c, 0xf8c9276c,
		0x956ce84d, 0xfe6113d8, 0x55b5ee88, 0x38279d47,
		0x8731faf0, 0x6a8c0230, 0x4816af55, 0x58370382,
		0xb8ddf5f9, 0xccffe00e, 0xa2981d38, 0xcab47183,
		0x5714cf07, 0xedabbd21, 0x45f74456, 0xcec088b1,
	},
	.rr = {
		0xc0beaa4f, 0x10bbb193, 0x6ae7a0e3, 0x2e4f3223,
		0xd665d6b2, 0x83c8f258, 0x8859be2d, 0x862be746,
		0x7f9c8202, 0x2642d54f, 0xffa5cc33, 0x03597f10,
		0x4d6ed061, 0xead35132, 0x1f1660c5, 0xa172b0ad,
		0xd509c24a, 0x32e0fff4, 0xd387512a, 0x3e7d2d5a,
		0x946a1ee9, 0x7db4ff4b, 0x742982ae, 0x676d6f2d,
		0x2931ed83, 0x52d52b65, 0xa5fa23e7, 0x1fecb38b,
		0x15f361a5, 0x0b380502, 0x51df82e8, 0x963429a6,
		0x9ef6376d, 0x6ef3ff07, 0xec539177, 0xae6f077e,
		0x0f481953, 0xd5d64340, 0x086ed482, 0x1da9cb76,
		0x79a6c283, 0x0ad26c27, 0xd75c9e67, 0x9ee91093,
		0x4e444944, 0xe64bae94, 0x4256674d, 0x6f511efe,
		0xd3241171, 0x34174d78, 0x5f085bd9, 0x61a5cf6c,
		0x32e402aa, 0xc50d9a4c, 0x053609c6, 0x038c0fcd,
		0x21b32016, 0x1ead9692, 0xe6edbdcb, 0xe999679d,
		0x81c3feb6, 0x2a3c96fa, 0x96d1cc00, 0x1c8564d5,
	},
	.exponent = 3,
};

DEFINE_MUTEX(slot_buffer_mutex);
DEFINE_MUTEX(lock_buffer_mutex);
DEFINE_MUTEX(random_mutex);

static u8 random_buffer[MZ_RPMB_SEED_LEN];
static u8 is_null;
static u8 lock_buffer[MZ_RTX_SLOT_LEN];

/*
 * Fill *buf with a fresh 20-byte random seed and remember it for the next
 * meizu_used_rsa_seed() call.
 */
int meizu_tlcrpmb_get_rsa_seed(u8 *buf, size_t len)
{
	mutex_lock(&random_mutex);

	get_random_bytes(random_buffer, MZ_RPMB_SEED_LEN);
	memcpy(buf, random_buffer, len);
	is_null = 1;

	mutex_unlock(&random_mutex);

	return 0;
}

/*
 * Hand the last generated seed to the caller once, then forget it.
 */
int meizu_used_rsa_seed(u8 *rsa_buffer, size_t rsa_len)
{
	int ret = -1;

	mutex_lock(&random_mutex);

	if (is_null == 1) {
		is_null = 0;
		memcpy(rsa_buffer, random_buffer, rsa_len);
		ret = 0;
	}

	mutex_unlock(&random_mutex);

	return ret;
}

int meizu_tlcrpmb_enter_lock_mode(void)
{
	struct system_rtx *rtx = (struct system_rtx *)lock_buffer;
	int ret;

	mutex_lock(&lock_buffer_mutex);

	memset(lock_buffer + MZ_RTX_MAGIC_LEN, 0,
	       MZ_RTX_SLOT_LEN - MZ_RTX_MAGIC_LEN);
	memset(rtx->magic, 0x5a, sizeof(rtx->magic));
	rtx->enable = 1;
	rtx->lock_state = MZ_RTX_STATE_LOCK;

	ret = private_slot_rw(1, MZ_RPMB_SLOT_LOCK, lock_buffer,
			      MZ_RTX_SLOT_LEN);
	if (ret < 0)
		printk("[rpmb]ERROR: write lock tag failed.\n");

	mutex_unlock(&lock_buffer_mutex);

	return ret;
}

int meizu_tlcrpmb_enter_lost_mode(void)
{
	struct system_rtx *rtx = (struct system_rtx *)lock_buffer;
	int ret;

	mutex_lock(&lock_buffer_mutex);

	memset(lock_buffer + MZ_RTX_MAGIC_LEN, 0,
	       MZ_RTX_SLOT_LEN - MZ_RTX_MAGIC_LEN);
	memset(rtx->magic, 0x5a, sizeof(rtx->magic));
	rtx->enable = 1;
	rtx->lock_state = MZ_RTX_STATE_LOST;

	ret = private_slot_rw(1, MZ_RPMB_SLOT_LOCK, lock_buffer,
			      MZ_RTX_SLOT_LEN);
	if (ret < 0)
		printk("[rpmb]ERROR: write lost tag failed.\n");

	mutex_unlock(&lock_buffer_mutex);

	return ret;
}

int meizu_tlcrpmb_unlock_device(u8 *rsa_buffer, size_t rsa_len)
{
	u8 seed[MZ_RPMB_SEED_LEN];
	struct system_rtx *rtx = (struct system_rtx *)lock_buffer;
	int ret;

	mutex_lock(&random_mutex);
	if (is_null != 1) {
		mutex_unlock(&random_mutex);
		printk("[rpmb] ERROR: get rsa seed failed.\n");
		return -1;
	}
	is_null = 0;
	memcpy(seed, random_buffer, sizeof(seed));
	mutex_unlock(&random_mutex);

	ret = rsa_with_sha1_verify(seed, sizeof(seed), &remote_rsa_pk,
				   rsa_buffer);
	if (ret < 0) {
		printk("[rpmb] ERROR: rsa verify failed.\n");
		return ret;
	}

	mutex_lock(&lock_buffer_mutex);

	memset(lock_buffer + MZ_RTX_MAGIC_LEN, 0,
	       MZ_RTX_SLOT_LEN - MZ_RTX_MAGIC_LEN);
	memset(rtx->magic, 0x5a, sizeof(rtx->magic));
	rtx->lock_state = MZ_RTX_STATE_UNLOCK;

	ret = private_slot_rw(1, MZ_RPMB_SLOT_LOCK, lock_buffer,
			      MZ_RTX_SLOT_LEN);
	if (ret < 0)
		printk("[rpmb]ERROR: write unlock tag failed.\n");

	mutex_unlock(&lock_buffer_mutex);

	return ret;
}

/*
 * Read the lock tag and report it as the strings "lock" / "lost" / "unlock".
 * `len` is part of the ABI but the ROM never looks at it.
 */
int meizu_tlcrpmb_get_lock_status(u8 *lock_status, size_t len)
{
	u32 state;
	int ret;

	mutex_lock(&lock_buffer_mutex);

	ret = private_slot_rw(0, MZ_RPMB_SLOT_LOCK, lock_buffer,
			      MZ_RTX_SLOT_LEN);
	if (ret < 0) {
		printk("[rpmb]ERROR: get lock status error.\n");
		mutex_unlock(&lock_buffer_mutex);
		return ret;
	}

	state = ((struct system_rtx *)lock_buffer)->lock_state;
	if (state == MZ_RTX_STATE_LOCK)
		strcpy((char *)lock_status, "lock");
	else if (state == MZ_RTX_STATE_LOST)
		strcpy((char *)lock_status, "lost");
	else
		strcpy((char *)lock_status, "unlock");

	mutex_unlock(&lock_buffer_mutex);

	return ret;
}
