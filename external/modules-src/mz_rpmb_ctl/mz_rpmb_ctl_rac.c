// SPDX-License-Identifier: GPL-2.0
/*
 * mz_rpmb_ctl_rac.c - root tag + RAC half of mz_rpmb_ctl.
 *
 * Reconstructed from vendor_dlkm/mz_rpmb_ctl.ko (ROM .text 0x1a1c..0x2158).
 * This object owns root_buffer in .bss, root_buffer_mutex and magic[] in
 * .data, and both the second copy of remote_rsa_pk and rac_rsa_pk in .rodata.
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

static const struct RSAPublicKey rac_rsa_pk = {
	.len = 64,
	.n0inv = 0x9471116d,
	.n = {
		0x797f5f9b, 0x19ae3db3, 0x8a2e8a4f, 0xa425b7ea,
		0x0eeb6c36, 0xdbbc07bf, 0x2f9ef0e8, 0x27939ec3,
		0x5228e390, 0x0c1773bb, 0x6315308d, 0x17cef4ef,
		0x637a09d8, 0x9c1f6c65, 0x8e7d0375, 0x0d00c08a,
		0x2f7be6c4, 0xbb5e995f, 0x174761d0, 0x648c1812,
		0xfb2aedba, 0x48e8095b, 0xe599098d, 0xb095d63d,
		0xf7ecfe48, 0x48125695, 0x70f372fd, 0xc4868bab,
		0x13d0368f, 0xbfbebb81, 0x9af784f0, 0x53cc64dc,
		0xce6ebb51, 0x2e0baa7e, 0x23f49e4b, 0xa352b565,
		0x4b0b14f1, 0x2463a536, 0xfeeda421, 0x89c3d603,
		0xe1486074, 0xb858a7cb, 0xd6df6d1e, 0x45b05293,
		0xc3a8e2ba, 0x8fddac4d, 0xfdc0498b, 0xcbe60965,
		0xae091453, 0x0f06a508, 0x46054bf4, 0xc43cca28,
		0xc78cca6a, 0xbe287623, 0xc5fea63f, 0x603c9b0e,
		0xf05b6f6c, 0x88655374, 0x06e8e316, 0x6b7aff96,
		0x7ef366dc, 0xcf26f2c0, 0x294b74c0, 0xad9f2080,
	},
	.rr = {
		0x2795fe26, 0xb0375cbf, 0xaed0c69a, 0xac443aec,
		0x31aaf65c, 0x244bd509, 0x92cd565d, 0x22e16abd,
		0xa0106e43, 0xb16e9617, 0x37140868, 0x08533261,
		0x294742d6, 0x513335f3, 0x68e06701, 0x28aa1998,
		0xa925533e, 0x7a2d39f8, 0x0fb17362, 0x8fba1b4d,
		0x9a774401, 0x6a60cca5, 0x5b98c4f0, 0x1e00abcc,
		0x48c3f25d, 0xce9a8523, 0x8ab52d6f, 0xf7691b1d,
		0x5e451a94, 0x29649fb1, 0x98e59293, 0xccedfc81,
		0xadc51e33, 0x0358e4b2, 0xfe911c19, 0x1563a184,
		0x60bd76d3, 0xef446106, 0xe9175d2e, 0xa44a78e1,
		0x4ae0dcc6, 0x6dc27765, 0x90a20d91, 0x622e08f6,
		0x2129f347, 0xd47a25e0, 0x4f410fcf, 0x0d821634,
		0xa560cdda, 0xc702085b, 0x3c380365, 0x0ed6d2ee,
		0xf5a70f1f, 0xfdb9df26, 0x1242065e, 0xd05aa80b,
		0x747aeafb, 0xa8f20567, 0xd12d3e4d, 0x65f9278d,
		0x1d6f5063, 0x836d42c4, 0x7b1e9685, 0x3bfe10dc,
	},
	.exponent = 65537,
};

DEFINE_MUTEX(root_buffer_mutex);

/* 64 bytes of 0x5a: the tag header every RAC block starts with */
static u32 magic[16] = {
	0x5a5a5a5a, 0x5a5a5a5a, 0x5a5a5a5a, 0x5a5a5a5a,
	0x5a5a5a5a, 0x5a5a5a5a, 0x5a5a5a5a, 0x5a5a5a5a,
	0x5a5a5a5a, 0x5a5a5a5a, 0x5a5a5a5a, 0x5a5a5a5a,
	0x5a5a5a5a, 0x5a5a5a5a, 0x5a5a5a5a, 0x5a5a5a5a,
};

