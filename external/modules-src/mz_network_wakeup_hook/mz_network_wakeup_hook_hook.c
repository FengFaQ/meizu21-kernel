// SPDX-License-Identifier: GPL-2.0-only
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/types.h>
#include <linux/string.h>
#include <linux/kprobes.h>
#include <linux/skbuff.h>
#include <linux/netdevice.h>
#include <linux/net.h>
#include <linux/in.h>
#include <linux/in6.h>
#include <linux/ip.h>
#include <linux/ipv6.h>
#include <linux/tcp.h>
#include <linux/udp.h>
#include <linux/if_ether.h>
#include <linux/byteorder/generic.h>
#include <linux/netfilter.h>
#include <linux/netfilter_ipv4.h>
#include <linux/netfilter_ipv6.h>
#include <net/net_namespace.h>
#include <net/sock.h>
#include <net/tcp_states.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/sched.h>
#include <linux/uidgid.h>
#include <asm/ptrace.h>

#include "mz_network_wakeup_hook.h"

static volatile int mz_pm_wakeup;

static int handler_pm_system_irq_wakeup(struct kprobe *kp, struct pt_regs *regs);
static unsigned int mz_input_hook_v4(void *priv, struct sk_buff *skb,
				     const struct nf_hook_state *state);
static unsigned int mz_input_hook_v6(void *priv, struct sk_buff *skb,
				     const struct nf_hook_state *state);
static void mz_wakeup_hook(struct sk_buff *skb, bool is_ipv6, bool is_output);

static struct kprobe kp_pm_system_irq_wakeup = {
	.symbol_name = "pm_system_irq_wakeup",
	.pre_handler = handler_pm_system_irq_wakeup,
};

static struct nf_hook_ops mz_nf_hook_ops[] __read_mostly = {
	{
		.hook = mz_input_hook_v4,
		.pf = NFPROTO_IPV4,
		.hooknum = NF_INET_LOCAL_IN,
		.priority = NF_IP_PRI_FIRST,
	},
	{
		.hook = mz_input_hook_v6,
		.pf = NFPROTO_IPV6,
		.hooknum = NF_INET_LOCAL_IN,
		.priority = NF_IP_PRI_FIRST,
	},
};

int data_wakeup_hook_init(void)
{
	int ret;

	wakeup_ltime = kzalloc(40, GFP_KERNEL);
	if (!wakeup_ltime) {
		printk("[wakeup_data_hook] wakeup_ltime alloc failed\n");
		return -1;
	}

	ret = register_kprobe(&kp_pm_system_irq_wakeup);
	if (ret < 0) {
		printk("[wakeup_data_hook] register pm_system_irq_wakeup kprobe failed with %d\n",
		       ret);
		return ret;
	}

	ret = nf_register_net_hooks(&init_net, mz_nf_hook_ops,
				    ARRAY_SIZE(mz_nf_hook_ops));
	if (ret < 0) {
		printk("[wakeup_data_hook] module failed to init netfilter!\n");
		unregister_kprobe(&kp_pm_system_irq_wakeup);
		return ret;
	}

	printk("[wakeup_data_hook] init successful!");
	return 0;
}

void data_wakeup_hook_fini(void)
{
	kfree(wakeup_ltime);
	unregister_kprobe(&kp_pm_system_irq_wakeup);
	nf_unregister_net_hooks(&init_net, mz_nf_hook_ops,
				ARRAY_SIZE(mz_nf_hook_ops));
}

static int handler_pm_system_irq_wakeup(struct kprobe *kp, struct pt_regs *regs)
{
	mz_pm_wakeup = 1;
	wakeup_ts = mdf_get_log_timestamp();
	mdf_get_localtime_with_usec(wakeup_ltime, 40);
	return 0;
}

static unsigned int mz_input_hook_v4(void *priv, struct sk_buff *skb,
				     const struct nf_hook_state *state)
{
	mz_wakeup_hook(skb, false, true);
	return NF_ACCEPT;
}

static unsigned int mz_input_hook_v6(void *priv, struct sk_buff *skb,
				     const struct nf_hook_state *state)
{
	mz_wakeup_hook(skb, true, true);
	return NF_ACCEPT;
}

