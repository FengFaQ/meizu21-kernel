# mz_locking_opt.ko — recovery notes

Reconstruction of `vendor_dlkm/mz_locking_opt.ko`. This module is the large
sample of the PoC: 75 `.text` function symbols (77 FUNC entries, two names
duplicated), 76 imports, 9 BTF structs, 7 enums, ten `proc_ops` tables, and a
whole lock-statistics engine with fatal-record capture and a top-node hash.

This file records the evidence for every decision that a reader could
otherwise take on faith, and an explicit list of everything that could not be
recovered.

## Evidence base

| item | value |
|---|---|
| ROM image | `01-evidence/rom-ko/mz_locking_opt.ko` |
| ROM SHA256 | `75c701d5a153b051d28709486bdc4e4ac5e814c9d5708a6453171453d951dd7d` |
| `.BTF` | split BTF; base = `01-evidence/vmlinux.btf` (126138 types), module types from 126139 |
| `.comment` | `Android (10087095, +pgo, +bolt, +lto, -mlgo, based on r487747c) clang version 17.0.2` |
| disassembly | `07-verify/p2c/disasm/locking.dis.annot.txt` (77 function blocks, relocs annotated) |
| meta dump | `07-verify/p2c/meta/mz_locking_opt.meta.json` |
| rebuild | `07-verify/p2c/new_mz_locking_opt.ko` |
| per-function metrics | `07-verify/p2c/poc_b_locking_opt.json` -> `symbol_level.per_function` |

The rebuild uses `clang 17.0.2 r487747c`, the same build recorded in the ROM's
`.comment`, so codegen differences are attributable to *source shape*, not to a
different compiler.

## Tooling caveats found and corrected

Two properties of the stock tool had to be worked around; both are worth
recording because they change the numbers.

1. **`p2c_compare_module.py` keys functions by bare name.** This module has two
   LOCAL functions named `android_vh_futex_wait_start_handler` (`.text:0x1ab4`
   and `.text:0x3628`) and two named `android_vh_futex_wait_end_handler`
   (`.text:0x1ce8`, `.text:0x3684`). Both spellings are legal because they live
   in different object files. A name-keyed dict collapses each pair into one
   entry and then compares the wrong pair, which is what produced the misleading
   0.65/0.67 scores in early runs. The authoritative per-function table in
   `poc_b_locking_opt.json` therefore re-reads `.symtab` directly and pairs by
   *(name, ascending `.text` size)*, which is unambiguous here (22 vs 560
   instructions).
2. **`$d.N` / `$x.N` basic-block symbols truncate functions.** The compiler emits
   these as real symbols inside a function body. A disassembly walker that keys
   off `objdump <name>:` markers stops at the first one — e.g. it reported
   `lock_thres_ctrl_write` as 42 instructions instead of 280. The authoritative
   counts in this report iterate the *symtab* `[value, value+size)` range, so a
   label cannot truncate a body.

Both corrections are inside the verification script only; the ROM and rebuilt
images are untouched.

## Translation-unit split (proved, not guessed)

The ROM contains four LOCAL symbols for two names. C forbids that inside one
translation unit, so the ROM must have been built from **at least two** object
files. Which functions belong together is proved by relocations:

* A `BL` to a function in the *same* object file emits **no relocation**.
* A `BL` to a function in *another* object file emits an `R_AARCH64_CALL26`
  with that symbol.
* A store of a function pointer emits a **section-relative** `ADR_PREL_PG_HI21`
  (symbol `""`) whose addend equals the target's address.

Using those three facts:

* `kern_lstat_init` (`.text:0x2f54`) registers `0x3628`/`0x3684` via
  section-relative ADR relocs -> those two engine wrappers are in the engine's
  TU.
* `register_futex_vendor_hooks` (`.text:0x1760`) registers `0x1ab4`/`0x1ce8`
  the same way -> those two futex hooks are in a *different* TU.

Hence the reconstruction has three files:

