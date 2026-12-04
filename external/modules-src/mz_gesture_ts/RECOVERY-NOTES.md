# mz_gesture_ts.ko — recovery notes

Reconstruction of `vendor_dlkm/mz_gesture_ts.ko`, a 25 800-byte arm64 kernel
module.  This is the **PoC class D** sample: **no `.BTF` and no public source**.
Everything below is derived from the ELF image alone.

This file records, for every claim, the instruction or section byte it rests
on, and an explicit list of what could not be recovered.

## Evidence base

| item | value |
|---|---|
| ROM image | `/Volumes/机械/设备树/reverse/modules/vendor_dlkm/vendor_dlkm/lib/modules/mz_gesture_ts.ko` (read-only) |
| working copy | `work_gesture/rom_mz_gesture_ts.ko` |
| ROM SHA256 | `0ee35eae9c00e32c4e7da9898fd28b2a0ee0fba1df585f6afd5ca6bd1e6871b8` |
| identity check | the same SHA256 also appears at `reverse/extracted/vendor_ramdisk_full/lib/modules/`, `reverse/extracted/ramdisks/lib/modules/`, and `45C-INVESTIGATION-ARCHIVE/.../crossrom/vendor_dlkm_a_hyperos/` — one binary, four copies |
| `.BTF` | **absent** (42 sections, none named `.BTF`) |
| `.symtab` | present, 114 entries |
| `__versions` | 960 bytes = 15 × 64 (`struct modversion_info`) |
| `.comment` | `Android (10087095, +pgo, +bolt, +lto, -mlgo, based on r487747c) clang version 17.0.2` |
| disassembly | `07-verify/p2c/disasm/gesture/mz_gesture_ts.dis.raw.txt` (llvm-objdump -d -r) |
| rebuild | `07-verify/p2c/new_mz_gesture_ts.ko` |

## 1. Full symbol inventory (.symtab)

12 FUNC symbols (4 GLOBAL, 8 LOCAL), 19 OBJECT, 14 UND imports, 6 exports.

| symbol | addr | size | bind | where |
|---|---|---|---|---|
| `mz_gesture_report` | `.text:0x004` | 0x2e8 | GLOBAL | exported |
| `mz_gesture_set_gesture_statu` | `.text:0x2f0` | 0x04c | GLOBAL | exported |
| `mz_gesture_get_gesture_statu` | `.text:0x340` | 0x014 | GLOBAL | exported |
| `mz_gesture_handle_register` | `.text:0x358` | 0x040 | GLOBAL | exported |
| `mz_gesture_probe` | `.text:0x39c` | 0x128 | LOCAL | — |
| `mz_gesture_remove` | `.text:0x4c8` | 0x028 | LOCAL | — |
| `mz_sysfs_gesture_control_show` | `.text:0x4f4` | 0x064 | LOCAL | — |
| `mz_sysfs_gesture_control_store` | `.text:0x55c` | 0x164 | LOCAL | — |
| `mz_sysfs_gesture_data_show` | `.text:0x6c4` | 0x068 | LOCAL | — |
| `mz_sysfs_gesture_data_store` | `.text:0x730` | 0x008 | LOCAL | — |
| `init_module` | `.init.text:0x004` | 0x078 | GLOBAL | — |
| `cleanup_module` | `.exit.text:0x004` | 0x024 | GLOBAL | — |

Objects that matter:

| symbol | addr | size | bind | meaning |
|---|---|---|---|---|
| `mz_gs` | `.bss:0x08` | 0x48 | GLOBAL | the whole module state |
| `FOD_switch_enable` | `.bss:0x00` | 4 | GLOBAL | exported u32 |
| `Gesture_switch_enable` | `.bss:0x04` | 4 | GLOBAL | exported u32 |
| `mz_gesture_probe.__key` | `.bss:0x50` | 1 | LOCAL | lockdep key, mutex_init internals |
| `mz_gesture_device` | `.data:0x000` | 0x3f0 | GLOBAL | `struct platform_device` |
| `mz_gesture_driver` | `.data:0x3f0` | 0x0f8 | GLOBAL | `struct platform_driver` |
| `gesture_device_attrs` | `.data:0x4e8` | 0x40 | LOCAL | 2 × `device_attribute` |
| `mz_gs_map` | `.rodata:0x2c` | 0x80 | LOCAL | 16 × 8-byte gesture map |

The `$d.N` NOTYPE symbols (33 of them) are the kCFI type-id words that clang
emits one word before each function. They are **not** functions and are
excluded from every function-set statistic below.

## 2. Import inventory — `__versions` (15 entries)

Format is `struct modversion_info { u64 crc; char name[56]; }`, 64 bytes,
entries at `__versions+0, +64, ...`. Decoded from the hexdump:

