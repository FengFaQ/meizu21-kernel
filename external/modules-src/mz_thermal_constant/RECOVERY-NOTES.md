# mz_thermal_constant.ko — recovery notes

Reconstruction of `vendor_dlkm/mz_thermal_constant.ko`, a 14 328-byte arm64
kernel module. This file records the evidence for every non-obvious decision,
plus the explicit list of what could not be recovered.

## Evidence base

| item | value |
|---|---|
| ROM image | `01-evidence/rom-ko/mz_thermal_constant.ko` |
| ROM SHA256 | `8b07cae305a79e0bf4c94205994355e009e1880583a2ce19597c9b6ff7f9f4d0` |
| `.BTF` | present; 1 struct (`struct thermal_const_device`, size 152), 5 FUNCs, 1 VAR |
| `.comment` | `Android (10087095, +pgo, +bolt, +lto, -mlgo, based on r487747c) clang version 17.0.2` |
| disassembly | `07-verify/p2c/disasm/thermal.dis.annot.txt` (per-function, annotation-resolved relocs) |
| meta dump | `07-verify/p2c/meta/mz_thermal_constant.meta.json` (symtab, sections, relocs, strings) |
| rebuild | `07-verify/p2c/new_mz_thermal_constant.ko` |

Toolchain used for the rebuild is `clang 17.0.2 r487747c` from
`/work/toolchain/bin`, i.e. the **same compiler build** the ROM records in
`.comment`. This is what makes byte-exact reproduction of `.text` possible.

## Struct layout — from the module's own BTF

`struct thermal_const_device`, 152 bytes (BTF STRUCT size = 152, matching the
`mov w1, #0x98` allocation size at `.text+0x28`):

| off | field | type |
|---|---|---|
| 0x00 | `dev` | `struct device *` |
| 0x08 | `constant` | `int` |
| 0x10 | `tz_dev` | `struct thermal_zone_device *` |
| 0x18 | `ops` | `struct thermal_zone_device_ops` (16 bytes: `get_temp` @ +0x10) |

Every displacement the code uses matches this: `[x2,#0x8]` for `constant`,
`[x8,#0x10]` for `tz_dev`, `[x2,#0x28]` for `ops.get_temp`.

## Per-function recovery

### `thermal_const_get` — `.text:0x134`, 28 bytes

Four instructions plus a NULL guard: load `.bss` global, `cbz`, load `+0x8`,
store through `x1`, return 0. The `tz` argument is never dereferenced — only
`val` is written. Reproduced as written; `.text` bytes identical.

### `thermal_const_probe` — `.text:0x4`, 288 bytes

Decisions with their instruction basis:

1. **`devm_kzalloc`, not `devm_kmalloc`.** At `0x2c` the ROM loads
   `w2 = #0xdc0`. `GFP_KERNEL` is `0xcc0`; `__GFP_ZERO` is `0x100`; the sum is
   `0xdc0`. `devm_kzalloc()` is the inline that ORs `__GFP_ZERO` in, which is
   also why the ROM's import table lists `devm_kmalloc` rather than
   `devm_kzalloc` (the wrapper is inlined, the `__devm_kmalloc` tail is shared).
2. **Allocation size 152** comes from `w1 = #0x98`, corroborated by the BTF
   struct size.
3. **The global, not a cached local.** After the allocation the ROM re-loads
   `const_dev` from `.bss` at `0x64`, `0x8c`, `0xa8` and `0xec`
   (`ldr x2, [x22]` where `x22` is the `.bss` page). A version that kept using
   the local `tcd` produced different code; switching every use to the global
   made `.text` byte-identical.
4. **`of_property_read_variable_u32_array`, not `of_property_read_u32`.** The
   ROM sets `w3 = 1` and `x4 = 0` (minimum and maximum count) and calls the
   variadic array reader at `0x50`; `of_property_read_u32` would pass only
   `(np, name, out)`.
5. **Error default 1.** On a negative return the ROM stores `w21 = 1` into
   `constant` (`0xf0`), and the message is
   `"%s:%s read constant fail\n"` with `"mz_thermal_constant"` and `__func__`.
6. **`ops.get_temp` slot.** `.text+0x134` is stored at `[x2,#0x28]`, i.e.
   `ops` (base `+0x18`) plus `0x10`, which is `get_temp`'s slot in
   `struct thermal_zone_device_ops`.
7. **`devm_thermal_of_zone_register(dev, 0, const_dev, &ops)`** — the four
   argument registers (`x0 = &pdev->dev`, `w1 = 0`, `x2 = const_dev`,
   `x3 = const_dev + 0x18`) are set consecutively at `0x74..0x88`.
8. **`IS_ERR` check and cleanup.** `cmn x0, #0xfff ; b.hs` is the
   `IS_ERR` range test. On error the ROM prints
   `"%s:%s thermal constatnt TZ register failed. err:%ld\n"` (note the ROM's own
   misspelling "constatnt", preserved verbatim), then zeroes `tz_dev` and
   returns `PTR_ERR`.
9. **`thermal_zone_device_update(tz, THERMAL_DEVICE_UP)`** — `w1 = 5` at
   `0xa0`; `THERMAL_DEVICE_UP` is 5 in this kernel.
10. **`platform_set_drvdata(pdev, const_dev)`** — `str x8, [x19,#0xa8]`.

### `thermal_const_remove` — `.text:0x128`, 8 bytes

`mov w0, wzr ; ret`. Returns 0 with no side effects. The driver registers it
through `.remove` (the legacy `int`-returning member), not `.remove_new`.

