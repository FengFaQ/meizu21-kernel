// SPDX-License-Identifier: GPL-2.0
/*
 * mzprobe.c - reconstructed from vendor_ramdisk/mzprobe.ko
 *
 * The ROM module carries .BTF (so FUNC_PROTO is exact) and no init/exit: it is
 * a pure exported-symbol library.  Its two exports resolve a kernel symbol
 * address by registering a temporary kprobe and reading back kp.addr.
 *
 *   mzprobe_lookup_name      unsigned long (const char *name)
 *   mzprobe_lookup_function  unsigned long (const char *name)
 *   mzprobe_kp_pre_handler   int (struct kprobe *, struct pt_regs *)
 *
 * lookup_function first tries "<name>.cfi_jt" (the arm64 CFI jump-table entry
 * emitted for every address-taken function under CONFIG_CFI_CLANG), then falls
 * back to "<name>" itself.  lookup_name goes straight to "<name>".
 *
 * Evidence for every line is in RECOVERY-NOTES.md (instruction addresses from
 * llvm-objdump -dr of the read-only ROM image).
 */

#include <linux/kernel.h>
#include <linux/kprobes.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/types.h>

static int mzprobe_kp_pre_handler(struct kprobe *p, struct pt_regs *regs);

/*
 * Register a kprobe on @symbol, read the resolved address, unregister.
 * register_kprobe() fills kp.addr from kallsyms, so this is a lookup without
 * needing the symbol to be exported.
 *
 * __always_inline: the ROM has exactly three FUNC symbols, so this helper was
 * inlined at all three call sites (lookup_name and both attempts in
 * lookup_function).
 */
static __always_inline unsigned long mzprobe_addr_of(const char *symbol)
{
	struct kprobe kp = {
		.symbol_name = symbol,
		.pre_handler = mzprobe_kp_pre_handler,
	};
	unsigned long addr;

	if (register_kprobe(&kp) < 0)
		return 0;

	addr = (unsigned long)kp.addr;
	unregister_kprobe(&kp);
	return addr;
}

unsigned long mzprobe_lookup_name(const char *name)
{
	return mzprobe_addr_of(name);
}
EXPORT_SYMBOL(mzprobe_lookup_name);

/*
 * Built with the same config as the vendor module.  The kprobe pre-handler
 * only needs to let execution continue; returning 0 does that.
 */
static int mzprobe_kp_pre_handler(struct kprobe *p, struct pt_regs *regs)
{
	return 0;
}

unsigned long mzprobe_lookup_function(const char *name)
{
	char buf[64];
	char *p = buf;
	size_t len = strlen(name);
	/* ROM: size = len + 9 (one spare byte beyond suffix + NUL) */
	size_t size = len + sizeof(".cfi_jt") + 1;
	unsigned long addr;

	if (size > sizeof(buf)) {
		p = kmalloc(size, GFP_KERNEL);
		if (!p) {
			pr_err("%s: alloc memory failed.\n", __func__);
			return 0;
		}
	}

	/*
	 * ROM compares the sign-extended int result against the size_t size
	 * (0x148: cmp x22, w0, sxtw / b.ls).  The cast keeps that exact
	 * conversion: a negative return becomes a huge value and is caught.
	 */
	if ((size_t)snprintf(p, size, "%s%s", name, ".cfi_jt") >= size) {
		/*
		 * ROM branch (0x230) goes straight to the canary epilogue and
		 * does not kfree(p).  size is strlen+9, so this path is
		 * unreachable in practice; kept to match the image.
		 */
		pr_err("%s: snprintf failed.\n", __func__);
		return 0;
	}
	p[size - 1] = '\0';

	addr = mzprobe_addr_of(p);
	if (!addr)
		addr = mzprobe_addr_of(name);

	if (p != buf)
		kfree(p);

	return addr;
}
EXPORT_SYMBOL(mzprobe_lookup_function);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("chenyuwen1@meizu.com");