```
mz_locking_opt_main.c    TU-A part 1: params, feature gates, mutex hook,
                         rwsem hook, dump helpers, procfs glue, init/exit
mz_locking_opt_stat.c    TU-A part 2: the kern_lock_stat engine
mz_locking_opt_futex.c   TU-B:        the 8 futex hooks, boost_holder,
                         set_holder, inherit-vip refs, 14 counters
```

`main.c` and `stat.c` are separated for readability only; they are the same TU,
and every cross-reference between them is a named GLOBAL symbol, exactly as in
the ROM.

## Symbol bindings — matched exactly

All 75 `.text` FUNC symbols now have the same name **and the same
LOCAL/GLOBAL binding** as the ROM. That required deliberately *not* making
things static that look static:

* `register_mutex_vendor_hooks`, `register_rwsem_vendor_hooks`,
  `unregister_*`, `android_vh_alter_mutex_list_add_handler` and
  `android_vh_alter_futex_plist_add_handler` are **GLOBAL** in the ROM; they are
  called from `.init.text`/`.exit.text` by named reloc, so they cannot be
  file-local.
* `is_mutex_feature_enabled`, `is_rwsem_feature_enabled`,
  `is_futex_feature_enabled`, `pre_dump_waitlist`, `post_dump_waitlist`,
  `test_wait_timeout`, `kern_lstat_init`, `kern_lstat_exit`, `lk_sysfs_init`,
  `lk_sysfs_exit`, `clear_fatal_info`, `clear_all_info`, `handle_wait_stats`,
  `futex_current_systrace_start/end`, `track_stat_update`, `register/unregister_futex_vendor_hooks`
  are GLOBAL.
* `lk_contended`, `lk_acquired`, `gen_insert_fatal_info`, `gen_top_node`,
  `hash_insert_node`, `print_time`, `remove_stats_procs`,
  `mutex_list_add_vip_task`, `__mutex_list_add_vip_task`, `set_holder`,
  `boost_holder`, `futex_set_inherit_vip_refs`, `futex_unset_inherit_vip_refs`
  and the eight hook handlers are **LOCAL**.

`noinline` is used in three places (`is_*_feature_enabled`, `gen_top_node`)
because the ROM keeps those as standalone FUNCs with `BL`s into them; without
it clang folds them. This is evidence-driven shape matching, not defensive
anxiety — each use is justified at the definition site.

## Struct layouts — from split BTF

All nine structs were rendered from the module `.BTF` with `vmlinux.btf` as
base (`scripts/p2c/ctype.py`, `scripts/p2c/structs.py`). Sizes verified against
allocation immediates in the code:

| struct | size | allocation immediate | where |
|---|---|---|---|
| `record_struct` | 64 | `mov w2,#0x40` | `kern_lstat_init` |
| `top_info` | 2072 | `mov w2,#0x818` | `kern_lstat_init` |
| `top_node` | 120 | `mov w2,#0x78` | `gen_top_node` `.text:0x3cc4` |
| `fatal_info` | 120 | `kmalloc(GFP_KERNEL)` of 0x78 | `gen_insert_fatal_info` |
| `mz_task_struct` | 128 | owned by `mz_vip_task.ko` | see below |
| `locking_info` | 24 | embedded at `mz_task_struct+0x68` | — |
| `track_stat` | 32 | stride of `stats_info` | `.text:0x4194` |
| `lock_stats` | 224 | stride of the zeroing loop (0xe0) | `.text:0x2d5c` |
| `futex_uinfo` | 12 | `mov w2,#0xc` before `copy_from_user` | `.text:0x1944` |

`mz_task_struct` is owned by a *different* module. It was verified two ways:

* its BTF in this module (id 126196, size 128) gives the exact member offsets;
* `mz_vip_task.ko` (found at
  `/Volumes/机械/设备树/reverse/extracted/vendor_ramdisk_full/lib/modules/mz_vip_task.ko`)
  was disassembled and independently confirms `is_vip@0x18`,
  `is_static_vip@0x19`, `get_vip_state_type` reading `+0x41`, etc.