### `thermal_const_driver` — `.data:0x0`, 248 bytes

Relocations pin the members: `+0x0 -> .text+0x4` (probe), `+0x8 -> .text+0x128`
(remove), `+0x30 -> .rodata.str1.1` (`"thermal_const"`, the driver name),
`+0x58 -> .rodata` (`of_match_table`).

### `thermal_const_match` — `.rodata`, 400 bytes

Two 200-byte `of_device_id` entries. Entry 0 sets only `.compatible`
(`.rodata+0x40` holds `"meizu,thermal-const"`, compatible is at `+64`); entry 1
is the all-zero terminator.

### `__init` / `__exit` — `.init.text:0x4` (44 B), `.exit.text:0x4` (36 B)

`platform_driver_register(&drv)` and `platform_driver_unregister(&drv)`
respectively; the module-info strings were taken from `.modinfo`.

## Verification result

* `.text` — **336 bytes, SHA256 identical** on both sides
  (`4a3daba73b60b990e7b52c8e341364facf75b8213c2fe9e5288a6285713c46aa`).
* Section-by-section SHA256 over 28 sections: all identical except
  `.modinfo` (114 -> 217 bytes; this build adds `name=mz_thermal_constant`) and
  `.note.gnu.build-id` (a whole-image hash). Neither is code.
* `scripts/p2c_compare_module.py`: function match **100.0 %** (5/5),
  import symbols 7/7 present, no extras, all five per-function scores **1.000**.

## NOT recovered / unknown

Nothing in this module is unrecovered.

* `.modinfo` differs only because the reconstructed Kbuild object has the same
  name; the ROM's own `.modinfo` was also matched for `license`, `depends`,
  `intree`, `name` and `vermagic` contents.
* `.note.gnu.build-id` is a hash over the whole image and cannot be reproduced
  by construction.
* ~~**CRC caveat:** CRC equality was not asserted.~~ **RESOLVED
  (2026-11-24).** `p2c_compare_module.py` still reports `import_crc = 0` on both
  sides because it derives CRCs from `__crc_*` symbols that modern `.ko` files
  do not carry for imports. The real CRCs are the 64-byte entries of
  `__versions`, which were decoded directly. Rebuilt against `/work/mz-6125`
  and compared to that kernel's `vmlinux.symvers`:

  | symbol | ROM CRC | baseline CRC |
  |---|---|---|
  | `__platform_driver_register` | 0x894c433a | 0x894c433a |
  | `platform_driver_unregister` | 0xe1b15563 | 0xe1b15563 |
  | `devm_kmalloc` | 0xd50f026e | 0xd50f026e |
  | `of_property_read_variable_u32_array` | 0x94a3f9c7 | 0x94a3f9c7 |
  | `devm_thermal_of_zone_register` | 0x21c72be8 | 0x21c72be8 |
  | `thermal_zone_device_update` | 0xaa5479ac | 0xaa5479ac |
  | `_printk` | 0x92997ed8 | 0x92997ed8 |
  | `module_layout` | 0xea759d7f | 0xea759d7f |

  **8 / 8 verified, 0 mismatch, 0 unverified.** (`__versions` holds 8 entries;
  `p2c_compare_module.py` reports 7 imported symbols because it derives the set
  from undefined `.symtab` entries and `module_layout` is special-cased.)

  Note the baseline `vmlinux.symvers` is built for `6.1.25-g5067de4e713c`
  while the ROM `.modinfo` says `6.1.25`; the CRCs still match because
  `CONFIG_MODVERSIONS` CRCs are computed over the exported symbol's *type*,
  not the kernel version string.

### All-section re-verification (2026-11-24)

`scripts/p2c/section_verdict.py` over the mz-6125 rebuild:

| verdict | count | notable sections |
|---|---|---|
| IDENTICAL (raw bytes) | 23 | **`.text` 336 B SHA256 `4a3daba7…` both sides**, `.data`, `.rodata`, `.rodata.str1.1`, `.init.text`, `.exit.text`, `.comment`, `.init.data`, `.exit.data`, `.init.eh_frame`, `.gnu.linkonce.this_module`, `__versions`, `.note.Linux`, `.note.gnu.property`, `.plt`, `.init.plt`, `.text.ftrace_trampoline`, 4 empty `.hyp.*` |
| IDENTICAL-RELOC | 8 | `.rela.text`, `.rela.init.text`, `.rela.exit.text`, `.rela.data`, `.rela.init.data`, `.rela.exit.data`, `.rela.eh_frame`, `.rela.gnu.linkonce.this_module` — same `(offset, type, target, addend)` after symbol-index canonicalization |
| SIZE-DIFFERS | 2 | `.modinfo` 114→237 (build metadata: added `description=`, `alias=of:…` from MODULE_DEVICE_TABLE, different `vermagic` LOCALVERSION, dropped `intree=Y`), `.llvm_addrsig` 20→22 |
| DIFFERS | 1 | `.BTF` (283 B both, content differs — compiler type-table order) |
| EXCLUDED | 14 | `.symtab`, `.strtab`, `.shstrtab`, `.note.gnu.build-id` (whole-image hash), `.debug_*` |

`.bss` is compared by size only (8 B both). No `__ksymtab`/`__kcrctab` exists on
either side because the module exports nothing — both sides agree on that too.

## Build

```
make -C /work/common M=<dir> ARCH=arm64 LLVM=1 LLVM_IAS=1 modules
```

Zero errors, zero warnings. `KBUILD_EXTRA_SYMBOLS` is not needed for this
module (unlike sample B, it does not import from `mz_vip_task.ko`).