/* SPDX-License-Identifier: GPL-2.0-only WITH Linux-syscall-note */
#ifndef _UAPI_LINUX_AI11BA_DTOF_H
#define _UAPI_LINUX_AI11BA_DTOF_H

#include <linux/ioctl.h>
#include <linux/types.h>

#define DTOF_IOC_MAGIC 0x41

#define DTOF_BATCH_MAX_TRANSFERS 16
#define DTOF_BATCH_MAX_WORDS 64

struct dtof_rw_register {
	__u8 reg_addr;
	__u8 reserved;
	__u16 reg_val;
};

struct dtof_readram {
	__u16 len;
	__u16 offset;
	__u32 reserved;
	__u64 buf;
};

struct dtof_registers {
	__u8 is_write;
	__u8 start_addr;
	__u16 len;
	__u32 delay_us;
	__u16 buf[DTOF_BATCH_MAX_WORDS];
};

struct dtof_rw_reg_batch {
	__u8 len;
	__u8 reserved[3];
	struct dtof_registers reg_data[DTOF_BATCH_MAX_TRANSFERS];
};

struct dtof_state {
	__u32 reset_state;
	__u32 reset_count;
};

/*
 * M2481 userspace command encodings use _IOR for read and write payloads
 * alike.
 */
#define DTOF_IOCTL_READ_REG \
	_IOR(DTOF_IOC_MAGIC, 0x00, struct dtof_rw_register)
#define DTOF_IOCTL_WRITE_REG \
	_IOR(DTOF_IOC_MAGIC, 0x01, struct dtof_rw_register)
#define DTOF_IOCTL_READ_RAM \
	_IOR(DTOF_IOC_MAGIC, 0x02, struct dtof_readram)
#define DTOF_IOCTL_RESET _IO(DTOF_IOC_MAGIC, 0x03)
#define DTOF_IOCTL_POWER_COMPAT _IO(DTOF_IOC_MAGIC, 0x07)
#define DTOF_IOCTL_RW_BATCH \
	_IOR(DTOF_IOC_MAGIC, 0x0a, struct dtof_rw_reg_batch)
#define DTOF_IOCTL_GET_STATE \
	_IOR(DTOF_IOC_MAGIC, 0x0f, struct dtof_state)

#endif /* _UAPI_LINUX_AI11BA_DTOF_H */
