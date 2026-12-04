// SPDX-License-Identifier: GPL-2.0
/*
 * mz_gesture_ts.c - reconstructed from vendor_dlkm/mz_gesture_ts.ko
 *
 * The ROM has no .BTF and no public source.  Prototypes were recovered from the
 * kCFI type-id word clang emits immediately before every function (the `$d.N`
 * symbols), which is the only structural metadata the image carries:
 *
 *   mz_gesture_report              0xc4884d0e  int(struct input_dev*, uint, uint)
 *   mz_gesture_set_gesture_statu   0x3b6d08a4  void(bool)
 *   mz_gesture_get_gesture_statu   0x7f318e9b  bool(void)
 *   mz_gesture_handle_register     0x539c88df  void(void (*)(unsigned char))
 *   mz_gesture_probe               0x63df1691  int(struct platform_device*)
 *   mz_gesture_remove              0x63df1691  int(struct platform_device*)
 *   mz_sysfs_gesture_control_show  0xdf43c25c  ssize_t(dev, attr, char*)
 *   mz_sysfs_gesture_control_store 0x95a8ba07  ssize_t(dev, attr, const char*, size_t)
 *   mz_sysfs_gesture_data_show     0xdf43c25c  ssize_t(dev, attr, char*)
 *   mz_sysfs_gesture_data_store    0x95a8ba07  ssize_t(dev, attr, const char*, size_t)
 *   init_module                    0x36b1c5a6  int(void)
 *   cleanup_module                 0xa540670c  void(void)
 *
 * The hashes were resolved by compiling candidate prototypes against the same
 * kernel and reading their type-id words (see RECOVERY-NOTES.md).
 *
 * Line numbers: the vendor passes __LINE__ to printk, so the ROM's message
 * strings carry literal integers (68, 116, 133, ...).  Those constants are
 * reproduced through MZ_LINE() instead of __LINE__, because reproducing the
 * original file's line numbering is not possible (and has no effect on code).
 */

#include <linux/module.h>
#include <linux/device.h>
#include <linux/input.h>
#include <linux/mutex.h>
#include <linux/platform_device.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/types.h>

#include "mz_gesture_ts.h"

/* printk("%s:%d", __func__, LINE) with the vendor's original line number. */
#define MZ_LINE(n) __func__, (n)

/*
 * .bss, in declaration order (matches the ROM's symbol addresses):
 *   +0x00 FOD_switch_enable       4 bytes  GLOBAL, exported
 *   +0x04 Gesture_switch_enable   4 bytes  GLOBAL, exported
 *   +0x08 mz_gs                   0x48 bytes GLOBAL
 *   +0x50 mz_gesture_probe.__key  1 byte   (lockdep key, from mutex_init)
 */
/*
 * Declared `int`, not `unsigned int`: see mz_gesture_ts.h and RECOVERY-NOTES
 * §"export CRCs".  genksyms hashes the declaration text, so `int` is the only
 * spelling that reproduces the ROM's __kcrctab entry (0x1b75e0a2).
 */
int FOD_switch_enable;
EXPORT_SYMBOL(FOD_switch_enable);

int Gesture_switch_enable;
EXPORT_SYMBOL(Gesture_switch_enable);

struct mz_gs mz_gs;

/*
 * mz_gs_map - 16 entries x 8 bytes at .rodata+0x2c (symbol st_size = 0x80).
 * The pairs at .rodata+0x2c are (code, pos) with pos at +0x4, matching the
 * "ldrb w22,[x8,#0x4]" at mz_gesture_report+0x170.
 *
 * Entry 6 has pos 25 rather than 7 (.rodata+0x5e = 0x19).  It looks like a
 * vendor data bug; the code consumes it unchanged, so it is preserved.
 */