The struct hangs off `task_struct->android_oem_data1`, which in this kernel is
`ANDROID_OEM_DATA_ARRAY(1, 6)` at `+0xdd8` — a **six-element u64 array**. The
ROM loads the 8-byte *contents* of element 0 (`ldr x8,[x8,#0xdd8]`), so the
accessor must read `android_oem_data1[0]`; taking the array's address reads
field 0 of the *array*, which happens to coincide with the element address, so
getting it wrong is invisible in the first element but broken for all uses.
This is recorded in `MZ_TASK_OEM_DATA()` in `mz_locking_opt_vip.h`.

## Kernel-private structures that a module cannot see

Three layouts had to be replicated because the headers that define them are not
visible to a module:

1. **`struct rwsem_waiter`** is file-private to `kernel/locking/rwsem.c`.
   Layout from the base BTF: `list@0`, `task@0x10`, `type@0x18`, `timeout@0x20`,
   `handoff_set@0x28` (`bool`). Every displacement in `pre_dump_waitlist`,
   `post_dump_waitlist`, `test_wait_timeout` and the rwsem hook matches, and the
   ROM reads `+0x28` as a **byte**, which confirms `handoff_set` rather than a
   wider enum in this build.
2. **`struct futex_q`** is private to `kernel/futex/futex.h`. The kernel links
   waiters through `&q->list.node_list`, so from a `node_list` pointer the
   ROM's displacements decode as:
   `task = node+0x10` (`q+0x28`), `key = node+0x20` (`q+0x38`),
   `prio = node-0x18` (`q+0x0`). Both forms appear verbatim
   (`0x2050/0x2060/0x2070` traverse; `0x14bc/0x14cc/0x14e0/0x14ec` add).
3. **`union futex_key`** comes from `include/linux/futex.h`, which the module can
   include, so no replication was needed — but the `futex_match` comparison is
   private, hence the local `mz_futex_match` mirroring
   `word`/`ptr`/`offset` equality.

## `proc_ops` tables — all ten, decoded by slot

The ROM has ten tables in `.rodata`. Every one is 96 bytes, which is
`sizeof(struct proc_ops)` in this kernel (BTF: `proc_flags@0`, `proc_open@8`,
`proc_read@0x10`, `proc_read_iter@0x18`, `proc_write@0x20`, `proc_lseek@0x28`,
`proc_release@0x30`, `proc_poll@0x38`, `proc_ioctl@0x40`,
`proc_compat_ioctl@0x48`, `proc_mmap@0x50`, `proc_get_unmapped_area@0x58`).
Decoding the reloc offsets against that slot map gave:

| table | base | slots present |
|---|---|---|
| `futex_stat_ops` | `.rodata+0x20` | open, read(seq_read), **write**, lseek, release |
| `proc_lock_opt_enabled_fops` | `+0x80` | read, write only |
| `proc_lock_opt_debug_enabled_fops` | `+0xe0` | read, write only |
| `per_lock_stat_fops` | `+0x1a8` | open, read, lseek, release |
| `lock_stat_rclear_fops` | `+0x208` | open, read, lseek, release |
| `fatal_stat_fops` | `+0x268` | open, read, lseek, release |
| `lock_thres_ctrl_fops` | `+0x2c8` | open, read, **write**, lseek, release |
| `top_stat_fops` | `+0x328` | open, read, lseek, release |
| `clear_all_fops` | `+0x388` | read, write only |

`futex_stat_write` being live (slot `+0x40 -> .text+0x3f0`) was an early mistake
worth recording: an initial run concluded from a mis-computed table base that
the slot was absent and that the function was dead code, and the compiler then
rejected it as `-Werror,-Wunused-function`. The reloc arithmetic
(`+0x40 - 0x20` base = slot `0x20` = `proc_write`) settled it.

## The lock-stat engine

`thres_array` is `u32[3][7][3]`, 252 bytes. The strides are proved twice: the
write path does `umaddl x8, w(grp), #0x54, &thres_array ; umaddl x8, w(type),
#0xc, x8 ; str w(val), [x8, w(level), lsl #2]` (84 = 7*3*4, 12 = 3*4), and the
show path uses exactly the three group bases `+0x0 / +0x54 / +0xa8`.

