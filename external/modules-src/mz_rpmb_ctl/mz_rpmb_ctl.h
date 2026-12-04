/* SPDX-License-Identifier: GPL-2.0 */
/*
 * mz_rpmb_ctl.h - shared declarations for the reconstructed mz_rpmb_ctl
 * module (Meizu 21 / M2461 / SM8650).
 *
 * The ROM module is a three-object build: the ioctl/handler layer, the
 * seed/lock-tag layer and the root/RAC layer.  The split is proven by the ROM
 * itself:
 *
 *   .text   0x0004..0x1560  ioctl layer      -> mz_rpmb_ctl_api.c
 *           0x1568..0x1a18  seed/lock layer  -> mz_rpmb_ctl_lock.c
 *           0x1a1c..0x2158  root/RAC layer   -> mz_rpmb_ctl_rac.c
 *   .rodata 0x008c          remote_rsa_pk    (lock layer)
 *           0x0298          remote_rsa_pk    (root layer, second copy)
 *           0x04a4          rac_rsa_pk       (root layer)
 *   .data   0x01f0/0x0220   lock layer mutexes
 *           0x0250/0x0280   root layer mutex + magic[]
 *   .bss    0x4f48..0x4f5d  seed/lock layer buffers
 *           0x535d          root layer buffer
 *
 * No call from one layer into another is inlined in the ROM, which only
 * happens when the callee lives in a different translation unit.
 */

#ifndef _MZ_RPMB_CTL_H
#define _MZ_RPMB_CTL_H

#include <linux/fs.h>
#include <linux/kernel.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/random.h>
#include <linux/string.h>
#include <linux/types.h>
#include <linux/uaccess.h>

/* ------------------------------------------------------------------ */
/* imports                                                            */
/* ------------------------------------------------------------------ */

/* meizu_private.ko */
extern int private_slot_rw(int write, int slot, void *buffer, size_t len);
extern int param_slot_rw(int write, int slot, void *buffer, size_t len);

/* meizu_private.ko (meizu_rsa.c) */
struct RSAPublicKey {
	int len;
	u32 n0inv;
	u32 n[64];
	u32 rr[64];
	int exponent;
};

extern int rsa_with_sha1_verify(const u8 *data, u16 len,
				const struct RSAPublicKey *key,
				const u8 *signature);

/* mz_info.ko */
extern char *meizu_get_chipid(void);
extern int is_secure_chip(void);
extern int bootloader_is_unlock(void);

/* ------------------------------------------------------------------ */
/* constants                                                          */
/* ------------------------------------------------------------------ */

/* rpmb_ctl_ioctl only accepts this single command number. */
#define MZ_RPMB_CTL_IOCTL	0x2a761729u

/*
 * The first 4 bytes of the user message select the handler.  The ROM
 * computes `opt - 0x21560780` and rejects anything above 0x22.
 */
#define MZ_RPMB_OPT_BASE	0x21560780u

#define MZ_RPMB_OPT_UNLOCK_DEVICE	0
#define MZ_RPMB_OPT_ENTER_LOST_MODE	1
#define MZ_RPMB_OPT_ENTER_LOCK_MODE	2
#define MZ_RPMB_OPT_GET_RSA_SEED	3
#define MZ_RPMB_OPT_ROOT_DEVICE		4
#define MZ_RPMB_OPT_UNROOT_DEVICE	5
#define MZ_RPMB_OPT_SLOT_WRITE		6
#define MZ_RPMB_OPT_SLOT_READ		7
#define MZ_RPMB_OPT_GET_VERSION		8
#define MZ_RPMB_OPT_DEV_LOCK_STATE	9
#define MZ_RPMB_OPT_GET_ROOT_STATE	0x10
#define MZ_RPMB_OPT_READ_RAC		0x11
#define MZ_RPMB_OPT_WRITE_RAC		0x12
#define MZ_RPMB_OPT_CLEAR_RAC		0x13
#define MZ_RPMB_OPT_VERIFY_DEVICE	0x22

/* private_slot_info.slot_magic, compared as a 32-bit big-endian literal. */
#define MZ_RPMB_SLOT_MAGIC_COMMON	0x434f4d4d	/* 'C','O','M','M' */
#define MZ_RPMB_SLOT_MAGIC_RECOVERY	0x5245434f	/* 'R','E','C','O' */
#define MZ_RPMB_SLOT_MAGIC_SENSOR	0x53454e53	/* 'S','E','N','S' */

/* RPMB slots used by the module. */
#define MZ_RPMB_SLOT_ROOT		0x10
#define MZ_RPMB_SLOT_LOCK		0x11
#define MZ_RPMB_SLOT_RAC		0x42
#define MZ_RPMB_SLOT_RECOVERY		0x107
#define MZ_RPMB_SLOT_SENSOR		0x200