static const struct mz_gesture_map mz_gs_map[] = {
	{ 0x280,  1 },
	{ 0x281,  2 },
	{ 0x282,  3 },
	{ 0x283,  4 },
	{ 0x270,  5 },
	{ 0x271,  6 },
	{ 0x272, 25 },
	{ 0x290,  8 },
	{ 0x291,  9 },
	{ 0x292, 10 },
	{ 0x293, 11 },
	{ 0x294, 12 },
	{ 0x295, 13 },
	{ 0x296, 14 },
	{ 0x29a, 15 },
	{ 0x000,  0 },
};

/*
 * The enable test reads an 8-byte word at &mz_gs.gesture_mask (an unsigned int
 * at +0x04): the vendor aliases the 4-byte field as unsigned long[] and only
 * ever indexes word 0 (pos <= 25).  The ROM shows this plainly:
 *   188: sub  x8, x22, #0x1            ; pos-1
 *   190: lsr  x9, x8, #6               ; word index
 *   198: lsl  x8, x11, x8              ; 1UL << (pos-1)
 *   19c: ldr  x10, [x23, x9, lsl #3]   ; x23 = mz_gs+4
 * See RECOVERY-NOTES.md §"UBSAN" for why this reproduces byte-exactly only
 * with UBSAN off (the vendor built every module without UBSAN).
 */
#define MZ_GESTURE_ENABLED(p)					       \
	(((unsigned long *)&mz_gs.gesture_mask)[((p) - 1) >> 6] &      \
	 (1UL << ((p) - 1)))


static int mz_get_gesture_pos(unsigned int gesture);

/*
 * mz_get_gesture_pos - no symbol of its own: fully inlined into
 * mz_gesture_report.  Returns the mz_gs_map index, or -1 for an unknown key.
 *
 * Lowered to the 43-entry byte table at .rodata+0x00 (cmp w9,#0x2a at 0x88
 * bounds the range to 0x270..0x29a; .rodata+0x2b is one byte of alignment
 * padding before mz_gs_map at +0x2c):
 *   target = 0xac + table[key - 0x270] * 4      (adr x11,#0x10 at 0x9c)
 * Decoding the table byte by byte yields exactly the case set below, and the
 * case values agree one-for-one with mz_gs_map[].code in table order.
 * Every unlisted key in 0x273..0x27f and 0x284..0x28f and 0x297..0x299 has
 * table byte 6, which resolves to 0xc4 — the error branch.
 *
 * Note that index 16 (key 0x280) resolves to 0x14c, which is the shared tail
 * *after* the `mov w8,#0xe` at 0x148, so it returns the x8=0 set at 0x98.  The
 * compiler made 0x29a return 14 via an explicit `mov w8,#0xe` at 0x148 and let
 * 0x280 fall into the store tail with x8 still zero.
 *
 * The name is the vendor's own (it appears as __func__ at
 * .rodata.str1.1+0x253) even though the value is an index, not a position.
 */
static int mz_get_gesture_pos(unsigned int gesture)
{
	switch (gesture) {
	case 0x280:
		return 0;
	case 0x281:
		return 1;
	case 0x282:
		return 2;
	case 0x283:
		return 3;
	case 0x270:
		return 4;
	case 0x271:
		return 5;
	case 0x272:
		return 6;
	case 0x290:
		return 7;
	case 0x291:
		return 8;
	case 0x292:
		return 9;
	case 0x293:
		return 10;
	case 0x294:
		return 11;
	case 0x295:
		return 12;
	case 0x296:
		return 13;
	case 0x29a:
		return 14;
	default:
		/* .text+0xc4, line 116 */
		printk(KERN_ERR "[MZ_GESTURE-ERR][%s:%d] Unknown gesture %02x, ignore\n",
		       MZ_LINE(116), gesture);
		return -1;
	}
}

/*
 * mz_gesture_report - .text:0x4, size 0x2e8 (186 instructions).
 *
 * Takes the lock with mutex_trylock (0x30) and bails out with 0 on contention
 * (0x34: cbnz w0), so a busy lock drops the event instead of blocking.
 * Returns 1 only from the action==2 path that emitted the press/release pair.
 */