`stats_info` is `struct lock_stats[6]` = 0x540 bytes; stride 0xe0 proven at
`.text:0x41a4` (`umaddl x24, w21, #0xe0, &stats_info`) and by the zeroing loop
advancing 0xe0 until 0x540.

`lk_acquired` is not a tail call into `handle_wait_stats`: `.text:0x4194..0x4244`
is an instruction-for-instruction duplicate of `handle_wait_stats`
`.text:0x28fc..0x29fc`. Reproducing the second call site (rather than sharing)
is what keeps `track_stat_update`, `gen_insert_fatal_info`, `gen_top_node` and
`hash_insert_node` out of line, matching the ROM's symtab.

`clear_all_info` likewise does **not** call `clear_fatal_info`: its drain loop
is written out inline at `.text:0x2e10..0x2ea8`, and `clear_fatal_info`
(`.text:0x2798`) has no relocation from anywhere. Both copies exist in the ROM,
so both are reproduced.

## Vendor hooks — registration API

The ROM does **not** use `register_trace_android_vh_*()` wrappers. Both
registration functions are 8 (or 1) direct
`tracepoint_probe_register(&__tracepoint_android_vh_*, handler, NULL)` calls,
which is why the `__tracepoint_*` symbols appear as imports. Order and targets
are pinned by the section-relative ADR addends:

* `register_futex_vendor_hooks` `.text:0x1760`: do_futex(0x183c),
  wait_start(0x1ab4), wait_end(0x1ce8), alter_plist_add(0x1400),
  sleep_start(0x1fa4), wake_traverse_plist(0x1fbc), wake_this(0x2114),
  wake_up_q_finish(0x2224). Its return value is the **last** call's, not an
  OR'd accumulator.
* `kern_lstat_init` `.text:0x2f54` registers the eight engine wrappers in order
  futex_wait_start(0x3628), futex_wait_end(0x3684), mutex_wait_start(0x36e0),
  mutex_wait_finish(0x3704), rwsem_read_start(0x3728), rwsem_read_finish(0x374c),
  rwsem_write_start(0x3770), rwsem_write_finish(0x3794), unwinding in reverse on
  the first failure with `"3mz_lock: [kern_lock_stat]:Failed to#func_name \n"`
  (the leading `3` is the KERN_ERR log level, `#func_name` is a literal the
  vendor shipped un-substituted).

## `__trace_printk_fmt` — all 24 slots decoded

`do_trace_printk` puts its format string in `__trace_printk_fmt`, one 8-byte
pointer per call site. The section is 0x1b0 = 27 slots; 24 are used. Reading
`.rela__trace_printk_fmt` gives each slot's target, and the targets resolve to
concrete strings. The full mapping (slot -> format) is in the source comments;
the notable ones:

| slot | format (abbreviated) |
|---|---|
| +0x50 | `[mz rwsem] [%s$%d]: task=%s, pid=%d, tgid=%d, prio=%d, ux=%d, timeout=%lu(0x%x), t_m=%lu(0x%x), jiffies=%lu(0x%x)\n` |
| +0x60 | `futex waiter(comm=%-12s ...) has blocked too long(%llu ns), do not rob it, please\n` |
| +0x70 | `insert futex vip current(comm=%-12s ... vip_state=%d) before normal waiter(...)\n` |
| +0xe0 | `[Thread info:]current(%-12s pid=%d tgid=%d) holder_pid=%lu lock_type=%lu flag=%u \n` |
| +0x150 | `[kern_lock_stat] : add exceed low thres item, grp = %s,type = %s, time = %lu\n` |

Two slots are **not** resolvable and are listed under NOT recovered below.

## Corrected logic (found by cross-checking, not assumed)

Several early reconstructions were wrong and were fixed against the ROM:

1. **`test_wait_timeout` takes `struct rw_semaphore *`, not a waiter.** The only
   caller (`android_vh_alter_rwsem_list_add_handler` at `.text:0x10d8`) does
   `mov x0, x20` where `x20` is arg2 = `sem`. The body then reads
   `sem->wait_list.next` to find the waiter. The earlier waiter-taking version
   matched neither the call site nor the displacements.