/* lock_state values stored in the root/lock tag. */
#define MZ_RTX_STATE_NONE		0
#define MZ_RTX_STATE_ROOT		1
#define MZ_RTX_STATE_UNROOT		2
#define MZ_RTX_STATE_LOCK		3
#define MZ_RTX_STATE_LOST		4
#define MZ_RTX_STATE_UNLOCK		5

/* every private slot payload is a 0x400-byte tag with a 0x40-byte header */
#define MZ_RTX_MAGIC_LEN		0x40
#define MZ_RTX_SLOT_LEN			0x400

/* reply words the ROM folds into a single 32-bit field */
#define MZ_RPMB_RSP_LOCK		0x25570726u
#define MZ_RPMB_RSP_LOST		0x25570725u
#define MZ_RPMB_RSP_UNLOCK		0x25570722u
#define MZ_RPMB_RSP_NOT_ROOTED		0x25570739u
#define MZ_RPMB_RSP_ROOTED		0x25570730u

#define MZ_RPMB_SEED_LEN		0x14
#define MZ_RPMB_SIGNATURE_LEN		0x100
#define MZ_RPMB_CHIPID_LEN		0x30

/* ------------------------------------------------------------------ */
/* types                                                             */
/* ------------------------------------------------------------------ */

struct rpmb_ctl_head {
	u32 opt;
	s32 retval;
};

struct rpmb_ctl_msg {
	struct rpmb_ctl_head head;
	union {
		u8 rsa_seed[20];
		u8 rsa_signature[256];
		u32 api_version;
		u32 root_state;
		u32 lock_state;
		s32 verify_device;
	};
};

struct rpmb_slot_info {
	u32 slot_offset;
	u32 reserve;
	u8 nonce[32];
	u8 buf[256];
	u8 signature[256];
};

struct rpmb_slot_msg {
	struct rpmb_ctl_head head;
	struct rpmb_slot_info info;
};

struct private_slot_info {
	struct rpmb_ctl_head head;
	u32 slot_magic;
	u32 slot_number;
	u8 buf[2048];
};

/* tag layout of the private lock/root slot (76 bytes inside a 0x400 slot) */
struct system_rtx {
	u32 magic[16];
	u32 product;
	u32 enable;
	u32 lock_state;
};

/* Defined in mz_rpmb_ctl_lock.c (the ROM's .data order puts it there) but
 * used by the private-slot handlers in mz_rpmb_ctl_api.c. */
extern struct mutex slot_buffer_mutex;

/* ------------------------------------------------------------------ */
/* ioctl layer <-> seed/lock/root layer                               */
/* ------------------------------------------------------------------ */

int rpmb_get_seed(u8 *buf, size_t len);

int rpmb_ctl_opt_dev_lock_state(struct rpmb_ctl_msg *msg);
int rpmb_ctl_opt_enter_lock_mode(struct rpmb_ctl_msg *msg);
int rpmb_ctl_opt_enter_lost_mode(struct rpmb_ctl_msg *msg);
int rpmb_ctl_opt_get_root_state(struct rpmb_ctl_msg *msg);
int rpmb_ctl_opt_root_device(struct rpmb_ctl_msg *msg);
int rpmb_ctl_opt_unlock_device(struct rpmb_ctl_msg *msg);
int rpmb_ctl_opt_unroot_device(struct rpmb_ctl_msg *msg);

int rpmb_slot_opt_clear_rac(struct rpmb_slot_msg *msg);
int rpmb_slot_opt_read(struct private_slot_info *msg);
int rpmb_slot_opt_read_rac(struct rpmb_slot_msg *msg);
int rpmb_slot_opt_write(struct private_slot_info *msg);
int rpmb_slot_opt_write_rac(struct rpmb_slot_msg *msg);

int meizu_tlcrpmb_clear_rac(void);
int meizu_tlcrpmb_enter_lock_mode(void);
int meizu_tlcrpmb_enter_lost_mode(void);
int meizu_tlcrpmb_get_lock_status(u8 *lock_status, size_t len);
int meizu_tlcrpmb_get_rsa_seed(u8 *buf, size_t len);
int meizu_tlcrpmb_is_dev_rooted(void);
int meizu_tlcrpmb_read_rac(u8 *rac, size_t len);
int meizu_tlcrpmb_root_device(u8 *rsa_buffer, size_t rsa_len);
int meizu_tlcrpmb_unlock_device(u8 *rsa_buffer, size_t rsa_len);
int meizu_tlcrpmb_unroot_device(void);
int meizu_tlcrpmb_write_rac(u8 *rac, size_t len);
int meizu_used_rsa_seed(u8 *rsa_buffer, size_t rsa_len);

int is_rac_correct(void);

#endif /* _MZ_RPMB_CTL_H */