int mz_gesture_report(struct input_dev *input, unsigned int gesture,
		      unsigned int action)
{
	unsigned long pos, off, en;
	int idx;

	if (!mutex_trylock(&mz_gs.gesture_lock))
		return 0;

	if (!mz_gs.gesture_state) {
		/* .text+0x64, line 133 */
		printk(KERN_ERR "[MZ_GESTURE-INF][%s:%d] all gestures have disabled, ignore this gesture 0x%x.\n",
		       MZ_LINE(133), gesture);
		goto ignore;
	}

	idx = mz_get_gesture_pos(gesture);
	if (idx < 0) {
		/* .text+0xc4, line 139 */
		printk(KERN_ERR "[MZ_GESTURE-ERR][%s:%d] get gesture = 0x%x pos err\n",
		       MZ_LINE(139), gesture);
		goto ignore;
	}

	pos = mz_gs_map[idx].pos;
	off = pos - 1;

	/* .text+0x160, line 143 */
	printk(KERN_ERR "[MZ_GESTURE-INF][%s:%d] gesture 0x%x, mask %x, pos %d\n",
	       MZ_LINE(143), gesture, mz_gs.gesture_mask, pos);
	en = (((unsigned long *)&mz_gs.gesture_mask)[off >> 6] & (1UL << off)) != 0;

	if (action == 2 && en) {
		mz_gs.gesture_code = gesture;

		input_event(input, EV_KEY, gesture, 1);
		input_event(input, EV_SYN, SYN_REPORT, 0);
		input_event(input, EV_KEY, gesture, 0);
		input_event(input, EV_SYN, SYN_REPORT, 0);

		/* .text+0x298, line 150 */
		printk(KERN_ERR "[MZ_GESTURE-INF][%s:%d] Report gesture 0x%x [mask:0x%08x, pos:%d]\n",
		       MZ_LINE(150), gesture, mz_gs.gesture_mask, pos);

		mutex_unlock(&mz_gs.gesture_lock);
		return 1;
	}

	if (action == 1 && (((unsigned long *)&mz_gs.gesture_mask)[off >> 6] &
			   (1UL << off))) {
		mz_gs.gesture_code = gesture;

		input_event(input, EV_KEY, gesture, 1);
		input_event(input, EV_SYN, SYN_REPORT, 0);
		goto ignore;
	}

	if (action == 0 && (((unsigned long *)&mz_gs.gesture_mask)[off >> 6] &
			   (1UL << off))) {
		mz_gs.gesture_code = gesture;

		input_event(input, EV_KEY, gesture, 0);
		input_event(input, EV_SYN, SYN_REPORT, 0);
		goto ignore;
	}

	/* .text+0x2c0, line 163 */
	printk(KERN_ERR "[MZ_GESTURE-ERR][%s:%d] Ignore gesture 0x%x [mask:0x%08x]\n",
	       MZ_LINE(163), gesture, mz_gs.gesture_mask);
	mz_gs.gesture_code = 0;

ignore:
	mutex_unlock(&mz_gs.gesture_lock);
	return 0;
}
EXPORT_SYMBOL(mz_gesture_report);

/*
 * mz_gesture_set_gesture_statu - .text:0x2f0, size 0x4c.
 *   304: adrp mz_gs+8 ; 30c: add x20,x21,#0x8  => &gesture_lock
 *   320: strb w19,[x21]                       => gesture_state (byte store)
 */
void mz_gesture_set_gesture_statu(bool state)
{
	mutex_lock(&mz_gs.gesture_lock);
	mz_gs.gesture_state = state;
	mutex_unlock(&mz_gs.gesture_lock);
}
EXPORT_SYMBOL(mz_gesture_set_gesture_statu);

/*
 * mz_gesture_get_gesture_statu - .text:0x340, size 0x14.
 *   344: ldrb ; 348: cmp #0 ; 34c: cset w0,ne
 * cmp/cset rather than `and w0,w8,#1` proves the field is a byte-wide integer
 * converted to bool on read, not a C _Bool.
 */
bool mz_gesture_get_gesture_statu(void)
{
	return mz_gs.gesture_state != 0;
}
EXPORT_SYMBOL(mz_gesture_get_gesture_statu);