2. **`futex_set_inherit_vip_refs` passes `mts->vip_state` as the 4th
   `set_inherit_vip` argument**, not `is_static_vip`. The ROM loads
   `ldr w3, [x9,#0x40]` at `.text:0x2418` and `0x24c0`; `+0x40` is `vip_state`.
3. **The `wait_end` / `wake_this` / `wake_up_q_finish` inherit-path arguments
   differ per call site.** `.text:0x1dd0` passes `path = 3` (FUTEX),
   `.text:0x2178` passes `2` (MUTEX), `.text:0x2270` passes `1` (RWSEM). The
   reconstructed code uses the exact constant at each site.
4. **`wait_end`'s wait-time accounting is `raw / 1000`**, not the placeholder
   division that an earlier draft contained. The magic constant is
   `0x20c49ba5e353f7cf` with `>>3` before and `>>4` after (`umulh`), which is
   exactly `x / 1000`; the thresholds it compares against are `101000000` and
   `201000000` ns (`.text:0x1e64`, `0x1e88`), and `futex_vip_wait_max_us` takes
   the maximum of the microsecond value.
5. **All 14 futex counters are `atomic_long_t`, not plain `unsigned long`.**
   Every increment is an LSE `stadd` or an LL/SC loop guarded by the
   `ARM64_HAS_LSE_ATOMICS` capability bit (`tbnz w, #0x1d`) that the compiler
   emits for `atomic_long_inc`; `futex_stat_show` reads them with a plain
   `ldr` (= `atomic_long_read`), and `futex_stat_write` zeroes them with
   `str xzr`. Treating them as plain longs produced no `stadd` at all.
6. **`clear_all_read` builds the string on the stack.** The ROM stores 8 bytes
   from `.rodata.str1.1+0x11af` into a stack slot plus a NUL and passes the
   stack address to `simple_read_from_buffer` (`ldr x8,[str1.1+0x11af] ;
   strb wzr,[sp,#0x10] ; ... add x3,sp,#0x8`). Passing the `.rodata` pointer
   directly compiles, but the ROM clearly has a local `char buf[8]`.
7. **`android_vh_do_futex_handler`'s magic and validity tests.**
   `(ui.cmd >> 16) == 0xdead` and `((owner_tid - 1) >> 22) == 0` are compared
   exactly as in the ROM (`cmp w9, w8, lsr #16` against `0xdead`;
   `sub w8,w5,#1 ; lsr w8,#22 ; cbnz`). On success `*flags += owner_tid << 8`.
8. **`android_vh_futex_wake_traverse_plist_handler` clears `*target_nr`
   before the inherit-VIP test but only *after* the feature-enabled gate.**
   The ROM does `str wzr,[x2]` at `0x1ff4`, i.e. after
   `is_futex_feature_enabled()` returns true and before
   `test_inherit_vip()`, which is the order reproduced.
9. **`*already_on_hb` is never set by the alter-plist hook.** The vendor
   instead re-initialises the plist node with `prio = min(current->normal_prio,
   99)` (`.text:0x1540..0x156c`, `0x63` = MAX_RT_PRIO-1) so that the kernel's
   own `plist_add` sorts the VIP ahead of ordinary waiters. The "do not rob it"
   refusal path fires when an existing matching waiter has
   `prio == MAX_RT_PRIO` and has been waiting `>= 200000001` ns
   (`0x0bebc201`).

## Spinlocks: plain, not irqsave

All four fatal-list functions use `_raw_spin_lock` / `_raw_spin_unlock` with
**no `DAIF` access anywhere** (verified: zero `DAIF` instructions in
`clear_fatal_info`, `gen_insert_fatal_info`, `clear_all_info`,
`fatal_stats_show`). With `CONFIG_UNINLINE_SPIN_UNLOCK=y` the plain
`spin_unlock()` out-of-lines to `_raw_spin_unlock`, which is exactly the import
pair the ROM has. So the reconstruction uses `spin_lock()`/`spin_unlock()`, not
the `_irqsave`/`_irqrestore` variants — which also removed the only two
unused-variable warnings.

## Verification result (exact numbers)

