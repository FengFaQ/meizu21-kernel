// SPDX-License-Identifier: GPL-2.0-only
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/types.h>
#include <linux/kprobes.h>
#include <linux/sched.h>
#include <linux/net.h>
#include <net/sock.h>
#include <asm/ptrace.h>

#include "mz_network_wakeup_hook.h"

static int handlerl1(struct kprobe *kp, struct pt_regs *regs);
static int handlerl2(struct kprobe *kp, struct pt_regs *regs);

static struct kprobe kp_arr1[] = {
	{ .symbol_name = "tcp_connect", .pre_handler = handlerl1 },
	{ .symbol_name = "ip4_datagram_connect", .pre_handler = handlerl1 },
	{ .symbol_name = "ip6_datagram_connect", .pre_handler = handlerl1 },
	{ .symbol_name = "inet_csk_accept", .pre_handler = handlerl1 },
	{ .symbol_name = "inet_send_prepare", .pre_handler = handlerl1 },
};

static struct kprobe kp_arr2 = {
	.symbol_name = "inet_bind",
	.pre_handler = handlerl2,
};

int get_sk_pid_hook_init(void)
{
	int ret;

	ret = register_kprobe(&kp_arr1[0]);
	if (ret < 0)
		printk("[get_sk_pid] register %s kprobe fialed with %d\n",
		       kp_arr1[0].symbol_name, ret);
	ret = register_kprobe(&kp_arr1[1]);
	if (ret < 0)
		printk("[get_sk_pid] register %s kprobe fialed with %d\n",
		       kp_arr1[1].symbol_name, ret);
	ret = register_kprobe(&kp_arr1[2]);
	if (ret < 0)
		printk("[get_sk_pid] register %s kprobe fialed with %d\n",
		       kp_arr1[2].symbol_name, ret);
	ret = register_kprobe(&kp_arr1[3]);
	if (ret < 0)
		printk("[get_sk_pid] register %s kprobe fialed with %d\n",
		       kp_arr1[3].symbol_name, ret);
	ret = register_kprobe(&kp_arr1[4]);
	if (ret < 0)
		printk("[get_sk_pid] register %s kprobe fialed with %d\n",
		       kp_arr1[4].symbol_name, ret);
	ret = register_kprobe(&kp_arr2);
	if (ret < 0)
		printk("[get_sk_pid] register %s kprobe fialed with %d\n",
		       kp_arr2.symbol_name, ret);

	printk(KERN_ERR "[get_sk_pid] init successful!");
	return 0;
}

void get_sk_pid_hook_fini(void)
{
	unregister_kprobe(&kp_arr2);
}

static int handlerl1(struct kprobe *kp, struct pt_regs *regs)
{
	struct sock *sk = (struct sock *)regs->regs[0];

	((mznet_skinfo_t *)&sk->android_oem_data1)->c.tgid = current->tgid;
	return 0;
}

static int handlerl2(struct kprobe *kp, struct pt_regs *regs)
{
	struct socket *sock = (struct socket *)regs->regs[0];
	struct sock *sk = sock->sk;

	((mznet_skinfo_t *)&sk->android_oem_data1)->c.tgid = current->tgid;
	return 0;
}