/*
 * mz_gesture_handle_register - .text:0x358, size 0x40.
 *   368: adrp mz_gs+0x10 ; 380: str x19,[x20,#0x30]  => mz_gs+0x40
 */
void mz_gesture_handle_register(void (*handle)(unsigned char))
{
	mutex_lock(&mz_gs.gesture_lock);
	mz_gs.handle = handle;
	mutex_unlock(&mz_gs.gesture_lock);
}
EXPORT_SYMBOL(mz_gesture_handle_register);

/*
 * Forward declarations for the sysfs callbacks: the attribute array below
 * needs them, and they need the .data attribute array only through __ATTR.
 */
static ssize_t mz_sysfs_gesture_control_show(struct device *, struct device_attribute *, char *);
static ssize_t mz_sysfs_gesture_control_store(struct device *, struct device_attribute *, const char *, size_t);
static ssize_t mz_sysfs_gesture_data_show(struct device *, struct device_attribute *, char *);
static ssize_t mz_sysfs_gesture_data_store(struct device *, struct device_attribute *, const char *, size_t);
static int mz_gesture_probe(struct platform_device *pdev);
static int mz_gesture_remove(struct platform_device *pdev);

/*
 * gesture_device_attrs - .data:0x4e8, 64 bytes (2 x 32).  Relocations:
 *   +0x00 name  -> .rodata.str1.1+0x000 ("gesture_control")
 *   +0x08 mode  =  0x1a4 (0644)
 *   +0x10 show  -> .text+0x4f4   +0x18 store -> .text+0x55c
 *   +0x20 name  -> .rodata.str1.1+0x057 ("gesture_data")
 *   +0x28 mode  =  0x1a4
 *   +0x30 show  -> .text+0x6c4   +0x38 store -> .text+0x730
 */
static struct device_attribute gesture_device_attrs[] = {
	__ATTR(gesture_control, 0644, mz_sysfs_gesture_control_show,
	       mz_sysfs_gesture_control_store),
	__ATTR(gesture_data, 0644, mz_sysfs_gesture_data_show,
	       mz_sysfs_gesture_data_store),
};

/*
 * mz_gesture_device - .data:0x0, 1008 bytes = sizeof(struct platform_device).
 *   +0x00 name -> .rodata.str1.1+0x435 ("mx-gs")
 *   +0x08 id   =  0xffffffff (PLATFORM_DEVID_NONE)
 */
static struct platform_device mz_gesture_device = {
	.name = "mx-gs",
	.id = -1,
};

/*
 * mz_gesture_probe - .text:0x39c, size 0x128 (74 instructions).
 *
 *   3e8/3ec  __mutex_init(mz_gs+0x10, "&(mz_gs.gesture_lock)", &__key)
 *            The literal name string proves the source spelled it
 *            mutex_init(&(mz_gs.gesture_lock)) with the inner parens.
 *   3f8      x20 = pdev + 0x10 => &pdev->dev (offsetof == 16, probe program)
 *   408/40c/410  handle = NULL, gesture_code = 0, gesture_state = 0
 *   414/428  device_create_file(&pdev->dev, &attrs[0]) / &attrs[1]
 *   440      meizu_sysfslink_register_name(&pdev->dev, "tp")
 *   4a0/4ac  mutex_unlock ; return the device_create_file error code
 */
