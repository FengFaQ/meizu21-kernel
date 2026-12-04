/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _MZ_NWH_H
#define _MZ_NWH_H

#include <linux/types.h>
#include <linux/spinlock.h>

typedef union mznet_skinfo {
	struct {
		uint32_t tgid;
		uint32_t reserved;
	} c;
	uint64_t android_oem_data;
} mznet_skinfo_t;

typedef struct rx_data_ipv4 {
	uint64_t ts;
	char ltime[40];
	uint32_t uid;
	uint32_t pid;
	char src_ip[25];
	uint32_t src_port;
	char dest_ip[25];
	uint32_t dest_port;
} rx_data_ipv4_t;

extern u64 wakeup_ts;
extern spinlock_t pm_wakeup_lock;
extern char *wakeup_ltime;
extern rx_data_ipv4_t rx_data_ipv4;

extern const char *current_process_name(void);
extern uint64_t mdf_get_log_timestamp(void);
extern void mdf_get_localtime_with_usec(char *tbuf, int len);

extern int proc_mz_net_init(void);
extern int data_wakeup_hook_init(void);
extern void data_wakeup_hook_fini(void);
extern int get_sk_pid_hook_init(void);
extern void get_sk_pid_hook_fini(void);

#endif
