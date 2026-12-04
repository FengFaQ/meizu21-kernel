/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Minimal declaration set for the datarmnet module-hook framework.
 *
 * The datarmnet "core" tree (vendor/qcom/opensource/datarmnet/core) is not
 * part of the published datarmnet-ext drop, so this header is reconstructed
 * from the ROM module and verified by byte-identical code generation:
 *
 *  - hook numbers: ROM .rodata+0x58 holds the three
 *    struct rmnet_module_hook_register_info entries built from this header;
 *    their hooknum fields are 5, 6, 7 (llvm-readelf -x .rodata).
 *  - entry layout: 16 bytes/entry; func pointer relocated at +8
 *    (.rela.rodata has 3 RELA entries, one per entry, addend 0, offset +8).
 *  - register prototype: single call with x0 = &table, w1 = 3
 *    (rom.dis 0xc1c-0xc28).
 *  - rmnet_module_hook_unregister() MUST be a static inline wrapper, because
 *    the vendor .c calls rmnet_module_hook_unregister() while the ROM body
 *    (DATARMNET229327cbd2, rom.dis 0xc6c/0xc70) contains
 *        bl rmnet_module_hook_unregister_no_sync
 *        bl synchronize_rcu
 *    and the ROM's __versions imports both symbols.
 *
 * Only declarations live here; no implementation is provided or faked.
 */
#ifndef _RMNET_MODULE_H_
#define _RMNET_MODULE_H_

#include <linux/types.h>
#include <linux/list.h>
#include <linux/spinlock.h>
#include <linux/netdevice.h>
#include <linux/notifier.h>
#include <linux/rcupdate.h>
#include <linux/hashtable.h>
#include <linux/jhash.h>
#include <linux/slab.h>
#include <linux/moduleparam.h>
#include <net/net_namespace.h>

enum rmnet_module_hook_type {
	RMNET_MODULE_HOOK_PERF_TETHER_INGRESS = 5,
	RMNET_MODULE_HOOK_PERF_TETHER_EGRESS = 6,
	RMNET_MODULE_HOOK_PERF_TETHER_CMD = 7,
};

struct rmnet_module_hook_register_info {
	int hooknum;
	void *func;
};

int rmnet_module_hook_register(const struct rmnet_module_hook_register_info *info,
			       u32 num_hooks);
void rmnet_module_hook_unregister_no_sync(const struct rmnet_module_hook_register_info *info,
					  u32 num_hooks);

static inline void
rmnet_module_hook_unregister(const struct rmnet_module_hook_register_info *info,
			     u32 num_hooks)
{
	rmnet_module_hook_unregister_no_sync(info, num_hooks);
	synchronize_rcu();
}

#endif /* _RMNET_MODULE_H_ */
