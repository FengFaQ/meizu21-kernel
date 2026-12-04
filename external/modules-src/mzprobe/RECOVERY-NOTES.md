# mzprobe.ko — 反汇编重建记录

> 生成: 2026-11-25 | 状态：**BUILD-COMPLETE / ABI-EXACT / 指令级等价（173/173 条指令一致）**
> ROM 参照（只读）：`/Volumes/机械/设备树/reverse/extracted/vendor_ramdisk_full/lib/modules/mzprobe.ko`
> 12,544 B，sha256 `a08de40d6ce5915bc478d394f7c96576bf26fecba8ee72c7b4ec87040811df05`
> 同一文件未出现在 `vendor_dlkm/`，只在 ramdisk 中（DB instance 路径唯一）。

## 0. 一句话结论

`mzprobe` 是一个无 init/exit 的纯导出库：`lookup_name` / `lookup_function`
通过临时注册 kprobe 读取 `kp.addr`，把任意内核符号解析成地址；`lookup_function`
优先解析 `<name>.cfi_jt`（arm64 kCFI 跳板），失败再回退到 `<name>`。

重建结果：

| 指标 | ROM | BUILD | 结论 |
|---|---|---|---|
| `.text` 字节 | 596 | 596 | 相同 |
| 函数数 | 3 | 3 | 相同 |
| 导出 | 2 | 2 | **CRC 2/2 位级一致** |
| 导入 | 9 | 9 | **9/9 一致，缺 0** |
| `lookup_name` 尺寸 | 152 | 152 | 相同 |
| `lookup_function` 尺寸 | 424 | 424 | 相同 |
| `mzprobe_kp_pre_handler` 尺寸 | 8 | 8 | 相同 |
| 指令序列 | 173 条 | 173 条 | **逐条一致**（仅静态函数放置位置差 12 B） |
| `.text` sha256 | `84fde59a…` | `764bb614…` | 不同：内部函数位置导致 pc 相对编码不同，见 §5 |

## 1. 证据基座

| 项 | 值 |
|---|---|
| ROM | `vendor_ramdisk_full/lib/modules/mzprobe.ko`（12,544 B） |
| 反汇编 | `llvm-objdump -dr --no-show-raw-insn`（容器 `/work/toolchain/bin/llvm-objdump`，LLVM 17.0.2 r487747c） |
| `.BTF` | 163 B，split BTF；用 `01-evidence/vmlinux.btf` 作 base 解析出 5 个本地类型 |
| `.symtab` | 62 项 |
| `__versions` | 576 B = 9 × 64（`struct modversion_info`） |
| `.modinfo` | `author=chenyuwen1@meizu.com` `license=GPL` `name=mzprobe` `intree=Y` `depends=` |
| vermagic | `6.1.25 SMP preempt mod_unload modversions aarch64` |
| 源码 | 无（`/work/vendor` 与项目内均无 `mzprobe` 源文件；见 LIST 扫描） |

## 2. 符号清单

### 2.1 定义的函数（.text 偏移 / 尺寸 / 绑定）

| 符号 | .text | size | bind | 说明 |
|---|---:|---:|---|---|
| `mzprobe_lookup_name` | 0x004 | 0x098 (152) | GLOBAL | 导出，CRC `7b24a04a` |
| `mzprobe_kp_pre_handler` | 0x0a0 | 0x008 (8) | LOCAL | static，`mov w0,wzr; ret` |
| `mzprobe_lookup_function` | 0x0ac | 0x1a8 (424) | GLOBAL | 导出，CRC `a6c42753` |

无 `init_module` / `cleanup_module`：模块加载时不做任何事，只注册导出。

### 2.2 kCFI type-id（`$d.N` 4 字节哈希）

| 函数前 | 值 | 原型 |
|---|---|---|
| `mzprobe_lookup_name` | `0xaa7e236f` | `unsigned long (const char *)` |
| `mzprobe_kp_pre_handler` | `0xa6be5dd9` | `int (struct kprobe *, struct pt_regs *)` |
| `mzprobe_lookup_function` | `0xaa7e236f` | `unsigned long (const char *)` |

两个导出哈希相同（同原型），pre_handler 不同——与 BTF 的 FUNC_PROTO 完全吻合。

### 2.3 导出（`__ksymtab`，非 GPL）

| 符号 | CRC | 依据 |
|---|---|---|
| `mzprobe_lookup_name` | `7b24a04a` | `__kcrctab+0x4` |
| `mzprobe_lookup_function` | `a6c42753` | `__kcrctab+0x0` |

### 2.4 导入（`__versions`，9 条，ROM 与 BUILT 全部一致）

