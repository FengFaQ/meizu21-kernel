// SPDX-License-Identifier: GPL-2.0
/*
 * mz_watermark_opt - Meizu memory low/high watermark ratio tuner.
 *
 * Reconstructed from the vendor mz_watermark_opt.ko (ROM image, vendor_dlkm).
 * The module exposes /proc/mz_watermark_opt/low_high_watermark_ratio (0666)
 * which reads and writes an integer in [1, 10] that is injected into the mm
 * watermark calculation through the android_vh_tune_watermark_ratio vendor
 * hook.  After a successful write the module also calls the kernel-internal
 * setup_per_zone_wmarks() by address, resolved at load time through
 * mzprobe_lookup_function() (it is not exported to modules).
 *
 * Every line below is backed by the ROM disassembly; see
 * 07-verify/REBUILD-mz_watermark_opt.md for the address-by-address evidence.
 */

#include <linux/errno.h>
#include <linux/fs.h>
#include <linux/kernel.h>
#include <linux/minmax.h>
#include <linux/module.h>
#include <linux/proc_fs.h>
#include <linux/string.h>
#include <linux/types.h>
#include <linux/uaccess.h>

#include <trace/hooks/mm.h>

/*
 * The vendor image uses three different spellings for the same proc entry:
 *   - proc_mkdir() / remove_proc_entry() on the directory use the full module
 *     name "mz_watermark_opt"           (.rodata.str1.1 + 0x2b)
 *   - proc_create() and the write-failure cleanup use the long node name
 *     "low_high_watermark_ratio"        (.rodata.str1.1 + 0x12)
 *   - module exit removes "low_high_wm_ratio" (.rodata.str1.1 + 0x00), i.e. a
 *     name that was never created.  That is the ROM's real behaviour (a stale
 *     name left over from an earlier revision); it is reproduced as-is rather
 *     than "fixed", so the instruction stream stays identical.
 */
#define MZ_WM_PROC_DIR		"mz_watermark_opt"
#define MZ_WM_PROC_NODE		"low_high_watermark_ratio"
#define MZ_WM_PROC_NODE_OLD	"low_high_wm_ratio"

#define MZ_WM_RATIO_DEFAULT	3
#define MZ_WM_RATIO_MIN		1
#define MZ_WM_RATIO_MAX		10

/* 19 bytes of payload plus the terminator written at kb[len]. */
#define MZ_WM_KBUF_SIZE		20
#define MZ_WM_READ_BUF_SIZE	30

/* Provided by mzprobe.ko (vendor export CRC 0x7b24a04a). */
extern unsigned long mzprobe_lookup_function(const char *name);

/*
 * .bss layout in the ROM: d_mz_watermark + 0x00, g_setup_per_zone_wmarks + 0x08,
 * proc_node + 0x10.  Only d_mz_watermark is GLOBAL in the ROM symbol table
 * ("D" convention used by the rest of the Meizu modules); the other two are
 * local, which is why their sub-.text relocations use .bss + addend instead of
 * a symbol name.
 */
struct proc_dir_entry *d_mz_watermark;

/*
 * setup_per_zone_wmarks() is not exported.  The address comes from
 * mzprobe_lookup_function() and is called through a plain void(void) pointer;
 * the ROM's kCFI type hash at the indirect call is 0xa540670c, which is the
 * hash of "void (void)" (the same hash the module uses for cleanup_module).
 */
static void (*g_setup_per_zone_wmarks)(void);

static struct proc_dir_entry *proc_node;

/* .data+0x0 == 3 in the ROM. */
static int low_high_watermark_ratio = MZ_WM_RATIO_DEFAULT;

/*
 * Function definition order in this file is NOT the ROM's .text order.
 *
 * clang 17 with -fsanitize=kcfi splits every function into a type-id word
 * (`$d.N`) plus the body (`$x.N`) and re-inserts the split function at the head
 * of the module list, so the emitted .text block order is the source order
 * rotated right by one (verified with six permutations of a 3-function test
 * case: [A,B,C] always comes out [C,A,B]).
 *
 * The ROM's .text order is read, write, set_low_high_watermark_ratio, so the
 * three static handlers are defined here as write, set, read -- the rotation
 * then yields the ROM layout byte for byte.
 */
