# goodix_ts — 还原说明（Meizu M2461 Goodix Berlin 触摸驱动）

ROM 目标：`vendor_dlkm/goodix_ts.ko`（M2461, SM8650, 6.1.25）
ROM 指纹：392,360 B，sha256 `b307c548…`，MD5 `fd03a430…`（旧报告 §0 写的 "sha256 fd03a430…" 实为 MD5）
产物：`goodix_ts.ko`，368,032 B，sha256 `988ee41058b22fa111d29a65e8a3908e6fddd7d8715b0bfc383d8090325e82`
源基座：`/work/vendor/vendor_qcom_opensource_touch-drivers`（容器内 QTI `touch-drivers`，HEAD `9ff7d02`）
构建：`06-build/BUILD-SCRIPTS/goodix_ts.sh`（在 `/work/mz-6125` HEAD `e3874b633` 的内核头上重编）

本目录是**已改动后**的最终源码（11 个 goodix `.c` + 2 个 `.h` + 3 个 qts 文件 + Kbuild + 2 个
本机 config，共 19 个），改动相对 vendor HEAD 只有 5 个文件（`git diff --stat` = +201/−97），补丁见
`03-vendor/patches/0005-touch-goodix-meizu-exports.patch`（`git apply --check` 通过）。

## 指标（详见 `07-verify/REBUILD-goodix_ts.md`）

| 项 | ROM | BUILD | 分母 |
|---|---|---|---|
| 导出名 | 3 | 3（0 缺 0 多） | 3/3 |
| 导出 CRC | 3 | 1（qts 7d6e7e0b；gesture/FOD 不符） | 1/3 |
| 导入名+CRC | 161 | 共同 145 全一致，缺 16，多 22 | 145/145 共同 · 145/161 ROM |
| `SHF_ALLOC` 非空节 | 29 | 12 同 / 17 异 | 12/29 |
| 函数逐字节 | 182 | 49 个 / 13,552 B；尺寸合计 93,328/100,036 B = 13.55% | 49 字节一致；49 尺寸异 + 58 同尺寸异 |
| 可加载映像 | 182,642 B | 170,101 B，差异 164,154 B | — |

关键点：**导入 CRC 已 100% 对齐**（`panel_event_notifier_register` = `0xe139bf3f`，旧头构建是
`0x1804fbad`，ROM 也是 `0xe139bf3f`）。剩余残差是 ROM 里其它 Meizu 私有功能
（m2481/充电/FOD/gesture sysfs 等）与 `struct goodix_ts_core` 版本差，不在本次导出范围。

## 对 vendor 源的改动（5 文件）

1. `goodix_berlin_driver/goodix_ts_core.c`：+`<linux/delay.h>`；按 ROM 位置/字符串/命令包新增
   `goodix_gesture_function`（导出）、`goodix_FOD_function`（导出）、`goodix_charge_function`（不导出，ROM 也未导出）。
2. `Kbuild`：`goodix_ts-y` 增加 `./qts/qts_core.o`；不再单独产 `qts.ko`（ROM 的 vendor_dlkm 无 qts.ko，
   `qts_client_register` 由 goodix_ts.ko 导出）。
3. `qts/qts_core.c`、`qts/qts_core.h`、`qts/qts_core_common.h`：恢复为 QTI 2022–2023 版
   （13 回调的 `struct qts_vendor_data`，0x90 B），使 `qts_client_register` 的尺寸 2768 B 与 CRC
   `0x7d6e7e0b` 同时命中 ROM。

原型与语义证据（kCFI type-id、命令包、日志字符串、跳转表、`hw_ops` 偏移、genksyms 归因实验）
见 `07-verify/REBUILD-goodix-private-exports.md` §1–§6，本次未改源码。

## 构建要点（改了就回不去）

- **构建目录固定为** `/work/vendor/vendor_qcom_opensource_touch-drivers`：Kbuild 通过 `TOUCH_ROOT`
  取 `config/gki_pineappletouch.conf` 与 `qts/*.h`，对象路径是 `./goodix_berlin_driver/*.o`。
- **配置门控**：`CONFIG_MSM_TOUCH`/`CONFIG_TOUCHSCREEN_GOODIX_BRL`/`CONFIG_QTS_ENABLE` 不在内核
  `.config` 里，由 `config/gki_pineappletouch.conf` 提供，而它只在 `CONFIG_ARCH_VOLCANO=y`（SM8650）
  时被 Kbuild include。脚本只**断言**内核 `.config` 有该行，不在命令行覆盖配置。
- **导入 CRC 来自内核 `Module.symvers`**，由 `include/linux/soc/qcom/panel_event_notifier.h`
  （内核 `e3874b633`）决定。脚本不碰内核树、不伪造 CRC。
- **strip**：stock 无 `.BTF`/`.debug_*`（装库时 strip）。本构建命令行关
  `CONFIG_DEBUG_INFO_BTF_MODULES=`（不改 `.config`），链接后 `llvm-strip --strip-debug`。
  Module BTF 每次生成不稳定（两次未 strip 构建 `.BTF` 有 21,941/28,692 B 不同），strip 后
  **artifact sha256 可复现**（连续 3 次 `988ee410…`），且所有 `SHF_ALLOC` 节逐字节不变。
- 未改内核树任何受版本控制文件；`/work/mz-6125` `git status` 干净，`Module.symvers`/`.config` 未动。

## 未解 / 已知差异

- U-GX-1：`goodix_gesture_function` CRC ROM `b3680639` / BUILD `079c8d5e`；
  `goodix_FOD_function` ROM `39d6ebcb` / BUILD `d9e9ce22`。根因是 genksyms 递归包含头文件里的
  `struct goodix_ts_core` 类型图，ROM 该结构在 `tui_transition_lock` 前比本树大 0x1e8
  （ROM `0x688` vs 本树 `0x4a0`）。函数体本身 624/624、340/340 B 且逐字节一致；未改类型迎合 CRC。
- U-GX-2：`goodix_charge_function` 越界比较 ROM `cmp #0x13` vs BUILD `#0x12`（type 20 两侧都返回 0，行为等价）。
- U-GX-3：`qts_panel_notifier_callback` ROM 192 / BUILD 184 B（非导出链，版本漂移）。
- U-GX-4：`goodix_ts_fill_qts_vendor_data` ROM 388 / BUILD 384 B。
- U-GX-5：16 条 ROM 导入仍缺（`FOD_switch_enable`、`mz_gesture_report`、`meizu_sysfslink_register_name`、
  `register_mpower_notifier` 等），属其它 Meizu 私有模块/核心补丁。
- U-GX-6：ROM 的 `.rodata.str1.1` 里 fortify 报文写死
  `../vendor/qcom/opensource/touch-drivers/goodix_berlin_driver_v1_3_3/goodix_ts_inspect.c`；
  本构建嵌的是绝对路径（`/work/vendor/.../goodix_berlin_driver/`）。只是字符串残差，不影响加载；
  未为此搬目录/改源码。