`scripts/p2c_compare_module.py` (project stock tool):

* function set: **100.0 %**, `only_in_rom = []`, `only_in_new = []`
* export set: **100.0 %** (both empty)
* import symbols: ROM 76, new 76, **missing 0**, extra 0
* "high confidence (>=0.9)" per the tool's own name-keyed metric: 68 / 75

Symbol-level table (`poc_b_locking_opt.json` -> `symbol_level`), which fixes the
name-collapse artefact described above:

| metric | value |
|---|---|
| `.text` FUNC symbols | 75 ROM / 75 new; name multiset **identical** |
| binding mismatches | **0** |
| paired | 75 |
| mean structural score | **0.9660** |
| median | **1.000** |
| min | **0.679** |
| byte-exact `.text` size | **40 / 75** |
| within 10 % size | 66 / 75 |
| score 1.000 | 40 |
| 0.90–0.99 | 24 |
| 0.70–0.89 | 10 |
| 0.50–0.69 | 1 |

Score formula: `0.4*insn_ratio + 0.4*call_jaccard + 0.2*size_ratio`, with calls
taken from `R_AARCH64_CALL26` relocation symbols (so same-TU `BL`s, which carry
no reloc, are invisible to it — it measures *cross-TU/external* call agreement).

Import set is byte-identical, including `memcpy`, `memset`,
`_raw_spin_lock`, `_raw_spin_unlock`.

## NOT recovered / unknown — explicit list

1. **The mutex-hook trace format and its 4th argument.** The four
   `__trace_printk_fmt` slots owned by `mutex_list_add_vip_task` (offsets
   `+0x00`, `+0x08`, `+0x10`, `+0x18`) all point at the same 96-byte blob at
   `.rodata.str1.1+0xe0c`, which no other reference identifies and which is not
   a plain `%`-format string in the readable part of the section. The two
   *other* mutex-hook strings are known and used
   (`"[mz mutex] comm:%s, pid:%d, cpu:%d\n"`, `"[mz mutex] mutex list length:
   %d\n"`), but which of them the ROM emits at `.text:0x12c` versus `0x254`,
   and the operand loaded from `task_struct+0x28` (inside `thread_info`, unnamed
   in the vendor BTF), could not be pinned. The reconstructed code emits the two
   *recovered* strings at the two sites and does not fabricate the 4th argument.
2. **`clear_all_info`'s zeroing shape.** The ROM unrolls the `stats_info` clear
   into 42 stores per 0xe0 slab, looped six times (`.text:0x2d4c..0x2e0c`). The
   same clang here folds the equivalent per-field `atomic_set`/`atomic64_set`
   sequence into a different shape (83 instructions / 332 bytes vs the ROM's
   136 / 544). Every store, width and bound is identical; this is a
   compiler-shape divergence, not lost logic. Recorded, not hidden.
3. **`lock_stats_rclear_show` (868 -> 520 bytes) and `top_stats_show`
   (1276 -> 1056 bytes).** The string table, call graph and output fields are
   recovered (the `\t%-12s...` headers, the `sprint_symbol` trace dump, the
   `compare_cnt` sort invocation), but the ROM interleaves extra
   `snprintf`/`sprint_symbol` work that the reconstructed control flow does not
   force into the same number of basic blocks. Semantics recovered; byte shape
   not matched.
4. **`handle_wait_stats` call agreement 0.60.** Both copies reach
   `track_stat_update`, `gen_insert_fatal_info`, `gen_top_node`,
   `hash_insert_node` and print the two `pr_err` messages; in the rebuilt image
   two `pr_err` call sites collapse to one, which the call-jaccard counts as a
   mismatch.
5. **`fatal_record_mode`'s meaning.** It is a `static int` initialised to 1,
   and the only behavioural branch recovered is `== 2` forcing the fatal-record
   eviction path to reject instead of evict (`.text:0x2bf4`). Nothing writes it
   in this module and no procfs file exposes it, so its intended values beyond
   "2 means reject" are unknown.