static u8 root_buffer[MZ_RTX_SLOT_LEN];

int meizu_tlcrpmb_root_device(u8 *rsa_buffer, size_t rsa_len)
{
	u8 seed[MZ_RPMB_SEED_LEN] = { 0 };
	struct system_rtx *rtx = (struct system_rtx *)root_buffer;
	int ret;

	ret = meizu_used_rsa_seed(seed, sizeof(seed));
	if (ret < 0) {
		printk("[rpmb] ERROR: get rsa seed failed.\n");
		return ret;
	}

	ret = rsa_with_sha1_verify(seed, sizeof(seed), &remote_rsa_pk,
				   rsa_buffer);
	if (ret < 0) {
		printk("[rpmb] ERROR: rsa verify failed.\n");
		return ret;
	}

	mutex_lock(&root_buffer_mutex);

	memset(root_buffer + MZ_RTX_MAGIC_LEN, 0,
	       MZ_RTX_SLOT_LEN - MZ_RTX_MAGIC_LEN);
	memset(rtx->magic, 0x5a, sizeof(rtx->magic));
	rtx->enable = 1;

	ret = private_slot_rw(1, MZ_RPMB_SLOT_ROOT, root_buffer,
			      MZ_RTX_SLOT_LEN);
	if (ret < 0)
		printk("[rpmb]ERROR: write unroot tag failed.\n");

	mutex_unlock(&root_buffer_mutex);

	return ret;
}

int meizu_tlcrpmb_unroot_device(void)
{
	int ret;

	mutex_lock(&root_buffer_mutex);

	memset(root_buffer, 0, MZ_RTX_SLOT_LEN);
	ret = private_slot_rw(1, MZ_RPMB_SLOT_ROOT, root_buffer,
			      MZ_RTX_SLOT_LEN);
	if (ret < 0)
		printk("[rpmb]ERROR: write unroot tag failed.\n");

	mutex_unlock(&root_buffer_mutex);

	return ret;
}

/*
 * Verify the RAC blob against the chip id.  Returns 1 when the RAC signature
 * checks out, 0 otherwise.
 */
int is_rac_correct(void)
{
	u8 rac[MZ_RPMB_SIGNATURE_LEN] = { 0 };
	char chipid[MZ_RPMB_CHIPID_LEN];
	int ret = 0;

	if (meizu_tlcrpmb_read_rac(rac, sizeof(rac)) < 0)
		return 0;

	strncpy(chipid, meizu_get_chipid(), sizeof(chipid));
	if (rsa_with_sha1_verify(chipid, sizeof(chipid), &rac_rsa_pk, rac) < 0) {
		printk("[rpmb]<mz_verify_rac> ERROR: RAC buffer signature verify failed.\n");
		return 0;
	}

	ret = 1;

	return ret;
}

int meizu_tlcrpmb_read_rac(u8 *rac, size_t len)
{
	int ret;

	mutex_lock(&root_buffer_mutex);

	ret = private_slot_rw(0, MZ_RPMB_SLOT_RAC, root_buffer,
			      MZ_RTX_SLOT_LEN);
	if (ret < 0) {
		printk("[rpmb]ERROR: Read root authentication code failed.\n");
		mutex_unlock(&root_buffer_mutex);
		return ret;
	}

	if (memcmp(root_buffer, magic, sizeof(magic))) {
		printk("[rpmb]ERROR: RAC magicNo is wrong.\n");
		memset(rac, 0, len);
		ret = -1;
		mutex_unlock(&root_buffer_mutex);
		return ret;
	}

	memcpy(rac, root_buffer + MZ_RTX_MAGIC_LEN, len);

	mutex_unlock(&root_buffer_mutex);

	return ret;
}

