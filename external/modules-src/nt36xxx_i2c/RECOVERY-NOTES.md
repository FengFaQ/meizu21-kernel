# nt36xxx_i2c — 还原说明（Novatek NT36xxx I2C 触摸驱动）

ROM 目标：`vendor_dlkm/nt36xxx-i2c.ko`（M2461, SM8650, 6.1.25）
产物：`nt36xxx-i2c.ko`，231,856 B（与 ROM **同尺寸**），sha256 `0189e1a8…`（完整值见 `07-verify/REBUILD-nt36xxx_i2c.md`）
源基座：`/work/vendor/vendor_qcom_opensource_touch-drivers/nt36xxx`（容器内 QTI `touch-drivers`，HEAD `9ff7d02`）— 即 ROM 自己的 vendor 源，**只改 2 个文件**。

## 指标

| 项 | ROM | BUILD |
|---|---|---|
| 导出（`__ksymtab`） | 0 | 0（模块根本没有 `__ksymtab`） |
| 导入（`__versions` 条目） | 75 | 75，名 75/75，名+CRC **74/75** |
| 函数 | 71（38 GLOBAL + 33 LOCAL） | 71/71 尺寸一致，**71/71 逐字节一致**，kCFI type-id 71/71 |
| 节 | 46 个具名节 | **42/46 逐字节一致** |
| `.ko` | 231,856 B | 231,856 B，差异字节 766/231,856 = 0.33% |

唯二实质差异：`__versions` 里 1 条 CRC（`panel_event_notifier_register`，内核侧既有漂移）、`__symtab/__strtab` 里 4 个 `__UNIQUE_ID_*` 名相差 +2；`__note.gnu.build-id` 与 `.symtab/.strtab` 只有这些内容不同。

## 对 vendor 源的两处改动（其余 5 文件逐字节未改）

1. `nt36xxx_fw_update.c`：删除 `Boot_Update_Firmware()` 开头的
   ```c
   if (ts->nvt_pid == 0x5B0B) { NVT_ERR("Skip Firmware Update\n"); return; }
   ```
   证据：ROM 的 `.rodata.str1.1` 是这条字符串的**子集**（唯一差集就是它，33 B = 32 字符 + NUL），且 ROM 的 `Boot_Update_Firmware` 比 vendor 源少 56 B 的 `_printk` 错误路径。删除后该函数与 ROM 逐字节一致。

2. `nt36xxx.c`：删除 `#ifdef CONFIG_TOUCHSCREEN_NT36XXX_LATE_EN` 的 late-init 定义块（36 行）和 `nvt_ts_probe` 末尾的 3 行调用块；原位置留 2 行注释。
   证据（不是猜的）：
   - `.text` 里所有 `NVT_LOG/NVT_ERR` 的 `__LINE__` 立即数在 vendor 源下比 ROM **大 34**（probe 体）到 **37**（probe 之后全部）；删掉这两个块后差值变成 **+2**，去掉 2 行后为 **0**。
   - 该块受 `CONFIG_TOUCHSCREEN_NT36XXX_LATE_EN` 保护，本内核 config 未定义 → 不产码；ROM 也没有 `kthread_run` 导入、没有 `nvt_ts_late_init*` 符号，故"块不在源文件里"与"块在但未编译"在代码上等价，只能靠行号区分 —— 行号给出的答案是**块不在 stock 源里**。
   - 剩下的 2 行本身不产码，内容不可从二进制恢复；用 2 行注释补足行数，使 71 个函数的 `__LINE__` 立即数全部命中 ROM。这是唯一一处"内容未知、仅按行数还原"的写法。

## 构建要点（改了就回不去）

- **相对路径 + 子目录**：stock `.ko` 的 `.rodata.str` 里写死 `../vendor/qcom/opensource/touch-drivers/nt36xxx/nt36xxx.c`（`field "ts->xbuf" at …:222` 的 fortify 报文）。必须用 `make -C /work/mz-6125 M=../vendor/qcom/opensource/touch-drivers`，源码放在 `nt36xxx/` 子目录，才能复现该串。
- **目标文件顺序**：`nt36xxx_ext_proc.o, nt36xxx_fw_update.o, nt36xxx_mp_ctrlram.o, nt36xxx.o`。顺序错了 `.text/.data/.rodata` 全乱且 `.data` 尺寸差 2 B（形态：stock `.text` 首符号是 `nvt_change_mode`/`c_start`、`.data` 首符号 `Y_Channel`、`.rodata` 首符号 `nvt_fw_version_seq_ops`）。
- **vendor Kbuild 的 `-include` 只用 `nt36xxx.h`**：`nt36xxx_mem_map.h` / `nt36xxx_mp_ctrlram.h` 无 include guard，`nt36xxx.h` 自己会 `#include "nt36xxx_mem_map.h"`、`nt36xxx_mp_ctrlram.c` 自己会 include 后者，照抄 vendor 的三条 `-include` 会 redefinition 编译失败。
- **BTF / 调试信息**：stock `.ko` 既无 `.BTF` 也无 `.debug_*`，且 `.symtab` 无 `STT_FILE` 项 —— 是"带 `-g` 链接 + install 时 strip"的形态。因此命令行只关 `CONFIG_DEBUG_INFO_BTF_MODULES=`（不动 `.config`），链接后 `llvm-strip --strip-debug`；这样 `.rela.*`（符号下标相关）也一起对上了。
- 未改内核树任何文件；只用 `M=` 构建，`/work/mz-6125/Module.symvers`、`.config` 未动。

## 未解 / 已知差异

- `panel_event_notifier_register` CRC：ROM `0xe139bf3f`，本树 `0x1804fbad`。该符号由内核 `drivers/soc/qcom/panel_event_notifier` 导出，属**内核侧既有漂移**（与 `07-verify/REBUILD-goodix-private-exports.md` §8.2 同一现象），不在本模块职责内，且不允许改内核侧。
- `.symtab/.strtab`：4 个 `__UNIQUE_ID_{init_module,cleanup_module,description,license}` 名相差 +2（`__COUNTER__` 基准偏移），不影响任何可加载节。
- `.note.gnu.build-id`：由链接内容哈希得出，随上述差异必然不同。