| # | offset | crc (u64 as stored) | symbol |
|---|---|---|---|
| 0 | 0x000 | 0x00000000203392c6 | `mutex_trylock` |
| 1 | 0x040 | 0x0000000092997ed8 | `_printk` |
| 2 | 0x080 | 0x000000004d18d895 | `input_event` |
| 3 | 0x0c0 | 0x00000000ed55cabd | `mutex_unlock` |
| 4 | 0x100 | 0x00000000d5977bfb | `mutex_lock` |
| 5 | 0x140 | 0x00000000a571f6b0 | `__mutex_init` |
| 6 | 0x180 | 0x00000000e25f59ab | `device_create_file` |
| 7 | 0x1c0 | 0x000000008ba3219e | `meizu_sysfslink_register_name` |
| 8 | 0x200 | 0x0000000017678b2a | `device_remove_file` |
| 9 | 0x240 | 0x00000000a856f5d0 | `meizu_sysfslink_remove_name` |
| 10 | 0x280 | 0x00000000cd3900b0 | `platform_device_register` |
| 11 | 0x2c0 | 0x00000000894c433a | `__platform_driver_register` |
| 12 | 0x300 | 0x00000000e1b15563 | `platform_driver_unregister` |
| 13 | 0x340 | 0x000000003c3ff9fd | `sprintf` |
| 14 | 0x380 | 0x00000000ea759d7f | `module_layout` |

### CRC verification against the ROM kernel

`/work/mz-6125/vmlinux.symvers` (6 464 exports, built from the Meizu 6.1.25
baseline) was used as the truth source.  Result — **13 of 15 verified**:

| symbol | ROM CRC | baseline CRC | verdict |
|---|---|---|---|
| `mutex_trylock` | 0x203392c6 | 0x203392c6 | MATCH |
| `_printk` | 0x92997ed8 | 0x92997ed8 | MATCH |
| `input_event` | 0x4d18d895 | 0x4d18d895 | MATCH |
| `mutex_unlock` | 0xed55cabd | 0xed55cabd | MATCH |
| `mutex_lock` | 0xd5977bfb | 0xd5977bfb | MATCH |
| `__mutex_init` | 0xa571f6b0 | 0xa571f6b0 | MATCH |
| `device_create_file` | 0xe25f59ab | 0xe25f59ab | MATCH |
| `device_remove_file` | 0x17678b2a | 0x17678b2a | MATCH |
| `platform_device_register` | 0xcd3900b0 | 0xcd3900b0 | MATCH |
| `__platform_driver_register` | 0x894c433a | 0x894c433a | MATCH |
| `platform_driver_unregister` | 0xe1b15563 | 0xe1b15563 | MATCH |
| `sprintf` | 0x3c3ff9fd | 0x3c3ff9fd | MATCH |
| `module_layout` | 0xea759d7f | 0xea759d7f | MATCH |
| `meizu_sysfslink_register_name` | 0x8ba3219e | not in vmlinux | verified against `meizu-sys.ko`'s own `__kcrctab` — MATCH |
| `meizu_sysfslink_remove_name` | 0xa856f5d0 | not in vmlinux | same — MATCH |

The two `meizu_sysfslink_*` symbols are exported by `meizu-sys.ko`, which lives
in the **vendor ramdisk** (`reverse/extracted/vendor_ramdisk_full/lib/modules/meizu-sys.ko`,
SHA256 differs but it is the same module) and is not part of vmlinux.  Its
`__kcrctab` was decoded positionally against its `__ksymtab_*` symbols and both
CRCs equal the ROM's.  So the honest statement is:

> **15 / 15 import CRCs verified**: 13 against vmlinux.symvers, 2 against the
> exporting module's own `__kcrctab`.  0 mismatches.  0 unverified.

`.modinfo` declares `depends=meizu-sys`, which is consistent.

`p2c_compare_module.py` reports `import_crc = 6` on each side — it only finds
`__crc_*` symbols, which modern `.ko` files use only for the module's *own*
exports.  The 15 imported CRCs live in `__versions` and are therefore invisible
to that tool; this section is the real answer.

### 2.1 Export CRCs (`__kcrctab`) — 4 of 6 reproduced

The 6 symbols this module exports also carry genksyms CRCs in `__kcrctab`.
Unlike `__versions` (which hashes the *imported* prototype), `__kcrctab` hashes
the **declaration text** of the exported symbol, so it is a direct fingerprint of
how the vendor wrote each declaration.  Probing candidate declarations against
the same kernel and comparing the emitted CRC:

