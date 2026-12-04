# 来源、校验与许可证说明 / PROVENANCE — Origin, Hashes and Licensing

> **语言 / Language**: [简体中文](#简体中文) · [English](#english)（中文为首选语言 / Chinese primary）

---

## 简体中文

本文档记录本开源仓库中每一类发布件的真实来源、生成方式、摘要校验与分发许可证。关于 22 个外部驱动源码目录的逐包详细审计，请参阅配套文档 [docs/PROVENANCE-EXTERNAL.md](docs/PROVENANCE-EXTERNAL.md)。

### 1. 范围与原则

- 仓库内除 `kernel/*.bundle`（纯源码 Git 打包，`.gitignore` 已忽略）外均为**纯文本源码、设备树、补丁、脚本与文档**，不含预编译二进制。
- 所有设备树与原厂对照信息均源自设备所有者合法持有的官方固件镜像，不绕过 Android Verified Boot，不冒用 OEM 签名。
- 所有发布文件均已去除本机绝对路径、设备序列号、IMEI、MAC 与个人隐私信息。

### 2. 核心发布件清单与摘要

| 文件 / 目录 | 体积 | SHA-256 | 来源 | 许可证 |
| --- | ---: | --- | --- | --- |
| `kernel/mz21-kernel-6.1.25-a13b69fc.bundle` | 246 MB | `b17d7dddb7971f842fda88fbaec2812bf0707b825e35f90813d927d46781bb09` | Linux 6.1.25 GKI 内核正本（提交 `a13b69fc2cf4`，含开机性能优化） | GPL-2.0-only |
| `dt/m2461-flyme12.6-v2.dts` | 1,368,395 B | `a34036898cf286368a23f959d72ab885c91d770eff4d97f913ac4cfd70989ad0` | 由原厂 DTB 重建的静态设备树 v2（仅脱敏注释） | GPL-2.0-only |
| `patches/kernel/0003-meizu-boot-perf-uart-and-powersave.patch` | 1.8 KB | 见 `sha256sum` | 真机 A/B 实测定位的串口与开机保频修复（已合入主仓 `a13b69fc`） | GPL-2.0-only |
| `patches/kernel/0002-intree-meizu-hooks.patch` | 8.4 KB | 见 `sha256sum` | 可选树内 `ufs-qcom` 闪存健康度钩子补丁 | GPL-2.0-only |
| `patches/external/0001-mz-battery-soc-mapping-parity.patch` | — | `583d049472551458e103776fc8cd0b8bc346f5c464f014c81eba879081c24d1f` | `mz_soc_linearize` 电量映射原厂等效补丁（20,005 用例 0 差，已合入 `external/`） | GPL-2.0-only |
| `patches/stock-parity/*` | 10 份 | 见 `sha256sum` | 10 项核心外设原厂等效补丁（已合入 `external/`） | GPL-2.0-only |
| `patches/ois-open/*` | 6 文件 | 见 Git 历史 | DW9784 OIS 固件解耦加载与 `reg_data` 并发排空实现（66/66 单测通过） | GPL-2.0-only |
| `scripts/*` | 5 脚本 | 见 Git 历史 | 一键冷构建、149 外部构建、离线验收与开源体检脚本 | GPL-2.0-only |

### 3. 设备树 v2（`dt/m2461-flyme12.6-v2.dts`）

- **来源**：由魅族 21（M2461）官方固件中的高通 Pineapple v2 基础 DTB 与 94 个 M2461 板级 overlay 片段按真实 bootloader 合并语义重建，未篡改任何硬件属性值。
- **脱敏说明**：仅将文件头两行作者注释路径替换为 `<stock-vendor-boot-fdt.dts>` 与 `<stock-dtbo-table.dts>`，注释不进入 DTB 二进制。
- **逐字节复现验证**（`DTC 1.7.2`）：输出必须严格为 **`899,323` 字节**，SHA-256 为 **`f5dd706d325275f5f4181f03229f103746ea4d02b97b5cd54e7e9daaf4a7b8d1`**。

### 4. 内核开机性能修复补丁（`0003-meizu-boot-perf-uart-and-powersave.patch`）

经真机 A/B 实测及官方 `boot.img` 反汇编核证：
1. `drivers/tty/serial/qcom_geni_serial.c`：将 `uart_output_flag` 默认值由 `0` 改为 `1`（默认关闭串口打印）、在 `qcom_geni_serial_console_write()` 与 `qcom_geni_serial_earlycon_write()` 入口拦截，并将 proc 节点名对齐原厂 `/proc/uart_printk`。
2. `drivers/cpufreq/cpufreq_powersave.c`：将 `cpufreq_gov_powersave_limits()` 的目标频点对齐原厂 `policy->min + 1000000`（`+1.0 GHz`），使开机期间 CPU 维持在 1,459 / 1,593 MHz 而非卡在 364 / 480 MHz。

该补丁已正式合并至 `kernel/mz21-kernel-6.1.25-a13b69fc.bundle`（提交 `a13b69fc2cf4`），经复核 6,501/6,501 原厂 GKI 导出 CRC 零差异，真机开机时间由 43.70s 缩短至 **13.81s**（官方原版 14.22s）。

### 5. 许可证与隐私策略

- 仓库整体以 **GPL-2.0-only** 分发（见 `LICENSE`）；外部模块源码各自保留上游许可证（`qca` 为 Qualcomm ISC 宽松许可，`vl53l1` 按 BSD-3-Clause，详见 `docs/PROVENANCE-EXTERNAL.md`）。
- 发布或合入变更前须通过 `./scripts/oss-hygiene-check.sh --root .` 体检，确保 0 个人路径、0 私钥凭据、0 受限二进制。

---

## English

This file documents the origin, checksums, and licensing of all artifacts shipped in this repository. For the per-archive audit of all 22 external source trees under `external/`, see [docs/PROVENANCE-EXTERNAL.md](docs/PROVENANCE-EXTERNAL.md).

### 1. Scope & Principles

- Aside from `kernel/*.bundle` (a source-only lossless Git bundle excluded by `.gitignore`), all files are **plain text** (sources, DTS, patches, scripts, Markdown). No prebuilt binaries are shipped.
- Hardware descriptions and stock comparisons are derived from legally owned stock firmware. Nothing bypasses Android Verified Boot or impersonates OEM signatures.
- Author-local absolute paths, device serials, IMEIs, MACs, and personal identifiers have been scrubbed from all published files.

### 2. Shipped Artifacts & Checksums

| Path | Size | SHA-256 | Origin | License |
| --- | ---: | --- | --- | --- |
| `kernel/mz21-kernel-6.1.25-a13b69fc.bundle` | 246 MB | `b17d7dddb7971f842fda88fbaec2812bf0707b825e35f90813d927d46781bb09` | Linux 6.1.25 GKI kernel (commit `a13b69fc2cf4`, with boot-perf fixes) | GPL-2.0-only |
| `dt/m2461-flyme12.6-v2.dts` | 1,368,395 B | `a34036898cf286368a23f959d72ab885c91d770eff4d97f913ac4cfd70989ad0` | Reconstructed static device tree v2 (comments scrubbed) | GPL-2.0-only |
| `patches/kernel/0003-meizu-boot-perf-uart-and-powersave.patch` | 1.8 KB | via `sha256sum` | Device-verified UART & powersave boot-perf fix (merged into `a13b69fc`) | GPL-2.0-only |
| `patches/kernel/0002-intree-meizu-hooks.patch` | 8.4 KB | via `sha256sum` | Optional in-tree `ufs-qcom` NAND health hook patch | GPL-2.0-only |
| `patches/external/0001-mz-battery-soc-mapping-parity.patch` | — | `583d049472551458e103776fc8cd0b8bc346f5c464f014c81eba879081c24d1f` | `mz_soc_linearize` factory parity patch (20,005 inputs 0 diffs, applied) | GPL-2.0-only |
| `patches/stock-parity/*` | 10 patches | via `sha256sum` | 10 hardware stock-parity patches (applied to `external/`) | GPL-2.0-only |
| `patches/ois-open/*` | 6 files | Git history | Open-source DW9784 OIS loader & `reg_data` sources (66/66 host tests) | GPL-2.0-only |
| `scripts/*` | 5 scripts | Git history | Cold-build, external-149 builder, offline verifier, and OSS hygiene scripts | GPL-2.0-only |

### 3. Device Tree v2 (`dt/m2461-flyme12.6-v2.dts`)

- **Origin:** Static device tree reconstructed from the stock Qualcomm Pineapple v2 base DTB plus 94 Meizu M2461 board overlay fragments following real bootloader overlay semantics, with no hardware values altered.
- **Scrub:** Two header comment lines were replaced with `<stock-vendor-boot-fdt.dts>` and `<stock-dtbo-table.dts>`; comments do not enter the compiled DTB.
- **Byte-exact reproduction (`DTC 1.7.2`):** Must compile to **`899,323` bytes** with SHA-256 **`f5dd706d325275f5f4181f03229f103746ea4d02b97b5cd54e7e9daaf4a7b8d1`**.

### 4. Kernel Boot-Performance Fix (`0003-meizu-boot-perf-uart-and-powersave.patch`)

Verified via real-device A/B benchmarking and stock `boot.img` disassembly:
1. `drivers/tty/serial/qcom_geni_serial.c`: defaults `uart_output_flag = 1` (disabled), gates `qcom_geni_serial_console_write()` and `qcom_geni_serial_earlycon_write()`, and matches the stock `/proc/uart_printk` procfs entry.
2. `drivers/cpufreq/cpufreq_powersave.c`: restores stock `policy->min + 1000000` (`+1.0 GHz`) in `cpufreq_gov_powersave_limits()`, keeping boot-phase CPU clocks at 1,459 / 1,593 MHz instead of 364 / 480 MHz.

Merged into `kernel/mz21-kernel-6.1.25-a13b69fc.bundle` (commit `a13b69fc2cf4`), preserving 6,501/6,501 stock GKI export CRCs and improving real-device `boot_completed` from 43.70s to **13.81s** (stock baseline: 14.22s).

### 5. Licensing & Privacy Policy

- Repository license: **GPL-2.0-only** (`LICENSE`). External sources keep their original upstream licenses (`qca` under Qualcomm ISC, `vl53l1` under BSD-3-Clause; see `docs/PROVENANCE-EXTERNAL.md`).
- Before publishing or accepting PRs, `./scripts/oss-hygiene-check.sh --root .` must report zero personal paths, zero secrets, and zero restricted binaries.