static int mz_gesture_probe(struct platform_device *pdev)
{
	int ret;

	/* .text+0x3b4, line 307 */
	printk(KERN_ERR "[MZ_GESTURE-INF][%s:%d] start mz_gesture probe!\n",
	       MZ_LINE(307));

	mutex_init(&(mz_gs.gesture_lock));

	mutex_lock(&mz_gs.gesture_lock);

	mz_gs.handle = NULL;
	mz_gs.gesture_code = 0;
	mz_gs.gesture_state = 0;

	ret = device_create_file(&pdev->dev, &gesture_device_attrs[0]);
	if (ret) {
		/* .text+0x460, no line number in the format */
		printk(KERN_WARNING "gesture i= %d Create file failed %d\n",
		       0, ret);
		goto out;
	}

	ret = device_create_file(&pdev->dev, &gesture_device_attrs[1]);
	if (ret) {
		/* .text+0x47c, then rolls back attribute 0 at 0x49c */
		printk(KERN_WARNING "gesture i= %d Create file failed %d\n",
		       1, ret);
		device_remove_file(&pdev->dev, &gesture_device_attrs[0]);
		goto out;
	}

	/* .text+0x434..0x440, link name "tp" (.rodata.str1.1+0x12c) */
	meizu_sysfslink_register_name(&pdev->dev, "tp");

	/* .text+0x444, line 326 */
	printk(KERN_ERR "[MZ_GESTURE-INF][%s:%d] mz_gesture probe success\n",
	       MZ_LINE(326));

out:
	mutex_unlock(&mz_gs.gesture_lock);
	return ret;
}

/*
 * mz_gesture_remove - .text:0x4c8, size 0x28.
 *   4d4: adrp .rodata.str1.1+0x12c ("tp") ; bl meizu_sysfslink_remove_name
 * It does not remove "gesture_control"/"gesture_data" and does not unregister
 * the platform device.  Reproduced as-is.
 */
static int mz_gesture_remove(struct platform_device *pdev)
{
	meizu_sysfslink_remove_name("tp");
	return 0;
}

/*
 * mz_sysfs_gesture_control_store - .text:0x55c, size 0x164 (89 instructions).
 *
 *   584: ldr w20,[x20]        ; value = *(u32 *)buf, no count/length check
 *   59c: value & 0x1000000    -> FOD_switch_enable
 *   5a0: value & 0x11f        -> Gesture_switch_enable
 *   5a4: value >> 31          -> printed as gesture_button
 *   5b4: tbnz bit31           ; master enable
 *   690/698/69c: kCFI-checked indirect call mz_gs.handle(mz_gs.gesture_state)
 * Returns `count` unchanged (0x660: sxtw x0,w19).
 */
static ssize_t mz_sysfs_gesture_control_store(struct device *dev,
					      struct device_attribute *attr,
					      const char *buf, size_t count)
{
	unsigned int value;

	mutex_lock(&mz_gs.gesture_lock);

	value = *(const unsigned int *)buf;

	FOD_switch_enable = value & 0x1000000;
	Gesture_switch_enable = value & 0x11f;

	/* .text+0x594: no __func__/line in this format */
	printk(KERN_ERR "gesture_button = %02x ,FOD_switch_enable = %x ,Gesture_switch_enable = %x\n",
	       value >> 31, FOD_switch_enable, Gesture_switch_enable);

	if (value & 0x80000000) {
		/* .text+0x5e4, lines 277 / 279 / 281 */
		printk(KERN_ERR "[MZ_GESTURE-INF][%s:%d] mz_gs.gesture_mask1 = 0x%x\n",
		       MZ_LINE(277), mz_gs.gesture_mask);
		mz_gs.gesture_mask = value;
		printk(KERN_ERR "[MZ_GESTURE-INF][%s:%d] mz_gs.gesture_mask2 = 0x%x\n",
		       MZ_LINE(279), mz_gs.gesture_mask);
		mz_gs.gesture_state = 1;
		printk(KERN_ERR "[MZ_GESTURE-INF][%s:%d] mz_gs.gesture_state  = %d\n",
		       MZ_LINE(281), mz_gs.gesture_state);
	} else {
		/* .text+0x5b8, line 285 */
		mz_gs.gesture_mask = 0;
		mz_gs.gesture_state = 0;
		printk(KERN_ERR "[MZ_GESTURE-INF][%s:%d] mz_gs.gesture_state  = %d\n",
		       MZ_LINE(285), mz_gs.gesture_state);
	}

	/* .text+0x648..0x6bc, line 289 */
	if (mz_gs.handle) {
		printk(KERN_ERR "[MZ_GESTURE-INF][%s:%d] mz_gs.handle != NULL\n",
		       MZ_LINE(289));
		mz_gs.handle(mz_gs.gesture_state);
	}

	mutex_unlock(&mz_gs.gesture_lock);
	return count;
}