| export | ROM CRC | rebuilt | reproduced from |
|---|---|---|---|
| `FOD_switch_enable` | 0x1b75e0a2 | **0x1b75e0a2** | `int FOD_switch_enable;` — **not** `unsigned int` (which gives 0x9e1af536).  Applying `int` took the module from 2/6 to 4/6 matching. |
| `Gesture_switch_enable` | 0x2505b27e | **0x2505b27e** | `int Gesture_switch_enable;` (not `unsigned int` → 0x727da5d1) |
| `mz_gesture_report` | 0x3bec0fd6 | **0x3bec0fd6** | `int(struct input_dev *, unsigned int, unsigned int)` |
| `mz_gesture_handle_register` | 0x1ccef4cb | **0x1ccef4cb** | `void(void (*)(unsigned char))` |
| `mz_gesture_set_gesture_statu` | 0xde3a82ff | 0xd318158b | **UNKNOWN** — no C spelling tried reproduces it |
| `mz_gesture_get_gesture_statu` | 0x1ebe9138 | 0x23fe7609 | **UNKNOWN** — same |

**This is a real, new finding and an honest gap.**  genksyms CRCs are a
1-in-2^32 hash of a normalised declaration string; the fact that 4 of 6 match
*exactly* proves the type-recovery method (kCFI + probe compilation) is sound,
and the fact that 2 do not proves those two declarations contained something the
probe space did not cover.  Candidate spellings tried for the two, all
mismatching: `bool`/`_Bool`/`unsigned char`/`signed char`/`char`/`int`/
`unsigned int`/`u8`/`u32`/`uint8_t`/`long`/`unsigned long`/`enum`/`const bool`/
typedef aliases, as parameter *and* as return type, with several parameter
names.  The kCFI type ids still pin the *ABI* exactly (`void(bool)` 0x3b6d08a4
and `bool(void)` 0x7f318e9b, both resolved from the probe matrix) — so the
compiled ABI is correct even though the CRC fingerprint is not reproduced.

Practical consequence: a module that exports these two symbols cannot be
substituted for the ROM one on a kernel that enforces `__kcrctab` equality for
*exports*.  Linux only enforces CRC matching on *imports* (`__versions`), so at
load time nothing checks `__kcrctab`; but this is stated rather than assumed.

## 3. Prototype recovery without BTF — kCFI type ids

This is the key technique for a no-BTF module.  With `CONFIG_CFI_CLANG=y`,
clang emits a 4-byte type hash immediately before each function; the hash is a
CRC32-derived function of the *type* of the function (return type + parameter
types, not names).  In `.symtab` these words appear as `$d.N` NOTYPE symbols.

Method: compile a matrix of candidate prototypes into a throwaway module with
the same kernel and read each one's `$d.N` word.  This yields a lookup table
from hash → prototype, so the ROM's hash names the ROM's prototype exactly.

Resolved table (12/12 functions):

| function | ROM `$d` hash | recovered prototype | how confirmed |
|---|---|---|---|
| `mz_gesture_report` | 0xc4884d0e | `int(struct input_dev *, unsigned int, unsigned int)` | probe: `int(input_dev*,uint,uint)` → 0xc4884d0e |
| `mz_gesture_set_gesture_statu` | 0x3b6d08a4 | `void(bool)` | probe: `void(bool)` → 0x3b6d08a4 |
| `mz_gesture_get_gesture_statu` | 0x7f318e9b | `bool(void)` | probe: `bool(void)` → 0x7f318e9b |
| `mz_gesture_handle_register` | 0x539c88df | `void(void (*)(unsigned char))` | probe: `void(fn(u8))` → 0x539c88df |
| `mz_gesture_probe` | 0x63df1691 | `int(struct platform_device *)` | probe: `int(platform_device*)` → 0x63df1691 |
| `mz_gesture_remove` | 0x63df1691 | `int(struct platform_device *)` | same hash ⇒ same prototype |
| `mz_sysfs_gesture_control_show` | 0xdf43c25c | `ssize_t(dev, dev_attr, char *)` | probe: `ssize_t(dev,attr,char*)` → 0xdf43c25c |
| `mz_sysfs_gesture_control_store` | 0x95a8ba07 | `ssize_t(dev, dev_attr, const char *, size_t)` | probe: `ssize_t(dev,attr,const char*,size_t)` → 0x95a8ba07 |
| `mz_sysfs_gesture_data_show` | 0xdf43c25c | same as control_show | same hash |
| `mz_sysfs_gesture_data_store` | 0x95a8ba07 | same as control_store | same hash |
| `init_module` | 0x36b1c5a6 | `int(void)` | probe: `int(void)` → 0x36b1c5a6 |
| `cleanup_module` | 0xa540670c | `void(void)` | probe: `void(void)` → 0xa540670c |

Two extra facts fall out of this and are used below:

* `mz_gesture_remove` and `mz_gesture_probe` share a hash, so remove really does
  take a `struct platform_device *` and return `int` — the legacy
  `platform_driver.remove` member, not `remove_new`.
