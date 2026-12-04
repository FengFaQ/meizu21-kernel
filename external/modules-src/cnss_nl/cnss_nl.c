// SPDX-License-Identifier: GPL-2.0
/*
 * cnss_nl - Qualcomm CLD80211 generic netlink family (vendor module).
 *
 * Reconstructed from the vendor cnss_nl.ko (ROM image).  The module registers
 * a generic netlink family named "cld80211" with 40 commands (cmd 1..40) and
 * seven multicast groups.  Peer modules register a per-command callback with
 * register_cld_cmd_cb(); the netlink command handler looks the callback up
 * from info->user_ptr[] filled by cld80211_pre_doit().
 */

#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/netlink.h>
#include <linux/of.h>
#include <linux/skbuff.h>
#include <linux/string.h>
#include <linux/types.h>
#include <net/genetlink.h>

/* Number of netlink commands (cmd ids 1..40). */
#define CLD80211_CMD_MAX	40

/*
 * Attribute ids.  Names are reconstructed; only the numeric values and the
 * per-attribute policy below are observable in the ROM image.
 */
enum cld80211_attr {
	CLD80211_ATTR_VENDOR_DATA = 1,
	CLD80211_ATTR_VENDOR_EVENTS,
	CLD80211_ATTR_VENDOR_CMD,
	CLD80211_ATTR_NL80211_DRV,
	CLD80211_ATTR_RSP_BUF,
	CLD80211_ATTR_META_DATA,
	CLD80211_ATTR_MAX = CLD80211_ATTR_META_DATA,
};

/*
 * Callback registered by peer modules.  Argument order is taken from the
 * ROM call site in cld80211_doit(): x0 = payload, w1 = payload length,
 * x2 = opaque context, w3 = netlink port id.
 */
typedef void (*cld80211_cb_t)(void *data, int len, void *ctx, u32 portid);

struct cld80211_cb {
	cld80211_cb_t cb;
	void *ctx;
};

static struct cld80211_cb nl_data[CLD80211_CMD_MAX];

static struct genl_ops nl_ops[CLD80211_CMD_MAX];

static int cld80211_doit(struct sk_buff *skb, struct genl_info *info);
static int cld80211_pre_doit(const struct genl_ops *ops, struct sk_buff *skb,
			     struct genl_info *info);

static const struct nla_policy cld80211_policy[CLD80211_ATTR_MAX + 1] = {
	[CLD80211_ATTR_VENDOR_DATA] = { .type = NLA_NESTED },
	[CLD80211_ATTR_VENDOR_EVENTS] = { .type = NLA_BINARY, .len = 4096 },
	[CLD80211_ATTR_VENDOR_CMD] = { .type = NLA_BINARY, .len = 4096 },
	[CLD80211_ATTR_NL80211_DRV] = { .type = NLA_U32 },
	[CLD80211_ATTR_RSP_BUF] = { .type = NLA_NESTED },
	[CLD80211_ATTR_META_DATA] = { .type = NLA_UNSPEC },
};

static const struct genl_multicast_group nl_mcgrps[] = {
	{ .name = "svc_msgs" },
	{ .name = "host_logs" },
	{ .name = "fw_logs" },
	{ .name = "per_pkt_stats" },
	{ .name = "diag_events" },
	{ .name = "fatal_events" },
	{ .name = "oem_msgs" },
};


static struct genl_family cld80211_fam __ro_after_init = {
	.name = "cld80211",
	.version = 1,
	.maxattr = CLD80211_ATTR_MAX,
	.netnsok = true,
	.policy = cld80211_policy,
	.pre_doit = cld80211_pre_doit,
	.ops = nl_ops,
	.n_ops = ARRAY_SIZE(nl_ops),
	.mcgrps = nl_mcgrps,
	.n_mcgrps = ARRAY_SIZE(nl_mcgrps),
	.module = THIS_MODULE,
};


int register_cld_cmd_cb(u8 cmd, void *cb, void *ctx)
{
	size_t idx;

	if (cmd < 1 || cmd > CLD80211_CMD_MAX)
		return -EINVAL;

	idx = cmd - 1;
	nl_data[idx].cb = (cld80211_cb_t)cb;
	nl_data[idx].ctx = ctx;

	return 0;
}
EXPORT_SYMBOL(register_cld_cmd_cb);

int deregister_cld_cmd_cb(u8 cmd)
{
	size_t idx;

	if (cmd < 1 || cmd > CLD80211_CMD_MAX)
		return -EINVAL;

	idx = cmd - 1;
	nl_data[idx].cb = NULL;
	nl_data[idx].ctx = NULL;

	return 0;
}
EXPORT_SYMBOL(deregister_cld_cmd_cb);

struct genl_family *cld80211_get_genl_family(void)
{
	return &cld80211_fam;
}
EXPORT_SYMBOL(cld80211_get_genl_family);

static int cld80211_pre_doit(const struct genl_ops *ops, struct sk_buff *skb,
			     struct genl_info *info)
{
	if (ops->cmd > CLD80211_CMD_MAX) {
		pr_err("CLD80211: Command Not supported: %u\n", ops->cmd);
		return -EOPNOTSUPP;
	}

	info->user_ptr[0] = nl_data[ops->cmd - 1].cb;
	info->user_ptr[1] = nl_data[ops->cmd - 1].ctx;

	return 0;
}

static int cld80211_doit(struct sk_buff *skb, struct genl_info *info)
{
	cld80211_cb_t cb = info->user_ptr[0];
	struct nlattr *attr;

	if (!cb) {
		pr_err("CLD80211: Not supported\n");
		return -EOPNOTSUPP;
	}

	attr = info->attrs[CLD80211_ATTR_VENDOR_DATA];
	if (!attr) {
		pr_err("CLD80211: No CLD80211_ATTR_VENDOR_DATA\n");
		return -EINVAL;
	}

	cb(nla_data(attr), nla_len(attr) - 4, info->user_ptr[1],
	   info->snd_portid);

	return 0;
}

int __init init_module(void)
{
	struct device_node *np;
	int i;
	int ret;

	np = of_find_node_with_property(NULL, "qcom,wlan");
	if (!np)
		return -ENODEV;

	while (!of_device_is_available(np)) {
		np = of_find_node_with_property(np, "qcom,wlan");
		if (!np)
			return -ENODEV;
	}

	memset(nl_ops, 0, sizeof(nl_ops));
	pr_info("CLD80211: Initializing\n");

	for (i = 1; i <= CLD80211_CMD_MAX; i++) {
		nl_ops[i - 1].doit = cld80211_doit;
		nl_ops[i - 1].cmd = i;
		nl_ops[i - 1].flags = GENL_ADMIN_PERM;
	}

	ret = genl_register_family(&cld80211_fam);
	if (ret)
		pr_err("CLD80211: Failed to register cld80211 family: %d\n",
		       ret);

	return ret;
}

void __exit cleanup_module(void)
{
	genl_unregister_family(&cld80211_fam);
}

static inline initcall_t __maybe_unused __inittest(void)
{
	return init_module;
}

static inline exitcall_t __maybe_unused __exittest(void)
{
	return cleanup_module;
}

___ADDRESSABLE(init_module, __initdata);
___ADDRESSABLE(cleanup_module, __exitdata);

MODULE_DESCRIPTION("CNSS generic netlink module");
MODULE_LICENSE("GPL v2");
