# meizu21-kernel

> **语言 / Language**: [简体中文](#简体中文) · [English](#english)（中文为首选语言 / Chinese primary）

---

## 简体中文

**魅族 21（M2461 / Qualcomm SM8650 / Flyme 12.6.0 + 12.7 / Linux 6.1.25 / Android 14 GKI）** 开源内核与外部驱动模块可复现源码仓库。

本仓库**仅包含纯源码、设备树、补丁、自动化冷构建脚本与审计文档**，不分发预编译二进制、刷机镜像或原厂私钥签名，供开发者在纯离线环境下完整复现、审计和二次开发。

### 适用版本（Flyme 12.6.0 / 12.7）

**基线 12.6.0，已扩展 12.7**：12.7 的 boot 结构与 12.6 一致（GKI boot 分区只装内核 Image，`ramdisk_size = 0`，ramdisk 在 `init_boot` / `vendor_boot`），因此 AnyKernel3 的 `split_boot` + `flash_boot`（无 ramdisk 检查）内核替换方案**无需改动**；12.7 的差异集中在 `vendor_boot` 的 DTB 段与 `dtbo` 的 overlay 集合。

| 项目 | Flyme 12.6.0 | Flyme 12.7 | 对本仓库的影响 |
| --- | --- | --- | --- |
| `boot.img` | 100,663,296 B · header v4 · `kernel_size` 33,892,864 · `ramdisk_size` 0 | 100,663,296 B · header v4 · `kernel_size` 33,892,864 · `ramdisk_size` 0（内核段 sha256 `baa93824…e368`） | **不变**：AK3 打包与刷写流程原样可用 |
| `vendor_boot` DTB 段 | 单个 FDT（Pineapple v2 基础树） | **两个 FDT 顺序拼接**：`587,384` B（Pineapple SoC）+ `584,065` B（Pineapple v2 SoC），合计 1,171,449 B | 运行时树需从 FDT#2 起重建，见 `dt/12.7/` |
| `dtbo.img` | 本机型 overlay | 25,165,824 B · **40 条** overlay，混入 M2469（`board-id 0x2`）/ M2481（`0x1`）/ EVB（`0x3`）机型 | 必须按 `meizu,board-id` 首元素 `0x0` + v2 stepping 过滤 |
| `init_boot` / `recovery` | — | 8,388,608 B（`ramdisk_size` 2,131,370）/ 104,857,600 B（`ramdisk_size` 17,294,032） | 与 `BoardConfig.mk` 分区尺寸完全吻合，无需调整 |
| 运行时设备树 | `dt/m2461-flyme12.6-v2.dts`（899,323 B DTB 逐字节基线） | `dt/12.7/m2461-flyme12.7-v2.dts`（4,978 节点）；**CI 实测编译产物 899,350 B / `a444366a…68d0`，10 项结构断言全 PASS** | 12.7 不逐字节比对，原因见下 |

需要特别说明：**12.7 的 dtb 段不是合并后的运行时树**，它是两个基础 FDT 的原始拼接（1,171,449 B），不能与 12.6 的 899,323 B 运行时 DTB 逐字节对比。完整差异清单、验证状态与差异清单见 [docs/Flyme12.7-适配说明.md](docs/Flyme12.7-适配说明.md) 与 [dt/12.7/DIFF-12.6-12.7.md](dt/12.7/DIFF-12.6-12.7.md)。

> **12.7 DTB 的两个数字，不要混用**：`900,221 B` / `79c90b6c…a7ba` 是本仓库**自带简化序列化器**（`dt/12.7/tools/fdtwrite.py`，不做字符串表去重）的输出，仅用于本机自校验；`899,350 B` / `a444366a27f51691a277f989c67f54581d8bda54145518d92bac50f89b3d68d0` 才是**内核自带 DTC 1.6.1-g0a3a9d34** 真实编译的产物，是唯一权威值。两者结构完全一致，仅差 871 B，成因是字符串表去重策略。实测出处：CI run `47586563807` / job「编译并校验 DTB (12.7 结构断言)」，产物落 `ci-artifacts` 分支 `03-dtb-12.7/47586563807-success/`。该 job 的验收方式是**结构断言（只提示、不判失败）**，刻意不把字节数硬编码进 CI，以免 dtc 升级后误报。

> 实测数据口径：下文与 [docs/VERIFICATION-486-SUMMARY.md](docs/VERIFICATION-486-SUMMARY.md) 中的 **471/471 模块加载、`13.81s` 开机完成**等真机数据均来自 **Flyme 12.6.0.0A** 的实刷测试，是当前唯一的真机验收基线；12.7 侧目前完成的是设备树重建 + **CI 结构断言已通过**，**尚未进行 12.7 真机实刷复测**。

> **当前里程碑状态**
> - **内核主仓**：完整 Linux 6.1.25 GKI 树内内核源码（`kernel/src/`，75,288 文件，来源提交 `a13b69fc2cf4`，树 `09599193ebff`），已合入高通时钟 PLL、TLMM pinctrl、`qcom-reboot-reason` 及经真机实测的开机性能优化修复（UART 默认关闭 `/proc/uart_printk` + `cpufreq_powersave` `+1 GHz` 保频）。
> - **外部模块源码**：`external/` 共 22 个目录、9,683 个脱敏源码文件，覆盖全部 **149 / 149** 外部驱动模块（已合入全部 10 项原厂等效补丁与 I4 工作区增量补丁，472 原厂模块逐函数对照达成 **447 / 472 = 94.7%** 高度一致）。
> - **零缓存冷构建与 486 模块 ABI 闭环**：337 树内 + 149 外部 = **486 / 486** 合法 AArch64 ELF，**472 / 472** 原厂模块名覆盖，**6,501 / 6,501** 原厂 GKI 导出零差异，**26,520 / 26,520** `__versions` 导入 0 缺失、0 失配（3,024 条同批内部依赖边 100% 闭环）。
> - **真机实测（魅族 21 / Flyme 12.6.0.0A / 未禁用 AVB）**：实刷自编 `boot.img`（`enforcing` 保持开启），**471 / 471** 原厂模块零报错加载，开机完成耗时 **`13.81s`**（官方原版基准 `14.22s`），开机动画结束进桌面 **`13.38s`**（官方 `13.74s`），Wi-Fi / 蓝牙 / 触控 / 音频 / 相机 / 超声波指纹 / 线性马达 / 充电与温控全部正常在线。
> - **Flyme 12.7 设备树适配（已在 CI 通过）**：按 12.7 原厂 `vendor_boot` / `dtbo` 重建运行时设备树（`dt/12.7/`，4,978 节点 / 24,245 属性 / 2,119 `__symbols__`）。CI run `47586563807` 于 2026-12-06T00:14:01Z 全绿，**10 项结构断言全 PASS**：FDT magic `d00dfeed`、version 17、根 model 含 Pineapple v2、根 compatible 含 `qcom,pineapple`、`qcom,msm-id` `<0x22d 0x20000>`、`meizu,board-id` 首元素 `0x0`、三个魅族板级节点（`qcom,mdss_dsi_meizu_amoled_m2461_cmd`、`meizu,debug-vendor-hooks`、`qcom,meizu-stub-codec`）、**1,998 个 phandle 无重复**、悬空 152 处**恰好等于原厂基线 152**（未增加）。编译产物 899,350 B / `a444366a…68d0`（内核自带 DTC 1.6.1-g0a3a9d34）。与 12.6 的运行时树相比 **0 增 0 删节点、0 处功能属性变化**（差异仅 47 处 phandle 重编号 + 2 处子节点顺序）。**同一 run 的 12.6 job（`145882853010`）同时 success**，899,323 B / `f5dd706d…b8d1` 逐字节基线未被破坏。

### 目录结构

| 路径 | 内容说明 | 形态 |
| --- | --- | --- |
| `kernel/src/` | 完整 Linux 6.1.25 GKI 内核源码树（75,288 文件，来源提交 `a13b69fc2cf4`，含全部树内修复与开机性能优化） | 完整源码树（请在区分大小写的 Linux 文件系统上克隆） |
| `external/` | 22 个外部模块源码目录（9,683 文件，覆盖 149/149 外部模块，0 预编译二进制、0 私有固件数组） | 纯文本源码 |
| `dt/` | `m2461-flyme12.6-v2.dts` — 12.6 重建运行时设备树 v2（脱敏重编逐字节一致，899,323 B）；`dt/12.7/` — 12.7 运行时设备树重建件与提取的原始 DTB/overlay | 纯文本 DTS（12.7 另含 `.dtb` 只读输入） |
| `patches/kernel/` | 树内归档补丁（含已合入主仓的 `0003-meizu-boot-perf-uart-and-powersave.patch` 与可选 UFS 钩子补丁 `0002-intree-meizu-hooks.patch`） | 标准统一补丁 |
| `patches/stock-parity/` | 10 项核心硬件原厂等效补丁归档（均已合入 `external/`，含 `camera` 10/10 OIS、`goodix_ts`、`leds_aw20072`、`mz_thermal_virtual`、`cs35l43_dlkm` 等） | 标准统一补丁 |
| `patches/external/` | `0001-mz-battery-soc-mapping-parity.patch`（20,005 输入零差异，已合入 `external/`） | 标准补丁 |
| `patches/external-i4/` | 2 份 I4 工作区增量补丁（已合入 `external/{graphics-kernel,video-driver}`） | 标准补丁 |
| `patches/ois-open/` | DW9784 OIS 开源解耦固件加载与 `reg_data` 模块源码（66/66 宿主单测 PASS） | GPL-2.0 源码 |
| `scripts/` | `cold-build.sh`、`build-external-149.py`、`external-build-149.tsv`、`verify-offline.sh`、`oss-hygiene-check.sh` | 构建与校验脚本 |
| `docs/` | `VERIFICATION-486-SUMMARY.md`、`PROVENANCE-EXTERNAL.md`、`QCOM-OUTLIERS-AUDIT.md`、`MSM-DRM-OEM-GAP.tsv`、`Flyme12.7-适配说明.md` | 中英双语审计与验收文档 |

### 本仓库明确不包含的内容

- 不含任何可刷写分区镜像（`boot`/`vendor_boot`/`vendor_dlkm`/`system_dlkm`/`vbmeta`/`super`）。
- 不含任何 `.ext4` 镜像及预编译 `.ko`/`.o`/`.bin`/`.elf` 二进制产物。
- 不含任何 OEM 私有签名密钥、证书库或闭源固件数组（OIS `dw9784_ois.bin`、压感 `cspress_m68fw.csf` 均解耦为运行时从 `/lib/firmware/` 加载）。
- 不含任何本机绝对路径、序列号、IMEI 或个人隐私信息。

### 已知客观边界（诚实说明）

1. **显示驱动 `msm_drm` 中的 63 项闭源 OEM xOFP 函数**：AOD / ADFR / 星光亮度 / 同步背光均在 `external/display-drivers` 内；但原厂 `msm_drm.ko` 里的屏下指纹局部/全局 HBM 高亮、PWM/DC 调光切换与 Demura 补偿（63 函数）未开源，详见 `docs/QCOM-OUTLIERS-AUDIT.md` 与 `docs/MSM-DRM-OEM-GAP.tsv`。
2. **整套模块替换约束**：自编 `boot.img`（6,501/6,501 GKI 零差异）可直接配合原厂模块正常启动并保持 AVB 开启；若同时替换外部驱动模块，因 `meizu_sys` / `qmi_helpers` 私有头文件 CRC 偏移，须将全套 486 个自编模块整体配套使用，不可单独混插原厂模块集。

### 快速上手

1. 阅读 [BUILD.md](BUILD.md) 了解零缓存冷构建步骤与离线验收流程。
2. 阅读 [kernel/README.md](kernel/README.md) 了解 `kernel/src/` 已集成的树内修复及克隆文件系统要求。
3. 阅读 [PROVENANCE.md](PROVENANCE.md) 与 [docs/PROVENANCE-EXTERNAL.md](docs/PROVENANCE-EXTERNAL.md) 了解源码出处与许可证说明。
4. 提交或发布前运行 `./scripts/oss-hygiene-check.sh --root .` 做开源合规体检。

### 许可证与免责声明

本项目整体采用 **GPL-2.0-only** 许可证（见 [LICENSE](LICENSE)）；外部模块源码各自保留其原始上游许可证（详见 `docs/PROVENANCE-EXTERNAL.md`）。本仓库不绕过 Android Verified Boot、不冒用 OEM 签名，任何编译或刷机操作均由设备所有者自行承担责任。

---

## English

Reproducible, source-only repository for the **Meizu 21 (M2461 / Qualcomm SM8650 / Flyme 12.6.0 + 12.7 / Linux 6.1.25 / Android 14 GKI)** kernel and its out-of-tree kernel modules.

This repository ships **text sources, device-tree source, patches, cold-build/verification scripts, and provenance audits only** — no flashable images, precompiled binaries, or vendor signing keys.

### Supported Versions (Flyme 12.6.0 / 12.7)

**Baseline 12.6.0, now extended to 12.7.** The 12.7 boot layout is unchanged: the GKI `boot` partition carries the kernel `Image` only (`ramdisk_size = 0`, the ramdisk lives in `init_boot` / `vendor_boot`), so the AnyKernel3 `split_boot` + `flash_boot` kernel-only replacement (no ramdisk check) needs **no change**. What did change is the `vendor_boot` DTB payload and the `dtbo` overlay set.

| Item | Flyme 12.6.0 | Flyme 12.7 | Impact on this repo |
| --- | --- | --- | --- |
| `boot.img` | 100,663,296 B · header v4 · `kernel_size` 33,892,864 · `ramdisk_size` 0 | 100,663,296 B · header v4 · `kernel_size` 33,892,864 · `ramdisk_size` 0 (kernel section sha256 `baa93824…e368`) | **None**: the AK3 packaging and flashing path is reused as-is |
| `vendor_boot` DTB payload | Single FDT (Pineapple v2 base tree) | **Two concatenated FDTs**: `587,384` B (Pineapple SoC) + `584,065` B (Pineapple v2 SoC) = 1,171,449 B | The runtime tree must be rebuilt starting from FDT#2 — see `dt/12.7/` |
| `dtbo.img` | M2461 overlays only | 25,165,824 B · **40** overlays, mixing M2469 (`board-id 0x2`), M2481 (`0x1`), and EVB (`0x3`) | Must filter on `meizu,board-id` first cell `0x0` **and** v2 stepping |
| `init_boot` / `recovery` | — | 8,388,608 B (`ramdisk_size` 2,131,370) / 104,857,600 B (`ramdisk_size` 17,294,032) | Matches `BoardConfig.mk` partition sizes exactly — no adjustment needed |
| Runtime device tree | `dt/m2461-flyme12.6-v2.dts` (899,323 B byte-exact DTB baseline) | `dt/12.7/m2461-flyme12.7-v2.dts` (4,978 nodes); **CI-verified build output 899,350 B / `a444366a…68d0`, all 10 structural assertions PASS** | 12.7 drops byte-exact comparison — rationale below |

Note carefully: **the 12.7 DTB payload is not a merged runtime tree.** It is the raw concatenation of two base FDTs (1,171,449 B) and therefore cannot be compared byte-for-byte against the 12.6 899,323 B runtime DTB. Full deltas, verification status, and the reasoning are in [docs/Flyme12.7-适配说明.md](docs/Flyme12.7-适配说明.md) and [dt/12.7/DIFF-12.6-12.7.md](dt/12.7/DIFF-12.6-12.7.md).

> **Two different 12.7 DTB numbers — do not mix them.** `900,221 B` / `79c90b6c…a7ba` is the output of this repository's **own simplified serializer** (`dt/12.7/tools/fdtwrite.py`, which does no string-table dedup) and is used for local self-checks only. `899,350 B` / `a444366a27f51691a277f989c67f54581d8bda54145518d92bac50f89b3d68d0` is what the **in-kernel DTC 1.6.1-g0a3a9d34** actually produces and is the only authoritative value. The two are structurally identical and differ by 871 B purely because of string-table deduplication. Provenance: CI run `47586563807` / job "编译并校验 DTB (12.7 结构断言)", artifacts published to branch `ci-artifacts` under `03-dtb-12.7/47586563807-success/`. That job verifies by **structural assertions (hint-only, never failing on size)** and deliberately does not hardcode the byte count, so a future dtc upgrade cannot produce a false failure.

> Measurement scope: the **471/471** module-load and **`13.81s`** `boot_completed` figures below and in [docs/VERIFICATION-486-SUMMARY.md](docs/VERIFICATION-486-SUMMARY.md) come from real-device flashing on **Flyme 12.6.0.0A** and remain the only real-device acceptance baseline. For 12.7 this repository so far ships the rebuilt device tree plus **CI structural assertions that now pass** — **no 12.7 real-device re-test has been performed yet**.

> **Current Milestone**
> - **Kernel Tree:** Complete Linux 6.1.25 GKI in-tree kernel sources (`kernel/src/`, 75,288 files from commit `a13b69fc2cf4`, tree `09599193ebff`), including Qualcomm clock PLL, TLMM pinctrl, `qcom-reboot-reason`, and device-verified boot-performance fixes (UART printk default-disabled `/proc/uart_printk` + `cpufreq_powersave` `+1 GHz` boot floor).
> - **External Module Sources:** 22 directories / 9,683 scrubbed source files under `external/` covering all **149 / 149** external modules (with all 10 stock-parity patches and I4 worktree deltas applied; **447 / 472 = 94.7%** high parity against stock Flyme 12.6.0 modules).
> - **Zero-Cache Cold Build & 486-Module ABI Closure:** 337 in-tree + 149 external = **486 / 486** valid AArch64 ELFs, **472 / 472** stock module names covered, **6,501 / 6,501** stock GKI export CRCs matched with zero diffs, **26,520 / 26,520** `__versions` imports resolved (3,024 internal edges 100% matched).
> - **Real-Device Verification (Meizu 21 / Flyme 12.6.0.0A / AVB enforcing):** Flashing the self-built `boot.img` with AVB enforcing kept intact loaded **471 / 471** stock modules with 0 symbol/vermagic/panic errors, reaching `wm_boot_animation_done` in **`13.38s`** (stock `13.74s`) and `INIT:boot_completed` in **`13.81s`** (stock `14.22s`), with Wi-Fi, Bluetooth, touchscreen, audio, camera, ultrasonic fingerprint, haptics, charging, and thermal zones all online.
> - **Flyme 12.7 Device Tree Adaptation (CI-verified):** Runtime device tree rebuilt from the 12.7 stock `vendor_boot` / `dtbo` payloads (`dt/12.7/`, 4,978 nodes / 24,245 properties / 2,119 `__symbols__`). CI run `47586563807` went fully green at 2026-12-06T00:14:01Z with **all 10 structural assertions PASS**: FDT magic `d00dfeed`, version 17, root model containing Pineapple v2, root compatible containing `qcom,pineapple`, `qcom,msm-id` `<0x22d 0x20000>`, `meizu,board-id` first cell `0x0`, the three Meizu board nodes (`qcom,mdss_dsi_meizu_amoled_m2461_cmd`, `meizu,debug-vendor-hooks`, `qcom,meizu-stub-codec`), **1,998 phandles with no duplicates**, and 152 dangling references **exactly equal to the stock baseline of 152** (no increase). Build output: 899,350 B / `a444366a…68d0` from the in-kernel DTC 1.6.1-g0a3a9d34. Against the 12.6 runtime tree: **0 nodes added or removed, 0 functional property changes** (only 47 phandle renumberings and 2 sibling-order shifts). **The 12.6 job in the same run (`145882853010`) also succeeded**, confirming the 899,323 B / `f5dd706d…b8d1` byte-exact baseline is unbroken.

### Repository Layout

| Path | Contents | Form |
| --- | --- | --- |
| `kernel/src/` | Complete Linux 6.1.25 GKI kernel source tree (75,288 files from commit `a13b69fc2cf4`, with all in-tree & boot-perf fixes) | Source tree (clone on case-sensitive Linux FS) |
| `external/` | 22 external module trees (9,683 files covering 149/149 modules, 0 prebuilt binaries, 0 proprietary firmware arrays) | Source text |
| `dt/` | `m2461-flyme12.6-v2.dts` — 12.6 reconstructed runtime device tree v2 (byte-exact 899,323 B DTB); `dt/12.7/` — 12.7 runtime tree rebuild plus the extracted raw DTB / overlays | Scrubbed DTS (12.7 also ships read-only `.dtb` inputs) |
| `patches/kernel/` | In-tree patches (`0003-meizu-boot-perf-uart-and-powersave.patch` merged into bundle; optional UFS patch `0002-intree-meizu-hooks.patch`) | Unified diffs |
| `patches/stock-parity/` | 10 hardware stock-parity patches (already applied to `external/`, covering `camera` 10/10 OIS, `goodix_ts`, `leds_aw20072`, `mz_thermal_virtual`, `cs35l43_dlkm`, etc.) | Unified diffs |
| `patches/external/` | `0001-mz-battery-soc-mapping-parity.patch` (20,005-input 0-diff verified, applied to `external/`) | Unified diff |
| `patches/external-i4/` | 2 I4 worktree-delta patches (applied to `external/{graphics-kernel,video-driver}`) | Unified diffs |
| `patches/ois-open/` | Open-source DW9784 OIS firmware loader & `reg_data` sources (66/66 host tests PASS) | GPL-2.0 source |
| `scripts/` | `cold-build.sh`, `build-external-149.py`, `external-build-149.tsv`, `verify-offline.sh`, `oss-hygiene-check.sh` | Build & audit scripts |
| `docs/` | `VERIFICATION-486-SUMMARY.md`, `PROVENANCE-EXTERNAL.md`, `QCOM-OUTLIERS-AUDIT.md`, `MSM-DRM-OEM-GAP.tsv`, `Flyme12.7-适配说明.md` | Bilingual docs & audits |

### Deliberately Absent

- No flashable partition images (`boot`, `vendor_boot`, `vendor_dlkm`, `system_dlkm`, `vbmeta`, `super`).
- No `.ext4` images or precompiled `.ko`/`.o`/`.bin`/`.elf` artifacts.
- No OEM signing keys, keystores, or proprietary firmware arrays (OIS `dw9784_ois.bin` and ForceTouch `cspress_m68fw.csf` load via `request_firmware()` from `/lib/firmware/`).
- No author-local absolute paths, device serials, IMEIs, or personal identifiers.

### Known Honest Boundaries

1. **63 closed-source OEM xOFP functions in `msm_drm`:** AOD, ADFR, star brightness, and synclights are present in `external/display-drivers`, while 63 closed OEM functions for under-display fingerprint HBM, PWM/DC dimming switch, and Demura are absent (see `docs/QCOM-OUTLIERS-AUDIT.md` and `docs/MSM-DRM-OEM-GAP.tsv`).
2. **Whole-set module replacement rule:** The self-built `boot.img` (6,501/6,501 stock GKI parity) boots directly with stock modules under AVB enforcing; when replacing out-of-tree modules as well, all 486 self-built modules must be deployed together as one self-consistent set due to private header CRC offsets in `meizu_sys` and `qmi_helpers`.

### Quick Start

1. Read [BUILD.md](BUILD.md) for the offline zero-cache cold build and verification steps.
2. Read [kernel/README.md](kernel/README.md) for the list of in-tree fixes in `kernel/src/` and filesystem cloning requirements.
3. Read [PROVENANCE.md](PROVENANCE.md) and [docs/PROVENANCE-EXTERNAL.md](docs/PROVENANCE-EXTERNAL.md) for origins, hashes, and licenses.
4. Run `./scripts/oss-hygiene-check.sh --root .` before every publish or PR.

### License & Disclaimer

Distributed under **GPL-2.0-only** (see [LICENSE](LICENSE)); external module trees keep their upstream licenses as documented in `docs/PROVENANCE-EXTERNAL.md`. This project does not bypass Android Verified Boot or impersonate OEM signatures. Provided as-is with no warranty.