static ssize_t proc_low_high_watermark_ratio_write(struct file *file,
						   const char __user *buf,
						   size_t count, loff_t *ppos)
{
	int value = 0;
	char kb[MZ_WM_KBUF_SIZE] = {0};
	int ret;
	ssize_t len = min(count, sizeof(kb) - 1);

	/* ROM .text+0x0bc: len = min(count, 19); copy_from_user(kb, buf, len). */
	if (copy_from_user(kb, buf, len)) {
		len = -EFAULT;
		goto out;
	}
	kb[len] = '\0';

	ret = kstrtoint(strim(kb), 10, &value);
	if (ret) {
		len = ret;
		goto out;
	}

	/* Accept only 1..10; anything else is -EINVAL. */
	if (value < MZ_WM_RATIO_MIN || value > MZ_WM_RATIO_MAX) {
		len = -EINVAL;
		goto out;
	}

	low_high_watermark_ratio = value;

	if (g_setup_per_zone_wmarks)
		g_setup_per_zone_wmarks();

out:
	return len;
}

/*
 * Tracepoint probe for the android_vh_tune_watermark_ratio vendor hook
 * (TP_PROTO(unsigned int *watermark_ratio)).  Registered probes get the
 * tracepoint data cookie as their first argument.
 */
static void set_low_high_watermark_ratio(void *data, unsigned int *ratio)
{
	*ratio = low_high_watermark_ratio;

	pr_info("mz_mm_wm_opt: low_high_watermark_ratio = %d\n",
		low_high_watermark_ratio);
}

static ssize_t proc_low_high_watermark_ratio_read(struct file *file,
						  char __user *buf,
						  size_t count, loff_t *ppos)
{
	char kb[MZ_WM_READ_BUF_SIZE] = {0};
	int len;

	/* ROM .text+0x04: snprintf(kb, 0x1e, "low_high_watermark_ratio: %d\n"). */
	len = snprintf(kb, MZ_WM_READ_BUF_SIZE,
		       "low_high_watermark_ratio: %d\n",
		       low_high_watermark_ratio);

	return simple_read_from_buffer(buf, count, ppos, kb, len);
}

/* ROM .rodata+0x00: 96 bytes, proc_read at +0x10 and proc_write at +0x20. */
static const struct proc_ops proc_low_high_ratio_fops = {
	.proc_read = proc_low_high_watermark_ratio_read,
	.proc_write = proc_low_high_watermark_ratio_write,
};

static int __init mz_wm_opt_init(void)
{
	int ret;

	g_setup_per_zone_wmarks =
		(void (*)(void))mzprobe_lookup_function("setup_per_zone_wmarks");

	pr_info("mz_mm_wm_opt: %s setup_per_zone_wmarks %#lx\n", __func__,
		(unsigned long)g_setup_per_zone_wmarks);

	if (!g_setup_per_zone_wmarks) {
		pr_info("mz_mm_wm_opt: %s fail to get setup_per_zone_wmarks\n",
			__func__);
		return -EINVAL;
	}

	d_mz_watermark = proc_mkdir(MZ_WM_PROC_DIR, NULL);
	if (!d_mz_watermark) {
		/* ROM logs "mz_memory" here although it created mz_watermark_opt. */
		pr_err("mz_mm_wm_opt: failed to create proc dir mz_memory\n");
		return -ENOENT;
	}

	proc_node = proc_create(MZ_WM_PROC_NODE, 0666, d_mz_watermark,
				&proc_low_high_ratio_fops);
	if (!proc_node) {
		pr_err("mz_mm_wm_opt: failed to create proc node low_high_ratio\n");
		goto err_dir;
	}

	ret = register_trace_android_vh_tune_watermark_ratio(
			set_low_high_watermark_ratio, NULL);
	if (ret) {
		pr_err("mz_mm_wm_opt: register_trace_android_vh_tune_low_high_wmratio failed! ret=%d\n",
		       ret);
		remove_proc_entry(MZ_WM_PROC_NODE, d_mz_watermark);
		goto err_dir;
	}

	return 0;

err_dir:
	remove_proc_entry(MZ_WM_PROC_DIR, NULL);
	return -ENOENT;
}

static void __exit mz_wm_opt_exit(void)
{
	unregister_trace_android_vh_tune_watermark_ratio(
			set_low_high_watermark_ratio, NULL);

	remove_proc_entry(MZ_WM_PROC_NODE_OLD, d_mz_watermark);
	remove_proc_entry(MZ_WM_PROC_DIR, NULL);

	pr_info("mz_mm_wm_opt: %s succeed!\n", __func__);
}

module_init(mz_wm_opt_init);
module_exit(mz_wm_opt_exit);

MODULE_LICENSE("GPL v2");
MODULE_DESCRIPTION("Meizu Memory watermark Optimization Driver");