```
eb233a45 __kmalloc          0472cf3b register_kprobe
c2c193d2 __stack_chk_fail   eb78b1ed unregister_kprobe
92997ed8 _printk            656e4a6e snprintf
037a0cba kfree              98cf60b3 strlen
ea759d7f module_layout
```

## 3. 逐函数语义（指令地址 → C）

### 3.1 `mzprobe_lookup_name`（0x004，152 B）

```
0x1c/0x20  adrp/add x9, mzprobe_kp_pre_handler   // kp.pre_handler = fn
0x2c       stp x0, xzr, [sp,#0x38]              // kp.symbol_name = name
0x30       add x0, sp, #8                       // &kp
0x50       bl register_kprobe
0x54       tbnz w0,#31 -> 0x68                  // if (register_kprobe(&kp) < 0) return 0
0x5c       ldr x19,[sp,#0x30]                   // addr = kp.addr
0x60       bl unregister_kprobe
0x80       mov x0, x19                          // return addr
```

`struct kprobe` 在栈上整体清零（8 个 `stp xzr,xzr`，128 B），只有
`symbol_name`（+0x30）与 `pre_handler`（+0x40）被写入。`register_kprobe()`
把 kallsyms 解析结果写回 `kp.addr`（+0x28）。

### 3.2 `mzprobe_kp_pre_handler`（0x0a0，8 B）

```
mov w0, wzr; ret        // return 0，让被探测指令继续执行
```

### 3.3 `mzprobe_lookup_function`（0x0ac，424 B）

```
0xe8  bl strlen                       // len = strlen(name)
0xf0  add x22, x0, #9                 // size = len + 9（7 字符后缀 + NUL + 1 空余）
0xf4  cmp x22, #0x41 ; b.lo stack     // if (size > 64) heap
0x104 bl __kmalloc(size, GFP_KERNEL=0xcc0)
0x144 bl snprintf(p, size, "%s%s", name, ".cfi_jt")
0x148 cmp x22, w0, sxtw ; b.ls err    // if ((size_t)snprintf(...) >= size) -> pr_err
0x150 add x8, x21, #8
0x154 tbnz x8,#63 -> brk              // UBSAN 动态边界检查（见 §5）
0x158 cmp x23, x8 ; b.ls -> brk
0x16c strb wzr, [x19,x8]              // p[len+8] = '\0'（p[size-1]）
0x190 bl register_kprobe              // 第一次：p = "<name>.cfi_jt"
0x1a4 cbnz x21 -> done                // addr 非 0 则结束
0x1cc bl register_kprobe              // 第二次：name（裸符号名）
0x1e8 若 p != buf -> kfree
```

字符串证据（`.rodata.str1.1`）：

| 偏移 | 内容 | 用途 |
|---|---|---|
| 0x00 | `\x013%s: alloc memory failed.\n` | `pr_err`（KERN_ERR） |
| 0x1c | `mzprobe_lookup_function` | `__func__` |
| 0x34 | `\x013%s: snprintf failed.\n` | `pr_err` |
| 0x4c | `%s%s` | snprintf 格式 |
| 0x51 | `.cfi_jt` | 后缀（7 字符） |

> `size = len + 9` 而字符串实际只需 `len + 8`：ROM 在 0xe4 明确 `add x22,x0,#9`，
> 并在 0x150 写入 `p[len+8]`（最后一个字节）。源码里对应
> `size = len + sizeof(".cfi_jt") + 1; p[size-1] = 0;`。为什么多留 1 字节属于
> UNKNOWN（可能为防御性写法），但二进制行为一致。

## 4. 构建与验证

### 4.1 构建（容器 `mz21-ack1`，flock 串行）

```bash
docker cp 05-modules/mzprobe/{mzprobe.c,Kbuild} mz21-ack1:/work/vendor/mzprobe_src/
docker exec mz21-ack1 sh -c 'flock /tmp/kbuild.lock -c "export PATH=/work/toolchain/bin:\$PATH; \
  cd /work/mz-6125 && make ARCH=arm64 LLVM=1 LLVM_IAS=1 -j2 \
  M=../vendor/mzprobe_src CONFIG_ARCH_VOLCANO= modules > /tmp/mzprobe.log 2>&1"'
```

结果：**EXIT=0**，modpost 通过，BTF 生成；无 warning。

### 4.2 ABI 验证（`scripts/ko_info.py --diff`）