/*
 * mz_sysfs_gesture_data_show - .text:0x6c4, size 0x68.
 *   6f0: ldr w2,[x21] (mz_gs+0) ; sprintf(buf, "%u\n", code)
 *   70c: str wzr,[x21]          -- reading the pending code clears it.
 */
static ssize_t mz_sysfs_gesture_data_show(struct device *dev,
					  struct device_attribute *attr,
					  char *buf)
{
	ssize_t ret;

	mutex_lock(&mz_gs.gesture_lock);
	ret = sprintf(buf, "%u\n", mz_gs.gesture_code);
	mz_gs.gesture_code = 0;
	mutex_unlock(&mz_gs.gesture_lock);

	return ret;
}

/*
 * mz_sysfs_gesture_data_store - .text:0x730, size 8.
 *   730: mov x0,#-1 ; ret -- writes are rejected with plain -1.
 */
static ssize_t mz_sysfs_gesture_data_store(struct device *dev,
					   struct device_attribute *attr,
					   const char *buf, size_t count)
{
	return -1;
}

/*
 * mz_gesture_driver - .data:0x3f0, 248 bytes.  Relocations:
 *   +0x00 probe        -> .text+0x39c
 *   +0x08 remove       -> .text+0x4c8  (the legacy int-returning member)
 *   +0x30 driver.name  -> .rodata.str1.1+0x435 ("mx-gs")
 *   +0x40 driver.owner -> __this_module
 */
static struct platform_driver mz_gesture_driver = {
	.probe = mz_gesture_probe,
	.remove = mz_gesture_remove,
	.driver = {
		.name = "mx-gs",
		.owner = THIS_MODULE,
	},
};

/*
 * mz_sysfs_gesture_control_show - .text:0x4f4, size 0x64.
 *   508: adrp mz_gs+4 ; 520: ldr w2,[x21] ; sprintf(buf, "%x\n", mask)
 * The result is sprintf()'s byte count, sign-extended (0x540: sxtw x0,w19).
 */
static ssize_t mz_sysfs_gesture_control_show(struct device *dev,
					     struct device_attribute *attr,
					     char *buf)
{
	ssize_t ret;

	mutex_lock(&mz_gs.gesture_lock);
	ret = sprintf(buf, "%x\n", mz_gs.gesture_mask);
	mutex_unlock(&mz_gs.gesture_lock);

	return ret;
}

/*
 * mz_gesture_init - .init.text:0x4, size 0x78.
 *   10: platform_device_register(&mz_gesture_device)
 *   20..30: __platform_driver_register(&mz_gesture_driver, THIS_MODULE)
 * Both failure paths return -1 (0x74: mov w0,#-0x1); the success path has no
 * `mov w0,wzr`, i.e. it returns the register call's value.
 */
static int __init mz_gesture_init(void)
{
	int ret;

	ret = platform_device_register(&mz_gesture_device);
	if (ret) {
		/* .init.text+0x44, line 367 */
		printk(KERN_ERR "[MZ_GESTURE-ERR][%s:%d] add platform device error\n\n",
		       MZ_LINE(367));
		return -1;
	}

	ret = platform_driver_register(&mz_gesture_driver);
	if (ret) {
		/* .init.text+0x5c, line 372 */
		printk(KERN_ERR "[MZ_GESTURE-ERR][%s:%d] add platform driver error\n\n",
		       MZ_LINE(372));
		return -1;
	}

	return ret;
}

/*
 * cleanup_module - .exit.text:0x4, size 0x24.  Only unregisters the driver;
 * the platform device created in init is deliberately left registered, which
 * is what the ROM does.
 */
static void __exit mz_gesture_exit(void)
{
	platform_driver_unregister(&mz_gesture_driver);
}

module_init(mz_gesture_init);
module_exit(mz_gesture_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("MEIZU BSP Display Team");