* `mz_gesture_handle_register` takes a *function pointer* whose own signature is
  `void(unsigned char)`.  The ROM calls it indirectly at
  `mz_sysfs_gesture_control_store+0x15c` behind a kCFI check:
  ```
  6a0: ldur w16, [x9, #-0x4]      ; type-id word before the target
  6a4/6a8: movk w17, #0x364a / #0xda7f
  6ac: cmp  w16, w17              ; == 0xda7f364a
  6b4: brk  #0x8229               ; CFI failure
  6b8: blr  x9
  ```
  `0xda7f364a` is exactly the `void(unsigned char)` hash, confirming both the
  stored-pointer type and the single byte argument.

## 4. Type recovery — `struct mz_gs` (0x48 bytes)

`.bss` symbol `mz_gs` has `st_size = 0x48`, and every access below lands inside
it.  Field-by-field, with the instruction that proves each:

| off | size | field | evidence |
|---|---|---|---|
| 0x00 | 4 | `gesture_code` (u32) | `str w19,[x23]` at `mz_gesture_report+0x24c` — 4-byte store; read as u32 by `ldr w2,[x21]` at `mz_sysfs_gesture_data_show+0x2c`; cleared by `str wzr,[x21]` at `+0x48` |
| 0x04 | 4 | `gesture_mask` (u32) | `str w20,[x22]` at `mz_sysfs_gesture_control_store+0xc4`; `str wzr,[x8]` at `+0x84`; read u32 for both `mask` log arguments |
| 0x08 | 1 | `gesture_state` (u8) | `ldrb w8,[x8]` at `mz_gesture_report+0x5c`; `strb w19,[x21]` at `mz_gesture_set_gesture_statu+0x30`; `strb w8,[x22,#0x4]` at `control_store+0xe4` |
| 0x09..0x0f | 7 | padding | next field needs 8-alignment at 0x10 |
| 0x10 | 0x30 | `gesture_lock` (`struct mutex`) | every `mutex_*` call passes `mz_gs+0x10`; `__mutex_init` target is the literal string `"&(mz_gs.gesture_lock)"`; offset program: `sizeof(struct mutex)=48` on this kernel |
| 0x40 | 8 | `handle` (`void (*)(unsigned char)`) | `ldr x9,[x8,#0x38]` with `x8=mz_gs+8` ⇒ `mz_gs+0x40`; `str x19,[x20,#0x30]` with `x20=mz_gs+0x10` ⇒ also `+0x40`; kCFI check against `0xda7f364a` |

`sizeof` check: `0x08 + 0x30 + 8 = 0x48`, exactly `st_size`.  No further field
can exist.

**Note on the field widths.** The state flags are *not* C `_Bool`:

* `mz_gesture_get_gesture_statu` compiles to `ldrb w8,[x8] / cmp w8,#0 /
  cset w0,ne` (5 instructions).  A C `_Bool` field would compile to
  `ldrb w0,[x8] / ret` (3 instructions) because the compiler knows the value is
  already 0 or 1.  The ROM has the extra compare, so the field is a plain byte
  integer converted on read.  Confirmed by build: `bool` gives 3 instructions
  and a 0x0c size, `unsigned char` gives 5 instructions and 0x14 — the ROM has
  0x14.

### `struct mz_gesture_map` — `.rodata+0x2c`, 16 × 8 bytes

Symbol `mz_gs_map`, `st_size = 0x80`.  Access at `mz_gesture_report+0x154`:
`add x8, x9, x8, lsl #3` (stride 8) then `ldrb w22, [x8, #0x4]` — so `.pos` is
a 1-byte field at +4 and `.code` occupies +0..+3.  `.rodata` bytes decode to:

| idx | code | pos |
|---|---|---|
| 0 | 0x280 | 1 |
| 1 | 0x281 | 2 |
| 2 | 0x282 | 3 |
| 3 | 0x283 | 4 |
| 4 | 0x270 | 5 |
| 5 | 0x271 | 6 |
| 6 | 0x272 | **25** |
| 7 | 0x290 | 8 |
| 8 | 0x291 | 9 |
| 9 | 0x292 | 10 |
| 10 | 0x293 | 11 |
| 11 | 0x294 | 12 |
| 12 | 0x295 | 13 |
| 13 | 0x296 | 14 |
| 14 | 0x29a | 15 |
| 15 | 0x000 | 0 |

Entry 6 having pos **25** (`.rodata+0x5e = 0x19`) rather than 7 is reproduced
verbatim — it looks like a vendor data bug, and the code consumes it as-is.
Entry 15 is the all-zero terminator.

### The gesture-enable bitmap test

`mz_gesture_report+0x188` onward:

```
188: sub x8, x22, #0x1            ; pos - 1
18c: mov w11, #0x1
190: lsr x9, x8, #6               ; word index
198: lsl x8, x11, x8              ; 1UL << (pos-1)
19c: ldr x10, [x23, x9, lsl #3]   ; x23 = mz_gs+4
1a4: and x10, x10, x8
```