```
### exports (name+CRC): ROM=2 BUILD=2 一致=2 不符=0 缺=0 多=0
### imports (name+CRC): ROM=9 BUILD=9 一致=9 不符=0 缺=0 多=0
### global funcs: ROM=2 BUILD=2
  mzprobe_lookup_function: ROM=424 BUILD=424
  mzprobe_lookup_name: ROM=152 BUILD=152
### static funcs: ROM=1 BUILD=1
```

### 4.3 体积差异

ROM `.ko` 12,544 B；BUILD `.ko` 142,904 B。差值是 **DWARF**（`.debug_info`
38,645 B、`.debug_str` 23,022 B 等）——本内核树 `CONFIG_DEBUG_INFO=y`，
原厂发布前 strip 掉了；`.text`、`.BTF`（163 B）、`.modinfo`、`__versions`
等功能节一致。不执行 `strip`，因为调试信息不影响装载/ABI。

## 5. 重要方法学修正：UBSAN 不是"关的"

任务沿用的假设是：`304 个 vendor 模块 0 个导入 __ubsan_handle_*` ⇒ vendor
构建关闭 UBSAN。**这个推理在本内核上不成立**：

- `01-evidence/m2461_stock.config` 有 `CONFIG_UBSAN=y`、`CONFIG_UBSAN_TRAP=y`、
  `CONFIG_UBSAN_BOUNDS=y`、`CONFIG_UBSAN_LOCAL_BOUNDS=y`。
- 在 `UBSAN_TRAP=y` 下，边界检查被编译成**内联 `brk #1`**，不产生任何
  `__ubsan_handle_*` 导入。所以"没有 handler 导入"不能证明 UBSAN 关闭。
- 直接证据：ROM `mzprobe_lookup_function` 在 0x150–0x15c / 0x24c 就是
  动态边界检查 + `brk #1`。

实测对照（同一份源码）：

| Kbuild | `lookup_function` 尺寸 | 与 ROM |
|---|---:|---|
| `UBSAN_SANITIZE := n` | 392 | 少 32 B（缺 8 条边界/trap 指令） |
| `UBSAN_SANITIZE := y` | **424** | **相同** |

因此本模块的 Kbuild **保留 UBSAN**（`UBSAN_SANITIZE_mzprobe.o := y`），
并把 `:= n` 作为注释保留。这不影响导出 CRC / 导入，但影响函数体尺寸。
**后续模块应逐模块判断**：看 ROM 里有没有内联 `brk #1`，而不是数
`__ubsan_handle_*` 导入。这一点与 `POC-FINAL-REPORT.md` 的旧结论冲突，
建议在总报告中更正。

## 6. 指令级一致性

`llvm-objdump -dr --no-show-raw-insn` 逐函数对比（去除地址）：

| 函数 | ROM 指令 | BUILD 指令 | 差异 |
|---|---:|---:|---|
| `mzprobe_lookup_name` | 43 | 43 | 仅 `pre_handler` 重定位目标不同 |
| `mzprobe_kp_pre_handler` | 2 | 2 | 无 |
| `mzprobe_lookup_function` | 128 | 128 | 仅 pc 相对分支/重定位偏移不同 |
| **合计** | **173** | **173** | **0 条助记符差异** |

唯一结构差异：ROM 把 static 的 `mzprobe_kp_pre_handler` 放在
`lookup_name` 与 `lookup_function` 之间（0xa0），本构建把它放在
`lookup_function` 之后（0x24c），导致后续所有 pc 相对编码整体平移 0x0c，
`.text` sha256 因此不同。函数体本身逐字节等价（同一指令、同一立即数）。

## 7. UNKNOWN

1. **静态函数放置顺序**：为什么同一 clang 17.0.2 下本构建把 internal 函数放
   末尾、原厂放中间——未复现。可能与原厂 LTO/ThinLTO 或不同编译单元有关。
   （不影响 ABI/行为；仅 `.text` 哈希。）
2. **`size = len + 9` 的 +1**：反汇编确定，源码意图未知（防御性空余？）。
3. **snprintf 失败路径不 `kfree`**：ROM 0x230 分支直接进 canary 尾声，
   堆路径会泄漏。概率不可达（size 由 strlen 精确计算），本重建照抄，
   未按"更正确"方式修复。
4. **UBSAN 是否逐模块开启**：本模块证据明确；其它 55 个模块未逐一验证，
   不能把本结论直接外推。
5. **`.text` sha256 未对齐**：原因是 §6 的放置差异，**不是**指令或逻辑差异；
   若验收要求 `.text` 位级一致，需要控制目标文件/链接顺序，本样本未做。
6. **函数名顺序 → 源码原文顺序**：`lookup_name` 先于 `lookup_function`，
   `pre_handler` 居中，是按反汇编推断，非源码证据。
