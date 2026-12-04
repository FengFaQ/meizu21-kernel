/* SPDX-License-Identifier: GPL-2.0 */
/*
 * mz_gesture_ts.h - reconstructed interface of the Meizu touchscreen gesture
 * module.  No BTF, no source: every field offset below is backed by an
 * instruction in the vendor .ko.  See RECOVERY-NOTES.md.
 */
#ifndef _MZ_GESTURE_TS_H
#define _MZ_GESTURE_TS_H

#include <linux/device.h>
#include <linux/input.h>
#include <linux/mutex.h>
#include <linux/types.h>

/*
 * struct mz_gs - the module's single global state block.
 *
 * Layout evidence (all offsets are relative to the .bss symbol mz_gs,
 * st_size = 0x48):
 *   +0x00 u32  gesture_code   "str w19,[x23]" mz_gesture_report+0x24c;
 *                             read as u32 in mz_sysfs_gesture_data_show+0x2c,
 *                             cleared by "str wzr,[x21]" there.
 *   +0x04 u32  gesture_mask   "str w20,[x22]" control_store+0xc4 and
 *                             "str wzr,[x8]" control_store+0x84 (u32 store);
 *                             read u32 for the two "mask" log lines.
 *   +0x08 u8   gesture_state  LDRB at mz_gesture_report+0x5c,
 *                             "strb w19,[x21]" set_gesture_statu+0x30,
 *                             "strb w8,[x22,#0x4]" control_store+0xe4.
 *   +0x10     gesture_lock    struct mutex, 48 bytes (offsetof probe program:
 *                             sizeof(struct mutex)=48).  mutex_init target is
 *                             "&(mz_gs.gesture_lock)" and every mutex_* call
 *                             passes mz_gs+0x10.
 *   +0x40     handle          "ldr x9,[x8,#0x38]" with x8=mz_gs+8
 *                             => mz_gs+0x40, 8-byte pointer, kCFI-checked
 *                             against typeid 0xda7f364a == void(unsigned char).
 */
struct mz_gs {
	unsigned int gesture_code;	/* +0x00 */
	unsigned int gesture_mask;	/* +0x04 */
	unsigned char gesture_state;	/* +0x08 */
	struct mutex gesture_lock;	/* +0x10, 0x30 bytes */
	void (*handle)(unsigned char);	/* +0x40 */
};

/*
 * struct mz_gesture_map - element of the 16-entry table at .rodata+0x2c
 * (symbol mz_gs_map, st_size = 0x80 => stride 8 bytes).
 *   code: "mov w8,#n" values are 0x270..0x29a, stored as 32-bit words.
 *   pos : "ldrb w22,[x8,#0x4]" => 1-byte field at +4 (values 1..25).
 */
struct mz_gesture_map {
	unsigned int code;
	unsigned char pos;
};

/* ---- exported symbols (all six live in __ksymtab, i.e. EXPORT_SYMBOL) ---- */
/*
 * Both are declared `int`, not `unsigned int`.  Proof: the module's own
 * `__kcrctab` holds genksyms CRC 0x1b75e0a2 / 0x2505b27e, and a probe compile
 * of `int FOD_switch_enable;` produces exactly those CRCs while
 * `unsigned int` produces 0x9e1af536 / 0x727da5d1.  genksyms hashes the
 * declaration spelling, so this is a hard type fact, not a guess.
 */
extern int FOD_switch_enable;
extern int Gesture_switch_enable;

int mz_gesture_report(struct input_dev *input, unsigned int gesture,
		      unsigned int action);
void mz_gesture_set_gesture_statu(bool state);
bool mz_gesture_get_gesture_statu(void);
void mz_gesture_handle_register(void (*handle)(unsigned char));

/*
 * meizu-sys.ko (not part of the kernel baseline) exports these.  Prototypes
 * are recovered from the *callee* disassembly: register_name reads x0 (device)
 * and x1 (link name) and only dereferences x2 when x1 == NULL, so the caller
 * passes exactly two arguments; remove_name only consumes x0 as the link name.
 */
int meizu_sysfslink_register_name(struct device *dev, const char *name);
int meizu_sysfslink_remove_name(const char *name);

#endif /* _MZ_GESTURE_TS_H */