An 8-byte load indexed by `(pos-1)/64` means the source treats `gesture_mask`
as `unsigned long[]`.  A plain `mask & BIT(pos-1)` would emit `ldr w`.  The
source is reproduced with exactly that aliasing; `pos-1 <= 24` always, so only
word 0 is addressed and the 4-byte field's over-read never decides a test.

## 5. Input subsystem

The module is **not** an input driver.  Evidence:

* No `input_allocate_device`, `input_register_device`, `input_set_capability`,
  `device_add`, or `platform_device_alloc` in the import list or in any `BL`.
* The only input-subsystem import is `input_event` (calls at
  `mz_gesture_report+0x20c, 0x220, 0x258, 0x26c, 0x280, 0x294`).
* Its first argument is `x20`, which is the caller-supplied `x0` — the caller's
  `struct input_dev *`.  The module never allocates one; it is handed in by
  whoever calls the exported `mz_gesture_report()`.

So the model is: some touchscreen driver (e.g. `goodix_ts.ko`, which also
references `meizu_sysfslink_*`) owns the real `input_dev` and calls
`mz_gesture_report(dev, gesture, action)`, which injects `EV_KEY`/`EV_SYN`
events into it.  The module registers a *separate* platform device `"mx-gs"`
purely as the sysfs anchor for its `gesture_control` / `gesture_data`
attributes and for the `"tp"` sysfs link.

The event sequence is fully determined:

* action 2: `EV_KEY gesture 1` → `SYN` → `EV_KEY gesture 0` → `SYN`
* action 1: `EV_KEY gesture 1` → `SYN`
* action 0: `EV_KEY gesture 0` → `SYN`

`EV_KEY=1`, `EV_SYN=0`, `SYN_REPORT=0` — the ROM passes the raw numbers
(`mov w1,#0x1`, `mov w1,wzr`, `mov w2,wzr`, `mov w3,wzr`), which match
`include/uapi/linux/input-event-codes.h` in the baseline.

## 6. Per-function recovery

### `mz_gesture_report` — `.text:0x4`, 0x2e8 (186 instructions)

Structure, in ROM order:

1. Prologue saves x19–x23; x20 = input, w19 = gesture, w21 = action.
2. `mutex_trylock(&mz_gs.gesture_lock)`; on 0 → `return 0` (0x34 `cbnz w0`).
   **`trylock`, not `lock`** — a busy lock discards the event.
