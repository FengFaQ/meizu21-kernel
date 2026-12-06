# 来源、校验与许可证说明 / PROVENANCE — Origin, Hashes and Licensing

> **语言 / Language**: [简体中文](#简体中文) · [English](#english)（中文为首选语言 / Chinese primary）

---

## 简体中文

本文档记录本开源仓库中每一类发布件的真实来源、生成方式、摘要校验与分发许可证。关于 22 个外部驱动源码目录的逐包详细审计，请参阅配套文档 [docs/PROVENANCE-EXTERNAL.md](docs/PROVENANCE-EXTERNAL.md)。

### 1. 范围与原则

- 仓库内除 `kernel/*.bundle`（纯源码 Git 打包，`.gitignore` 已忽略）外均为**纯文本源码、设备树、补丁、脚本与文档**，不含预编译二进制。
- `dt/12.7/` 下的 `.dtb` 是从原厂镜像切出的只读输入切片，同样受 `.gitignore` 的 `*.dtb` 规则约束而不入仓；仓库分发的 12.7 设备树本体是纯文本 DTS。
- 所有设备树与原厂对照信息均源自设备所有者合法持有的官方固件镜像，不绕过 Android Verified Boot，不冒用 OEM 签名。
- 所有发布文件均已去除本机绝对路径、设备序列号、IMEI、MAC 与个人隐私信息。

### 2. 核心发布件清单与摘要

| 文件 / 目录 | 体积 | SHA-256 | 来源 | 许可证 |
| --- | ---: | --- | --- | --- |
| `kernel/mz21-kernel-6.1.25-a13b69fc.bundle` | 246 MB | `b17d7dddb7971f842fda88fbaec2812bf0707b825e35f90813d927d46781bb09` | Linux 6.1.25 GKI 内核正本（提交 `a13b69fc2cf4`，含开机性能优化） | GPL-2.0-only |
| `dt/m2461-flyme12.6-v2.dts` | 1,368,395 B | `a34036898cf286368a23f959d72ab885c91d770eff4d97f913ac4cfd70989ad0` | 由原厂 DTB 重建的静态设备树 v2（仅脱敏注释） | GPL-2.0-only |
| `dt/12.7/m2461-flyme12.7-v2.dts` | 1,356,576 B | `b221b652e29c6fb9e4f8b5e1057b1a4432bc746dbde826873f766d4d0f65e415` | Flyme 12.7 运行时设备树重建（12.7 `vendor_boot` FDT#2 + `dtbo` #13 按 fdtoverlay 语义合并；34,273 行） | GPL-2.0-only |
| `dt/12.7/vendor_boot-12.7.dtb` | 1,171,449 B | `c2287904d777fe86bdb2723ba70d53c4df7102bd7e250d16d835d256a59f6e0c` | 12.7 `vendor_boot.img` 的 dtb 段原始切片（**两个 FDT 顺序拼接**：FDT#1 587,384 B + FDT#2 584,065 B） | 原厂产物切片（只读输入，未修改字节） |
| `dt/12.7/base-fdt1-pineapple.dtb` | 587,384 B | `e5970fd3fbad6d520b0b56e7d99d7559399082a13f684b0e0aab34a9fbb9ed31` | FDT#1 @0 — Qualcomm Pineapple SoC（`msm-id` 第二元素 `0x10000`） | 原厂产物切片（只读输入） |
| `dt/12.7/base-fdt2-pineapple-v2.dtb` | 584,065 B | `f48f48c4255734be8a88c607f6e90a3eb782edab2e1cd69919cb727b0fd635ea` | FDT#2 @587384 — Pineapple **v2** SoC（`msm-id` 第二元素 `0x20000`），**运行时树的基座** | 原厂产物切片（只读输入） |
| `dt/12.7/overlay-m2461-mp-v2.dtb` | 391,162 B | `77986e04f358ff89212e19087a488ac27005bd41a778a156249826537ed84b2f` | `dtbo.img` #13 — M2461 MP（`meizu,board-id <0x0 0xf>`，94 fragment），**重建实际采用的那条** | 原厂产物切片（只读输入） |
| `dt/12.7/overlay-m2461-*.dtb` | 16 条 | 见 `dt/12.7/MANIFEST.tsv` | `dtbo.img` 中 `meizu,board-id` 首元素为 `0x0` 的 M2461 全量 overlay（v1/v2 stepping 各 8 条） | 原厂产物切片（只读输入） |
| `dt/12.7/MANIFEST.tsv` | 7,198 B | `e194b71dbd761eaaa2b612e4e917e032576bf242aa4e84a09e37c73069093fe0` | 上述全部输入的序号 / 字节 / sha256 / board-id / msm-id / fragment 数 / model 清单 | GPL-2.0-only |
| `dt/12.7/DIFF-12.6-12.7.md` | 13,138 B | `8997b00c9759cac2b89641d5cfb2530cbeb93b70e6f0360e69f4627beb2f3a78` | 12.6 → 12.7 逐节点/逐属性差异清单 | GPL-2.0-only |
| `patches/kernel/0003-meizu-boot-perf-uart-and-powersave.patch` | 1.8 KB | 见 `sha256sum` | 真机 A/B 实测定位的串口与开机保频修复（已合入主仓 `a13b69fc`） | GPL-2.0-only |
| `patches/kernel/0002-intree-meizu-hooks.patch` | 8.4 KB | 见 `sha256sum` | 可选树内 `ufs-qcom` 闪存健康度钩子补丁 | GPL-2.0-only |
| `patches/external/0001-mz-battery-soc-mapping-parity.patch` | — | `583d049472551458e103776fc8cd0b8bc346f5c464f014c81eba879081c24d1f` | `mz_soc_linearize` 电量映射原厂等效补丁（20,005 用例 0 差，已合入 `external/`） | GPL-2.0-only |
| `patches/stock-parity/*` | 10 份 | 见 `sha256sum` | 10 项核心外设原厂等效补丁（已合入 `external/`） | GPL-2.0-only |
| `patches/ois-open/*` | 6 文件 | 见 Git 历史 | DW9784 OIS 固件解耦加载与 `reg_data` 并发排空实现（66/66 单测通过） | GPL-2.0-only |
| `scripts/*` | 5 脚本 | 见 Git 历史 | 一键冷构建、149 外部构建、离线验收与开源体检脚本 | GPL-2.0-only |

### 3. 设备树 v2（12.6 基线 `dt/m2461-flyme12.6-v2.dts`）

- **来源**：由魅族 21（M2461）官方固件中的高通 Pineapple v2 基础 DTB 与 94 个 M2461 板级 overlay 片段按真实 bootloader 合并语义重建，未篡改任何硬件属性值。
- **脱敏说明**：仅将文件头两行作者注释路径替换为 `<stock-vendor-boot-fdt.dts>` 与 `<stock-dtbo-table.dts>`，注释不进入 DTB 二进制。
- **逐字节复现验证**（`DTC 1.7.2`）：输出必须严格为 **`899,323` 字节**，SHA-256 为 **`f5dd706d325275f5f4181f03229f103746ea4d02b97b5cd54e7e9daaf4a7b8d1`**。

### 3.1 设备树（12.7 适配 `dt/12.7/`）

- **来源**：全部输入均为 Flyme 12.7 官方镜像按偏移切出的**只读字节切片**，未修改任何字节：
  - `vendor_boot.img` 的 dtb 段 = **两个 FDT 顺序拼接**（1,171,449 B，sha256 `c2287904…6e0c`）。FDT#1（587,384 B）为 Pineapple SoC，FDT#2（584,065 B）为 Pineapple v2 SoC，**运行时树以 FDT#2 为基座**。
  - `dtbo.img`（25,165,824 B，sha256 `448ae813ce38bd6997cc6b37b757e0e91a1b6d73fd116f8bdd2fcd6688c81ab7`）共 **40 条** overlay，其中 `meizu,board-id` 首元素为 `0x0` 的 M2461 条目 16 条已提取；其余 24 条属 M2469（`0x2/*`）、M2481（`0x1/*`）、EVB（`0x3/0x0`），**不属于本机型，未落盘**（明细见 `dt/12.7/MANIFEST.tsv` 注释段）。
  - 合并采用 fdtoverlay / libufdt 语义（`__fixups__` 符号解析 + `__local_fixups__` 偏移修补 + phandle 平移 `delta = 0x5f8`），采用条目为 `dtbo` **#13 `overlay-m2461-mp-v2.dtb`**（M2461 MP，94 fragment）。
- **脱敏说明**：DTS 的 provenance 注释块由 `dt/12.7/tools/provenance.py` 生成，与原厂路径无关；注释不进入 DTB 二进制。
- **可复现验证**：`python3 dt/12.7/tools/rebuild.py` 全流程（split → extract → merge → dts `--provenance`）重生成的 DTS 与本仓库 `dt/12.7/m2461-flyme12.7-v2.dts` **逐字节相同**（`b221b652…65e415`）。
- **两个 DTB 数字必须区分**：本机再序列化得到的 900,221 B（`79c90b6c…a7ba`）来自仓库自带的简化序列化器 `dt/12.7/tools/fdtwrite.py`（**不做字符串表去重**），只用于本机自校验；**CI 用内核自带 DTC 1.6.1-g0a3a9d34 的真实编译产物为 899,350 B / `a444366a27f51691a277f989c67f54581d8bda54145518d92bac50f89b3d68d0`**，这才是权威值。两者结构完全一致，差 871 B 仅因字符串表去重策略不同。实测出处：CI run `47586563807` / job「编译并校验 DTB (12.7 结构断言)」/ 产物 `ci-artifacts` 分支 `03-dtb-12.7/47586563807-success/`（含 `.dtb`、`.dtb.bytes`=899350、`.dtb.sha256`、`.decompiled.dts` 与 `STATUS.txt`，run 结论 success，commit `75f21fe24e31bf142a9e652d0769b43eb323c214`，时间 2026-12-06T00:14:01Z）。
- **校验策略**：12.7 **不做逐字节 DTB 比对**。12.6 的 `899,323` B 是特定 dtc 版本 + 原厂字符串表去重的产物；12.7 的 CI job `dtb_12_7` 改为结构断言（`dt/12.7/check-runtime-dtb.py`：magic、根 `model` / `compatible`、`qcom,msm-id` 第二元素 `0x20000`、`meizu,board-id` 首元素 `0x0`、phandle 唯一且引用可解析、魅族板级节点存在），并用 `verify-artifacts.py` 对上述只读输入做逐字节校验。**该 job 刻意不把编译产物的字节数写成硬编码期望值**，避免未来 dtc 升级误报失败；实测结果记录在此处与 `ci-artifacts` 分支，不写进 workflow。
- **CI 实测结果（已通过）**：run `47586563807` / job 145882853230「编译并校验 DTB (12.7 结构断言)」于 2026-12-06T00:14:01Z 结论 success，**10 项结构断言全 PASS**：FDT magic `d00dfeed`、version 17、根 model `Qualcomm Technologies, Inc. Pineapple v2 SoC`、根 compatible 含 `qcom,pineapple`、`qcom,msm-id` `<0x22d 0x20000>`（stepping v2）、`meizu,board-id` 首元素 `0x0`、三个魅族板级节点（`/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_meizu_amoled_m2461_cmd`、`/soc/meizu,debug-vendor-hooks`、`/soc/qcom,meizu-stub-codec`）、1,998 个 phandle 无重复；统计项：悬空引用 152 处 = 原厂基线 152（未增加）、节点 4,978 / 属性 24,245 / `__symbols__` 2,119 / phandle 范围 `0x1..0x7ed`。产物 899,350 B / `a444366a…68d0`（内核自带 DTC 1.6.1-g0a3a9d34）。**同一 run 的 12.6 job（`145882853010`）同时 success**，899,323 B / `f5dd706d…b8d1` 逐字节基线未被本次改动破坏。
- **`.dtb` 输入的分发形态**：上述 `.dtb` 为原厂产物切片，受 `.gitignore` 的 `*.dtb` 规则约束（`!dt/**/*.dts` 只对 DTS 开例外），因此**不随仓库提交**，需由设备所有者从自有固件中按 `dt/12.7/README.md` 的步骤重新提取；尺寸与 sha256 以本表与 `MANIFEST.tsv` 为校验基准。仓库内分发的 12.7 设备树本体是纯文本 `m2461-flyme12.7-v2.dts`。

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
- The `.dtb` files under `dt/12.7/` are read-only slices of stock images and are likewise excluded by the `.gitignore` `*.dtb` rule. The 12.7 device tree distributed by this repository is the plain-text DTS.
- Hardware descriptions and stock comparisons are derived from legally owned stock firmware. Nothing bypasses Android Verified Boot or impersonates OEM signatures.
- Author-local absolute paths, device serials, IMEIs, MACs, and personal identifiers have been scrubbed from all published files.

### 2. Shipped Artifacts & Checksums

| Path | Size | SHA-256 | Origin | License |
| --- | ---: | --- | --- | --- |
| `kernel/mz21-kernel-6.1.25-a13b69fc.bundle` | 246 MB | `b17d7dddb7971f842fda88fbaec2812bf0707b825e35f90813d927d46781bb09` | Linux 6.1.25 GKI kernel (commit `a13b69fc2cf4`, with boot-perf fixes) | GPL-2.0-only |
| `dt/m2461-flyme12.6-v2.dts` | 1,368,395 B | `a34036898cf286368a23f959d72ab885c91d770eff4d97f913ac4cfd70989ad0` | Reconstructed static device tree v2 (comments scrubbed) | GPL-2.0-only |
| `dt/12.7/m2461-flyme12.7-v2.dts` | 1,356,576 B | `b221b652e29c6fb9e4f8b5e1057b1a4432bc746dbde826873f766d4d0f65e415` | Flyme 12.7 runtime device tree rebuild (12.7 `vendor_boot` FDT#2 + `dtbo` #13 merged with fdtoverlay semantics; 34,273 lines) | GPL-2.0-only |
| `dt/12.7/vendor_boot-12.7.dtb` | 1,171,449 B | `c2287904d777fe86bdb2723ba70d53c4df7102bd7e250d16d835d256a59f6e0c` | Raw slice of the 12.7 `vendor_boot.img` DTB payload (**two concatenated FDTs**: FDT#1 587,384 B + FDT#2 584,065 B) | Stock artifact slice (read-only input, bytes unmodified) |
| `dt/12.7/base-fdt1-pineapple.dtb` | 587,384 B | `e5970fd3fbad6d520b0b56e7d99d7559399082a13f684b0e0aab34a9fbb9ed31` | FDT#1 @0 — Qualcomm Pineapple SoC (`msm-id` second cell `0x10000`) | Stock artifact slice (read-only input) |
| `dt/12.7/base-fdt2-pineapple-v2.dtb` | 584,065 B | `f48f48c4255734be8a88c607f6e90a3eb782edab2e1cd69919cb727b0fd635ea` | FDT#2 @587384 — Pineapple **v2** SoC (`msm-id` second cell `0x20000`), the runtime-tree base | Stock artifact slice (read-only input) |
| `dt/12.7/overlay-m2461-mp-v2.dtb` | 391,162 B | `77986e04f358ff89212e19087a488ac27005bd41a778a156249826537ed84b2f` | `dtbo.img` #13 — M2461 MP (`meizu,board-id <0x0 0xf>`, 94 fragments), the one actually merged | Stock artifact slice (read-only input) |
| `dt/12.7/overlay-m2461-*.dtb` | 16 files | via `dt/12.7/MANIFEST.tsv` | All M2461 overlays whose `meizu,board-id` first cell is `0x0` (8 v1 + 8 v2 stepping) | Stock artifact slices (read-only inputs) |
| `dt/12.7/MANIFEST.tsv` | 7,198 B | `e194b71dbd761eaaa2b612e4e917e032576bf242aa4e84a09e37c73069093fe0` | Index / bytes / sha256 / board-id / msm-id / fragment count / model for every input above | GPL-2.0-only |
| `dt/12.7/DIFF-12.6-12.7.md` | 13,138 B | `8997b00c9759cac2b89641d5cfb2530cbeb93b70e6f0360e69f4627beb2f3a78` | Node-by-node / property-by-property 12.6 → 12.7 diff report | GPL-2.0-only |
| `patches/kernel/0003-meizu-boot-perf-uart-and-powersave.patch` | 1.8 KB | via `sha256sum` | Device-verified UART & powersave boot-perf fix (merged into `a13b69fc`) | GPL-2.0-only |
| `patches/kernel/0002-intree-meizu-hooks.patch` | 8.4 KB | via `sha256sum` | Optional in-tree `ufs-qcom` NAND health hook patch | GPL-2.0-only |
| `patches/external/0001-mz-battery-soc-mapping-parity.patch` | — | `583d049472551458e103776fc8cd0b8bc346f5c464f014c81eba879081c24d1f` | `mz_soc_linearize` factory parity patch (20,005 inputs 0 diffs, applied) | GPL-2.0-only |
| `patches/stock-parity/*` | 10 patches | via `sha256sum` | 10 hardware stock-parity patches (applied to `external/`) | GPL-2.0-only |
| `patches/ois-open/*` | 6 files | Git history | Open-source DW9784 OIS loader & `reg_data` sources (66/66 host tests) | GPL-2.0-only |
| `scripts/*` | 5 scripts | Git history | Cold-build, external-149 builder, offline verifier, and OSS hygiene scripts | GPL-2.0-only |

### 3. Device Tree v2 (12.6 baseline, `dt/m2461-flyme12.6-v2.dts`)

- **Origin:** Static device tree reconstructed from the stock Qualcomm Pineapple v2 base DTB plus 94 Meizu M2461 board overlay fragments following real bootloader overlay semantics, with no hardware values altered.
- **Scrub:** Two header comment lines were replaced with `<stock-vendor-boot-fdt.dts>` and `<stock-dtbo-table.dts>`; comments do not enter the compiled DTB.
- **Byte-exact reproduction (`DTC 1.7.2`):** Must compile to **`899,323` bytes** with SHA-256 **`f5dd706d325275f5f4181f03229f103746ea4d02b97b5cd54e7e9daaf4a7b8d1`**.

### 3.1 Device Tree (12.7 adaptation, `dt/12.7/`)

- **Origin:** every input is a **read-only byte slice** cut from legally owned Flyme 12.7 stock images; no byte was modified:
  - The `vendor_boot.img` DTB payload is **two concatenated FDTs** (1,171,449 B, sha256 `c2287904…6e0c`). FDT#1 (587,384 B) is the Pineapple SoC tree and FDT#2 (584,065 B) is the Pineapple v2 SoC tree; **the runtime tree is built on FDT#2**.
  - `dtbo.img` (25,165,824 B, sha256 `448ae813ce38bd6997cc6b37b757e0e91a1b6d73fd116f8bdd2fcd6688c81ab7`) holds **40** overlays. The 16 M2461 entries (`meizu,board-id` first cell `0x0`) were extracted; the other 24 belong to M2469 (`0x2/*`), M2481 (`0x1/*`), and EVB (`0x3/0x0`) and are **not this device's overlays, so they are not shipped** (the commented tail of `dt/12.7/MANIFEST.tsv` lists them).
  - Merging follows fdtoverlay / libufdt semantics (`__fixups__` symbol resolution, `__local_fixups__` offset patching, phandle rebasing `delta = 0x5f8`). The adopted entry is `dtbo` **#13 `overlay-m2461-mp-v2.dtb`** (M2461 MP, 94 fragments).
- **Scrub:** the DTS provenance comment block is generated by `dt/12.7/tools/provenance.py` and carries no author-local paths; comments do not enter the compiled DTB.
- **Reproducibility:** re-running the full `python3 dt/12.7/tools/rebuild.py` pipeline (split → extract → merge → dts `--provenance`) regenerates a DTS **byte-identical** to `dt/12.7/m2461-flyme12.7-v2.dts` (`b221b652…65e415`).
- **Two DTB numbers that must not be conflated:** the local re-serialization figure of 900,221 B (`79c90b6c…a7ba`) comes from this repository's own simplified serializer `dt/12.7/tools/fdtwrite.py` (**no string-table dedup**) and serves local self-checks only. **The real compile performed in CI with the in-kernel DTC 1.6.1-g0a3a9d34 yields 899,350 B / `a444366a27f51691a277f989c67f54581d8bda54145518d92bac50f89b3d68d0`**, which is the authoritative value. Both are structurally identical; the 871 B gap is purely a string-table dedup difference. Provenance: CI run `47586563807` / job "编译并校验 DTB (12.7 结构断言)" / artifacts under branch `ci-artifacts` at `03-dtb-12.7/47586563807-success/` (holding the `.dtb`, `.dtb.bytes` = 899350, `.dtb.sha256`, `.decompiled.dts`, and `STATUS.txt`; run conclusion success, commit `75f21fe24e31bf142a9e652d0769b43eb323c214`, 2026-12-06T00:14:01Z).
- **Verification strategy:** 12.7 deliberately **skips byte-exact DTB comparison**. The 12.6 `899,323` B figure is the product of one specific dtc version plus the stock string-table suffix dedup. Instead, CI job `dtb_12_7` runs structural assertions (`dt/12.7/check-runtime-dtb.py`: magic, root `model` / `compatible`, `qcom,msm-id` second cell `0x20000`, `meizu,board-id` first cell `0x0`, phandle uniqueness and reference resolvability, presence of the Meizu board nodes) plus byte-exact checks on the read-only inputs above via `verify-artifacts.py`. **The job deliberately does not hardcode the compiled output size as an expected value**, so a future dtc upgrade cannot cause a false failure; measured results are recorded here and on the `ci-artifacts` branch, never in the workflow.
- **CI result (passed):** run `47586563807` / job 145882853230 "编译并校验 DTB (12.7 结构断言)" concluded success at 2026-12-06T00:14:01Z with **all 10 structural assertions PASS**: FDT magic `d00dfeed`, version 17, root model `Qualcomm Technologies, Inc. Pineapple v2 SoC`, root compatible containing `qcom,pineapple`, `qcom,msm-id` `<0x22d 0x20000>` (stepping v2), `meizu,board-id` first cell `0x0`, the three Meizu board nodes (`/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_meizu_amoled_m2461_cmd`, `/soc/meizu,debug-vendor-hooks`, `/soc/qcom,meizu-stub-codec`), and 1,998 phandles with no duplicates. Statistics: 152 dangling references = stock baseline of 152 (no increase), 4,978 nodes / 24,245 properties / 2,119 `__symbols__` / phandle range `0x1..0x7ed`. Output: 899,350 B / `a444366a…68d0` from the in-kernel DTC 1.6.1-g0a3a9d34. **The 12.6 job in the same run (`145882853010`) also succeeded**, so the 899,323 B / `f5dd706d…b8d1` byte-exact baseline was not broken by this change.
- **Distribution form of the `.dtb` inputs:** those `.dtb` files are stock artifact slices covered by the `.gitignore` `*.dtb` rule (`!dt/**/*.dts` only re-includes DTS), so they are **not committed**. Owners must re-extract them from their own firmware per `dt/12.7/README.md`; this table and `MANIFEST.tsv` remain the checksum baseline. The 12.7 device tree actually distributed in this repository is the plain-text `m2461-flyme12.7-v2.dts`.

### 4. Kernel Boot-Performance Fix (`0003-meizu-boot-perf-uart-and-powersave.patch`)

Verified via real-device A/B benchmarking and stock `boot.img` disassembly:
1. `drivers/tty/serial/qcom_geni_serial.c`: defaults `uart_output_flag = 1` (disabled), gates `qcom_geni_serial_console_write()` and `qcom_geni_serial_earlycon_write()`, and matches the stock `/proc/uart_printk` procfs entry.
2. `drivers/cpufreq/cpufreq_powersave.c`: restores stock `policy->min + 1000000` (`+1.0 GHz`) in `cpufreq_gov_powersave_limits()`, keeping boot-phase CPU clocks at 1,459 / 1,593 MHz instead of 364 / 480 MHz.

Merged into `kernel/mz21-kernel-6.1.25-a13b69fc.bundle` (commit `a13b69fc2cf4`), preserving 6,501/6,501 stock GKI export CRCs and improving real-device `boot_completed` from 43.70s to **13.81s** (stock baseline: 14.22s).

### 5. Licensing & Privacy Policy

- Repository license: **GPL-2.0-only** (`LICENSE`). External sources keep their original upstream licenses (`qca` under Qualcomm ISC, `vl53l1` under BSD-3-Clause; see `docs/PROVENANCE-EXTERNAL.md`).
- Before publishing or accepting PRs, `./scripts/oss-hygiene-check.sh --root .` must report zero personal paths, zero secrets, and zero restricted binaries.