6. **`func_str[]` membership in `.rodata+0x3e8`.** The 7-entry table is
   partially decoded: `[0]="__mutex_lock_slowpath"`, `[1]="down_read"`,
   `[3]="rwsem_down_write_slowpath"`, `[6]="futex_wait"`, with the entry at
   `+0x400` repeating an earlier value. The remaining slots' strings could not
   be tied to individual entries with certainty because the table is addressed
   through a `%s` in the fatal dump, whose per-type index is data-dependent.
7. ~~CRC equality for the 70 vmlinux/tracepoint imports — UNVERIFIED.~~
   **RESOLVED (re-verification round, 2026-11-24): 77/77 verified** — see
   "CRC re-verification" at the end of this file. The earlier caveat applied to
   the `/work/common` build; rebuilding against `/work/mz-6125` establishes
   equality for all 70 vmlinux imports as well.

## CRC caveat (applies to both samples)

`p2c_compare_module.py` derives import CRCs from `__crc_*` symbols, which do not
exist in modern `.ko` images, so it reports `import_crc = 0` on **both** sides
and the CRC comparison is blind. The real CRCs are 64-byte entries
(`u64 crc` + `char name[56]`) in `__versions`. The ROM's 77 entries were dumped.
The seven that this module needs from `mz_vip_task.ko` were turned into a
`Module.symvers` so modpost would accept the build:

| symbol | CRC |
|---|---|
| `test_task_vip` | `0xb32bb95d` |
| `test_task_static_vip` | `0x71432700` |
| `test_inherit_vip` | `0xceef7781` |
| `test_set_inherit_vip` | `0xa9964180` |
| `get_vip_state_type` | `0x8812edc6` |
| `set_inherit_vip` | `0x068d3ab5` |
| `unset_inherit_vip_value` | `0xa5028d7a` |

For the other 70 imports the earlier build used `/work/common`'s own
`Module.symvers`, whose CRCs come from the ACK tree rather than from the
device's kernel, so equality was not established at that time.

### CRC re-verification against the ROM kernel (2026-11-24)

The module was rebuilt against **`/work/mz-6125`** — the Meizu 6.1.25 baseline
whose `vmlinux.symvers` has 6 464 exports — and all 77 `__versions` entries were
compared (`scripts/p2c/ver_check.py`):

| group | count | truth source | result |
|---|---|---|---|
| vmlinux imports | **70** | `/work/mz-6125/vmlinux.symvers` | **70/70 match**, 0 mismatch |
| `mz_vip_task` imports | **7** | ROM `vip.ko` `__kcrctab` | **7/7 match**, 0 mismatch |
| **total** | **77** | | **77/77 = 100 %, 0 mismatch, 0 unverified** |

Denominator is 77 = `__versions` size / 64. `p2c_compare_module.py` reports 76
because it builds the import set from undefined `.symtab` entries; `__versions`
is authoritative.

Rebuild command (supersedes the one below):

```
export PATH=/work/toolchain/bin:$PATH
make -C /work/mz-6125 M=<dir> ARCH=arm64 LLVM=1 LLVM_IAS=1 \
     KBUILD_EXTRA_SYMBOLS=/work/ges/vip.symvers modules
```

`vip.symvers` was produced by `scripts/p2c/mksymvers.py` from `rom_vip.ko`'s own
`__ksymtab_*`/`__kcrctab_*` pairs, so the CRCs are the vendor's.

Byte-level re-check on the mz-6125 build: 75/75 functions present, 29/75
byte-identical, 38/75 with identical `st_size`, per-function structural mean
0.9706 (median 1.000, min 0.744).

## Build

```
make -C /work/common M=<dir> ARCH=arm64 LLVM=1 LLVM_IAS=1 \
     KBUILD_EXTRA_SYMBOLS=/work/syms/Module.symvers.vip modules
```

`KBUILD_EXTRA_SYMBOLS` is required only because the seven `mz_vip_task.ko`
exports have no provider in this tree; the `Module.symvers` supplied was
generated from the ROM's own `__versions` CRCs (above). Zero compilation errors,
zero warnings. The only modpost complaints before the extra symbols were added
were exactly those seven `undefined!` lines, which is the correct behaviour for
a module that genuinely depends on another vendor module.