static void mz_wakeup_hook(struct sk_buff *skb, bool is_ipv6, bool is_output)
{
	struct sock *sk;
	bool is_tcp = false;
	bool is_udp = false;
	const u8 *sa, *da;
	u16 sport, dport;
	u64 ts;
	u32 uid, pid;
	const char *dev_name;
	char timebuf[40] = {0};
	char src_ip[25] = {0};
	char dst_ip[25] = {0};

	if (is_ipv6) {
		struct ipv6hdr *ip6h = ipv6_hdr(skb);

		if (skb->protocol == htons(ETH_P_IPV6) && ip6h) {
			if (ip6h->nexthdr == IPPROTO_TCP &&
			    skb_transport_header(skb) &&
			    ip6h->saddr.s6_addr32[3] != htonl(1) &&
			    ip6h->daddr.s6_addr32[3] != htonl(1))
				is_tcp = true;
			else
				is_tcp = false;
			if (ip6h->nexthdr == IPPROTO_UDP &&
			    skb_transport_header(skb) &&
			    ip6h->saddr.s6_addr32[3] != htonl(1) &&
			    ip6h->daddr.s6_addr32[3] != htonl(1))
				is_udp = true;
			else
				is_udp = false;
		}
	} else {
		struct iphdr *iph = ip_hdr(skb);

		if (skb->protocol == htons(ETH_P_IP) && iph) {
			if (iph->protocol == IPPROTO_TCP &&
			    skb_transport_header(skb) &&
			    iph->saddr != htonl(INADDR_LOOPBACK) &&
			    iph->daddr != htonl(INADDR_LOOPBACK))
				is_tcp = true;
			else
				is_tcp = false;
			if (iph->protocol == IPPROTO_UDP &&
			    skb_transport_header(skb) &&
			    iph->saddr != htonl(INADDR_LOOPBACK) &&
			    iph->daddr != htonl(INADDR_LOOPBACK))
				is_udp = true;
			else
				is_udp = false;
		}
	}

	if (!is_tcp && !is_udp)
		return;

	spin_lock_bh(&pm_wakeup_lock);
	if (!mz_pm_wakeup) {
		spin_unlock_bh(&pm_wakeup_lock);
		return;
	}
	mz_pm_wakeup = 0;
	spin_unlock_bh(&pm_wakeup_lock);

	sk = skb->sk;
	if (!sk) {
		pid = -1;
		uid = -1;
	} else {
		if (sk->__sk_common.skc_state == TCP_NEW_SYN_RECV)
			sk = sk->__sk_common.skc_listener;
		if (!sk) {
			pid = -1;
			uid = -1;
		} else {
			uid = (sk->__sk_common.skc_state != TCP_TIME_WAIT &&
			       sk->__sk_common.skc_state != TCP_NEW_SYN_RECV &&
			       sk->sk_socket) ? __kuid_val(sk->sk_uid) : 0;
			pid = (sk->__sk_common.skc_state != TCP_TIME_WAIT &&
			       sk->__sk_common.skc_state != TCP_NEW_SYN_RECV &&
			       sk->sk_socket) ?
			      ((mznet_skinfo_t *)&sk->android_oem_data1)->c.tgid : 0;
		}
	}

	{
		struct iphdr *iph = ip_hdr(skb);

		sa = (const u8 *)&iph->saddr;
		da = (const u8 *)&iph->daddr;
	}
	scnprintf(src_ip, sizeof(src_ip), "%u.%u.%u.%u",
		  sa[0], sa[1], sa[2], sa[3]);
	scnprintf(dst_ip, sizeof(dst_ip), "%u.%u.%u.%u",
		  da[0], da[1], da[2], da[3]);

	{
		u16 *ports = (u16 *)skb_transport_header(skb);

		sport = ntohs(ports[0]);
		dport = ntohs(ports[1]);
	}

	ts = mdf_get_log_timestamp();
	mdf_get_localtime_with_usec(timebuf, sizeof(timebuf));

	spin_lock_bh(&pm_wakeup_lock);
	rx_data_ipv4.ts = ts;
	strcpy(rx_data_ipv4.ltime, timebuf);
	rx_data_ipv4.uid = uid;
	rx_data_ipv4.pid = pid;
	strcpy(rx_data_ipv4.src_ip, src_ip);
	rx_data_ipv4.src_port = sport;
	strcpy(rx_data_ipv4.dest_ip, dst_ip);
	rx_data_ipv4.dest_port = dport;
	spin_unlock_bh(&pm_wakeup_lock);

	dev_name = "null";
	if (skb->dev && skb->dev->name[0])
		dev_name = skb->dev->name;

	printk("[wakeup_data_hook][%d:%.15s][0x%llx]%s %s, in:%u, %s:[%s:%u, %s:%u], uid:%d, pid:%d\n",
	       in_interrupt() ? 0 : current->pid, current_process_name(),
	       (unsigned long long)ts, timebuf, dev_name, 1,
	       is_tcp ? "TCP" : "UDP", src_ip, sport, dst_ip, dport, uid, pid);
}