3. `if (!gesture_state)` → `printk(…all gestures have disabled…)`, line 133.
4. Inlined `mz_get_gesture_pos(gesture)`; `< 0` → `printk(…pos err…)`, line 139.
5. `pos = mz_gs_map[idx].pos`; `printk(…gesture 0x%x, mask %x, pos %d…)`, line 143.
6. Dispatch on `action` (2 → 1 → 0, matching the ROM's compare order) with the
   enable-bitmap test inside each arm.
7. Fallthrough: `printk(…Ignore gesture…)`, line 163, and `gesture_code = 0`.

Verified return semantics: only the action==2 arm returns 1; everything else
falls to the shared `mov w21,wzr` tail.

### `mz_get_gesture_pos` — inlined, no symbol

`__func__` survives as `"mz_get_gesture_pos"` at `.rodata.str1.1+0x253`, so the
function existed in the source and was inlined.  It lowers to a 43-byte table at
`.rodata+0x00` (`.rodata+0x2b` is one byte of alignment padding before
`mz_gs_map` at +0x2c):

```
cmp w9, #0x2a                 ; range check 0x270..0x29a
adr x11, #0x10                ; table base = 0xac
ldrb w12, [x10, x9]
add x11, x11, x12, lsl #2
br x11
```

Decoding every table byte gives:

| key | block | returns |
|---|---|---|
| 0x270 | 0x0ac | 4 |
| 0x271 | 0x0b4 | 5 |
| 0x272 | 0x0bc | 6 |
| 0x273..0x27f | 0x0c4 | -1 (error) |
| 0x280 | 0x14c | 0 (falls into the store tail with x8 still 0) |
| 0x281 | 0x0f8 | 1 |
| 0x282 | 0x100 | 2 |
| 0x283 | 0x108 | 3 |
| 0x284..0x28f | 0x0c4 | -1 |
| 0x290 | 0x110 | 7 |
| 0x291 | 0x118 | 8 |
| 0x292 | 0x120 | 9 |
| 0x293 | 0x128 | 10 |
| 0x294 | 0x130 | 11 |
| 0x295 | 0x138 | 12 |
| 0x296 | 0x140 | 13 |
| 0x297..0x299 | 0x0c4 | -1 |
| 0x29a | 0x148 | 14 |

The case set agrees one-for-one with `mz_gs_map[].code` in table order.

### `mz_gesture_probe` — `.text:0x39c`, 0x128 (74 instructions)

Order of operations read off the addresses:

* 0x3b4: `printk("…start mz_gesture probe!")`, line 307
* 0x3e8: `__mutex_init(mz_gs+0x10, "&(mz_gs.gesture_lock)", &__key)` — the
  literal name proves the source spelled `mutex_init(&(mz_gs.gesture_lock))`
* 0x3f4: `mutex_lock` (immediately after init)
* 0x3f8: `x20 = pdev + 0x10` ⇒ `&pdev->dev` (`offsetof(platform_device, dev)=16`)
* 0x408/0x40c/0x410: `handle = NULL; gesture_code = 0; gesture_state = 0`
* 0x414: `device_create_file(&pdev->dev, &attrs[0])`
* 0x41c/0x428: `device_create_file(&pdev->dev, &attrs[1])`
* 0x434/0x440: `meizu_sysfslink_register_name(&pdev->dev, "tp")`
* 0x444: `printk("…probe success")`, line 326
* 0x4a0: `mutex_unlock`; 0x4ac `mov w0,w19` ⇒ returns the last create_file error

Failure paths: i=0 failure prints at 0x460 and jumps out (no rollback); i=1
failure prints at 0x47c and calls `device_remove_file(&pdev->dev, &attrs[0])`
at 0x49c before leaving.  Reproduced exactly.

### `mz_gesture_remove` — `.text:0x4c8`, 0x28

Only `meizu_sysfslink_remove_name("tp")` then `return 0`.  It does **not**
remove the two `device_attribute` files and does not unregister anything.
Reproduced as-is (the ROM does the same).

### `mz_sysfs_gesture_control_show` — `.text:0x4f4`, 0x64

`sprintf(buf, "%x\n", gesture_mask)` under the lock; returns sprintf's count
sign-extended (`sxtw x0, w19` at 0x540).

### `mz_sysfs_gesture_control_store` — `.text:0x55c`, 0x164 (89 instructions)

`value = *(unsigned int *)buf` — a raw 32-bit load of the first word, with **no
length check** (0x584 `ldr w20,[x20]`).  Then:

* `FOD_switch_enable     = value & 0x1000000` (0x59c/0x5a8)
* `Gesture_switch_enable = value & 0x11f`     (0x5a0/0x5ac)
* printed as `gesture_button = value >> 31`
* bit 31 set → mask1 log (old), mask2 log (new), `gesture_mask = value`,
  `gesture_state = 1`, state log
* bit 31 clear → `gesture_mask = 0`, `gesture_state = 0`, state log
* `if (handle) { log; handle(gesture_state); }` with the kCFI check
* returns `count` unchanged (0x660 `sxtw x0,w19`)

### `mz_sysfs_gesture_data_show` — `.text:0x6c4`, 0x68

`sprintf(buf, "%u\n", gesture_code)`, then `gesture_code = 0` — the read has a
side effect (0x70c `str wzr,[x21]`).

### `mz_sysfs_gesture_data_store` — `.text:0x730`, 8

`mov x0, #-1 ; ret`.  Writes are rejected with plain `-1`, not `-EINVAL`.
Reproduced verbatim.

### `init_module` / `cleanup_module`

`platform_device_register(&mz_gesture_device)` then
`__platform_driver_register(&mz_gesture_driver, THIS_MODULE)`; both failure
paths `return -1`, success returns the register result (no `mov w0,wzr`).
Exit only calls `platform_driver_unregister` — the platform device created in
init is deliberately leaked on unload, matching the ROM.

## 7. Data-section recovery

### `.data` relocations pin every initializer

| offset | symbol | target |
|---|---|---|
| `+0x000` | `mz_gesture_device.name` | `.rodata.str1.1+0x435` = `"mx-gs"` |
| `+0x3f0` | `mz_gesture_driver.probe` | `.text+0x39c` |
| `+0x3f8` | `mz_gesture_driver.remove` | `.text+0x4c8` |
| `+0x420` | `driver.name` | `.rodata.str1.1+0x435` = `"mx-gs"` |
| `+0x430` | `driver.owner` | `__this_module` |
| `+0x4e8` | `attrs[0].attr.name` | `.rodata.str1.1+0x000` = `"gesture_control"` |
| `+0x4f8` | `attrs[0].show` | `.text+0x4f4` |
| `+0x500` | `attrs[0].store` | `.text+0x55c` |
| `+0x508` | `attrs[1].attr.name` | `.rodata.str1.1+0x057` = `"gesture_data"` |
| `+0x518` | `attrs[1].show` | `.text+0x6c4` |
| `+0x520` | `attrs[1].store` | `.text+0x730` |

`offsetof(platform_driver, driver)=48` and
`offsetof(platform_driver, remove)=8` were measured on this kernel by a probe
module, and they match `+0x30`/`+0x08` above.  `driver.name` at `+0x420 - 0x3f0
= 0x30` and `driver.owner` at `+0x40` match `offsetof(device_driver, name)=0`
and `offsetof(device_driver, owner)=16` with `driver` at 48.

`attr.mode` is not set by a reloc (it is an immediate); `.data` bytes at
`+0x4f0`/`+0x510` read `0x1a4` = `0644`, and the struct offsets
`offsetof(device_attribute, show)=16`, `store=24` confirm the `__ATTR` layout.

### `.rodata.str1.1` — all 28 strings, decoded byte-exact

Reproduced verbatim, including the vendor's own quirks:

* `"\x013"`-style prefixes (`\x01` = KERN_ALERT, `3` = KERN_ERR digit) — clang
  emits the level as a byte when the format is a literal.
* `"%s:%d"` with the vendor's line numbers baked into the *format* argument
  (`mov w2, #0x85` etc.).  These are reproduced with a `MZ_LINE(n)` macro that
  passes the same constants, because the original file's line numbering cannot
  be reconstructed and `__LINE__` would change the emitted constants.
* The ROM has no trailing period on `"Unknown gesture %02x, ignore"` — an early
  draft of this reconstruction added one and a byte-level string diff caught it.
* Two strings carry `__func__` for functions that were inlined, which is how
  `mz_get_gesture_pos` was identified as a real (if inlined) source function.

### `.modinfo`

`license=GPL`, `author=MEIZU BSP Display Team`,
`vermagic=6.1.25 SMP preempt mod_unload modversions aarch64`,
`name=mz_gesture_ts`, `depends=meizu-sys`.

## 8. UBSAN: a build-flag difference, not a source difference

This kernel's baseline config has `CONFIG_UBSAN_BOUNDS=y`, which instruments the
8-byte read of the 4-byte `gesture_mask` field and adds 12 instructions per use
(0x2e8 → 0x304 for `mz_gesture_report`).

The vendor did **not** build with UBSAN.  Proof: of the 304 `.ko` files in
`vendor_dlkm`, **zero** import any `__ubsan_handle_*` symbol.  The ROM's own
import list has none either.

The Kbuild therefore sets `UBSAN_SANITIZE_mz_gesture_ts.o := n`, reproducing the
vendor's compile flags.  This is recorded as an environment difference and is
**not** an adjustment to the source.

## 9. Verification result

| metric | value |
|---|---|
| function set | **12 / 12 = 100 %** (`only_in_rom=[]`, `only_in_new=[]`) |
| import symbols | **15 / 15** present in the rebuilt `.ko` |
| import CRCs | **15 / 15 verified** (13 vs vmlinux.symvers, 2 vs meizu-sys `__kcrctab`) |
| export set | **6 / 6 identical** (`__ksymtab_*` names, both sides) |
| p2c per-function structural score | 11 × 1.000, 1 × 0.991 (`report`); mean 0.999 |
| functions with identical `st_size` | **11 / 12** |
| functions byte-identical in `.text` | **5 / 12** |
| functions identical after relocation canonicalization | **6 / 12** |
| whole `.rodata` | **IDENTICAL** (172 B, SHA256 equal) |
| whole `.data` | **IDENTICAL** (1320 B, 0 differing bytes — every reloc target resolved to the same address) |
| `.rodata.str1.1` | 1083 B, same length; content identical, order differs by one entry |
| `__ksymtab`, `__ksymtab_strings` | **IDENTICAL** |
| `.init.text`, `.exit.text` | **IDENTICAL** (124 B / 40 B) |
| `__versions` | 960 B both; same 15 (name, crc) pairs, **entry order differs** (modpost emits in `.symtab` order, which the two links differ in). Same name→CRC map. |
| `__kcrctab` | 24 B both; **4/6 export CRCs match** (`FOD_switch_enable`, `Gesture_switch_enable`, `mz_gesture_report`, `mz_gesture_handle_register`); 2 do not — see §2.1 |
| `.comment` | **IDENTICAL** |

### Honest statement of the remaining gaps

1. **`mz_gesture_report` is 0x2d8 vs 0x2e8** (182 vs 186 instructions).  The
   ROM hoists `pos-1`, the word index and the bit mask, then re-loads the mask
   word *separately in each of the three action arms*; clang's `.text` layout
   here folds the common `(pos-1)` computation but keeps one copy of the arm
   bodies in a different order.  Six source shapes were tried (if/else chain,
   `switch`, three independent `if`s, `bool en` hoisted, `unsigned long en`
   hoisted, pointer-local mask) and none reproduces the exact 186-instruction
   shape.  The p2c structural score is 0.991; the call-target and string sets
   are identical (Jaccard 1.000 both).  **Semantics are equivalent; the codegen
   shape is not provably identical.**

2. **`.rodata.str1.1` ordering.**  The ROM places the one-byte-ordered pair
   `"%x\n"` (offset 0x34f) *before* `"…add platform driver error\n"` (0x353);
   the rebuild has them swapped by 0x32 bytes, shifting every later string.
   All 28 strings are present with identical bytes, and all relocations point at
   the semantically correct string, so this is a translation-unit string-table
   ordering artifact: in the ROM, `mz_sysfs_gesture_control_show` is emitted
   before the `init`/error paths.  Reordering the C did not reproduce it, which
   suggests the vendor used `-fno-merge-constants` or a different per-TU order.
   Recorded as an ordering difference, not a content difference.

3. **`.text`/`.text`-relative byte identity.**  5 of 12 functions are raw
   byte-identical; the other 7 differ only in PC-relative immediates because
   `.text` starts at a different offset (the rebuilt module's `.plt`/trampoline
   layout shifts `.text`).  After canonicalizing relocation targets, 6 of 12 are
   identical — the remaining ones are the same codegen-shape gap as (1) plus
   string-index shifts from (2).

Nothing in the module is functionally unrecovered.

## 10. Not recovered / UNKNOWN

| item | status |
|---|---|
| Original vendor line numbers | **UNKNOWN.** The ROM bakes literal line numbers into format strings (`#0x85`, `#0x8b`, `#0x74`, `#0x8f`, `#0x96`, `#0xa3`, `#0x115`, `#0x117`, `#0x119`, `#0x11d`, `#0x121`, `#0x133`, `#0x146`, `#0x16f`, `#0x174`).  Those exact values are reproduced through `MZ_LINE(n)`; the original file's layout that produced them is not recoverable and has no effect on the binary. |
| Original `#include` set and macro names | **UNKNOWN.** Only the *effects* are observable (e.g. the `\x01 3` log prefix implies `KERN_ERR` + a literal format). |
| Why `mz_gs_map[6].pos == 25` | **UNKNOWN (vendor bug suspected).** Kept verbatim. |
| Why `control_store` reads `*(u32 *)buf` with no length check | **UNKNOWN (vendor behaviour).** Kept verbatim — it is a real out-of-bounds read if a shorter write arrives. |
| Whether any other module calls the exported API | **UNCERTAIN.** No `.ko` in either partition imports `mz_gesture_*` (checked by string-search over all 361 `.ko` files). The caller is therefore either built into vmlinux or a module shipped outside these partitions. `goodix_ts.ko` references `meizu_sysfslink_*` but not `mz_gesture_*`. |
| Absolute byte-exact `.text` | **NOT ACHIEVED** for 7/12 functions — see §9. |
| Exact declaration text of `mz_gesture_set_gesture_statu` / `mz_gesture_get_gesture_statu` | **UNKNOWN.**  Their genksyms CRCs (0xde3a82ff / 0x1ebe9138) are not reproduced by any of ~40 candidate spellings.  The *ABI* is known from kCFI (`void(bool)` / `bool(void)`); only the declaration's textual form is unrecovered. |

## 11. Build

```
export PATH=/work/toolchain/bin:$PATH
make -C /work/mz-6125 M=<dir> ARCH=arm64 LLVM=1 LLVM_IAS=1 \
     KBUILD_EXTRA_SYMBOLS=/work/ges/meizu-sys.symvers modules
```

Zero errors, zero warnings.  `KBUILD_EXTRA_SYMBOLS` is required because the
module imports from `meizu-sys.ko`, which is not part of vmlinux.  The
`meizu-sys.symvers` used was generated from the ROM `meizu-sys.ko`'s own
`__ksymtab_*` / `__kcrctab_*` symbol pairs (script:
`scripts/p2c/mksymvers.py`), so the CRCs are the vendor's own and not invented.

## 12. Tooling notes — defects worked around

`p2c_compare_module.py` has two documented defects; both were avoided rather
than patched:

1. **Name-keyed function indexing.**  Not triggered here (all 12 names are
   unique), but the byte-level tools (`scripts/p2c/byte_compare.py`,
   `scripts/p2c/reloc_norm_compare.py`, `scripts/p2c/section_verdict.py`) key
   functions by `(section, st_value)` from the symtab, so a duplicate static
   name cannot shadow another body.
2. **`$d.N` / `$x.N` truncating bodies.**  The ROM's `.text` begins with
   `$d.8` at 0x0, and `$d.11/13/15/17/19/25/27/29/31` are interleaved between
   functions.  A `objdump "<name>:"` walker stops at the first one.  All byte
   tools used here slice by `[st_value, st_value+st_size)` and skip STT_NOTYPE
   symbols entirely, so no body is truncated.

`p2c_compare_module.py` was still used for the headline structural score, and
its two numbers (32-byte `.text` start offset aside) agree with the byte tools.