int meizu_tlcrpmb_is_dev_rooted(void)
{
	u8 rac[MZ_RPMB_SIGNATURE_LEN] = { 0 };
	char chipid[MZ_RPMB_CHIPID_LEN];
	struct system_rtx *rtx = (struct system_rtx *)root_buffer;
	int verified = 0;
	int rooted;
	int ret;

	if (meizu_tlcrpmb_read_rac(rac, sizeof(rac)) >= 0) {
		strncpy(chipid, meizu_get_chipid(), sizeof(chipid));
		if (rsa_with_sha1_verify(chipid, sizeof(chipid), &rac_rsa_pk,
					 rac) >= 0)
			verified = 1;
		else
			printk("[rpmb]<mz_verify_rac> ERROR: RAC buffer signature verify failed.\n");
	}

	mutex_lock(&root_buffer_mutex);

	memset(root_buffer, 0, MZ_RTX_SLOT_LEN);
	ret = private_slot_rw(0, MZ_RPMB_SLOT_ROOT, root_buffer,
			      MZ_RTX_SLOT_LEN);
	if (ret < 0) {
		printk("[rpmb]ERROR: is_dev_rooted error.\n");
		mutex_unlock(&root_buffer_mutex);
		return ret;
	}

	if (is_secure_chip() && !bootloader_is_unlock() && !verified)
		rooted = 0;
	else
		rooted = (rtx->enable == MZ_RTX_STATE_ROOT);

	mutex_unlock(&root_buffer_mutex);

	return rooted;
}

int meizu_tlcrpmb_write_rac(u8 *rac, size_t len)
{
	u8 chipid[MZ_RPMB_CHIPID_LEN];
	int ret;

	if (strncmp(rac + 8, "RAC", 3)) {
		printk("[rpmb] ERROR: RAC buffer nonce error.\n");
		return -1;
	}

	strncpy(chipid, meizu_get_chipid(), sizeof(chipid));
	ret = rsa_with_sha1_verify(chipid, sizeof(chipid), &rac_rsa_pk,
				   rac + 0x28);
	if (ret < 0) {
		printk("[rpmb] ERROR: RAC buffer signature verify failed.\n");
		return ret;
	}

	mutex_lock(&root_buffer_mutex);

	memset(root_buffer + MZ_RTX_MAGIC_LEN, 0,
	       MZ_RTX_SLOT_LEN - MZ_RTX_MAGIC_LEN);
	memcpy(root_buffer, magic, sizeof(magic));
	memcpy(root_buffer + MZ_RTX_MAGIC_LEN, rac + 0x28,
	       MZ_RPMB_SIGNATURE_LEN);

	ret = private_slot_rw(1, MZ_RPMB_SLOT_RAC, root_buffer,
			      MZ_RTX_SLOT_LEN);
	if (ret < 0)
		printk("[rpmb]ERROR: Write root authentication code failed.\n");

	mutex_unlock(&root_buffer_mutex);

	return ret;
}

int meizu_tlcrpmb_clear_rac(void)
{
	int ret;

	mutex_lock(&root_buffer_mutex);

	memset(root_buffer, 0, MZ_RTX_SLOT_LEN);
	ret = private_slot_rw(1, MZ_RPMB_SLOT_RAC, root_buffer,
			      MZ_RTX_SLOT_LEN);
	if (ret < 0)
		printk("[rpmb]ERROR: Clear root authentication code failed.\n");

	mutex_unlock(&root_buffer_mutex);

	return ret;
}
