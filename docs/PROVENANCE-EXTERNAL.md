# 外部驱动源码来源与许可证审计 / External Source Provenance & License Audit

> **语言 / Language**: [简体中文](#简体中文) · [English](#english)（中文为首选语言 / Chinese primary）

---

## 简体中文

- **审计范围**：18 份锁定外部源码归档（`external/`，后续已补齐 `camera-kernel`、`fastrpc-dsp`、`eva-msm`、`stub-codecs` 共 22 个目录，合计 9,683 个文件，覆盖全部 149 个外部模块）
- **审计方式**：只读流式检查，逐文件校验扩展名、ELF/归档魔数、SPDX 许可证头、个人路径与固件数组。
- **核心结论**：
  - **预编译二进制**：0 个 `.ko/.o/.a/.so/.bin/.fw/.elf/.img/.mbn/.dtb`，0 个隐藏 ELF/压缩包载荷；
  - **本机个人路径**：0 命中；
  - **主要许可证**：绝大多数为 `GPL-2.0-only`；`qca` 为 Qualcomm ISC 风格宽松许可；`vl53l1` 为 ST 专有 / `BSD-3-Clause` 双许可（分发时须按 BSD-3-Clause，不得改标为 GPL-2.0-only）；`touch-drivers/raydium/rad_fw_image_30.h` 为 BSD/GPLv2 双许可固件数组，原样保留许可头；
  - **固件解耦**：`camera`（DW9784 OIS）与 `cs_press_m68`（压感）均已解耦闭源固件数组，运行时通过 `request_firmware()` 从系统 `/lib/firmware/` 加载；
  - **清理状态**：此前审计标出的 `modules-src/.DS_Store` 已清除；此前缺失的 3 份归档（`fastrpc-dsp`、`eva-msm`、`stub-codecs`）与 `camera-kernel` 均已补齐并纳入 486 模块零缓存冷构建闭环验证。

### 1. 外部源码来源分类（如实披露）

本仓库外部源码包含多种来源形态，明确区分如下，绝不将本地重建或社区镜像混称为“官方源码发布”：

| 来源类别 | 146 基座计数 | 含义说明 | 开源披露原则 |
| --- | ---: | --- | --- |
| `VENDOR-SOURCE-DECLARED` | 29 | 归档源码与锁定清单中声明的厂商仓/提交对应 | 保留原始版权头与 NOTICE，标注“声明厂商源” |
| `COMMUNITY-MIRROR-DERIVED` | 35 | 音频模块（`audio-kernel-ar`）；声明提交在官方 CodeLinaro 返回 404，仅见于未签名社区镜像 `meizu-8650-kernel` | 明确标注社区镜像来源与观测树哈希，不称官方发布 |
| `VENDOR-SOURCE-CLOSED-DELTA` | 9 | 仅含公开部分源码，闭源增量未在原包中提供（其中 `goodix_ts` 等已通过后续原厂等效补丁大幅补齐） | 仅发布公开与清洁重建部分，诚实说明缺口 |
| `LOCAL-REBUILD` | 46 | 无上游源码，基于头文件与反汇编清洁重建（如 `mz_*` 魅族模块） | 标注“本地重建”，重建代码按 GPL-2.0 授权 |
| `PARTIAL-COMPLETION` | 23 | 局部补全模块，非完整上游整包 | 标注部分补全并附差异说明 |
| `UNKNOWN` | 1 | `mz_network_wakeup_hook`，原始上游溯源未定 | 注明来源待定 |
| `ARCHIVE-MISSING`（已补齐） | 3 | `frpc-adsprpc`、`msm-eva`、`stub_dlkm`：原 18 包审计时缺失，后续已从对应源码树补齐至 `external/{fastrpc-dsp,eva-msm,stub-codecs}` 并实编通过 | 已补齐并随 149 外部构建表验收 |

### 2. 18 份核心归档清单与许可证摘要

| 归档名称 | 文件数 | 源码文件 | 许可证结论 | 审计状态 |
| --- | ---: | ---: | --- | --- |
| `audio-kernel-ar` | 400 | 341 | GPL-2.0-only（含 NOTICE） | 通过（需披露社区镜像出处） |
| `dataipa-7239069` | 378 | 312 | GPL-2.0-only 为主 + 130 文件含 BSD-3-Clause | 通过 |
| `display-drivers` | 358 | 313 | GPL-2.0-only（含 NOTICE） | 通过（63 项闭源 xOFP 缺口见 `QCOM-OUTLIERS-AUDIT.md`） |
| `graphics-kernel` | 194 | 166 | GPL-2.0-only | 通过（已合入 I4 增量补丁） |
| `meizu-modules` | 97 | 39 | GPL-2.0-only | 通过 |
| `mmrm-driver` | 48 | 36 | GPL-2.0-only | 通过 |
| `modules-src` | 745 | 493 | 混合：GPL-2.0 / BSD-3 / `vl53l1` ST+BSD-3 双许可 | 有条件通过（`vl53l1` 按 BSD-3-Clause 保留原头） |
| `msm-ext-display` | 3 | 1 | GPL-2.0-only | 通过 |
| `nxp-driver` | 27 | 17 | GPL-2.0-only（含 LICENSE） | 通过 |
| `qca` | 6,148 | 5,971 | Qualcomm ISC 风格宽松许可 + 6 文件 Dual BSD/GPL | 通过（保留 ISC 声明） |
| `securemsm-kernel` | 104 | 92 | GPL-2.0-only | 通过 |
| `sync-fence` | 3 | 1 | GPL-2.0-only | 通过 |
| `synx-kernel` | 33 | 27 | GPL-2.0-only | 通过 |
| `touch-drivers` | 166 | 149 | GPL-2.0-only / GPL-2.0-or-later；`raydium` 含 BSD/GPLv2 固件头 | 通过（保留原许可头） |
| `video-driver` | 119 | 111 | GPL-2.0-only | 通过（已合入 I4 增量补丁） |
| `wlan-platform` | 177 | 50 | GPL-2.0-only | 通过 |
| `camera-kernel`（补齐） | 597+ | 590+ | GPL-2.0-only（DW9784 OIS 已解耦固件数组） | 通过 |
| `fastrpc-dsp` / `eva-msm` / `stub-codecs`（补齐） | 280 | 260+ | GPL-2.0-only | 通过 |

### 3. 特别许可注意事项

1. **`modules-src/vl53l1/**`（56 个文件）**：ST 专有 / BSD-3-Clause 双许可。请按 BSD-3-Clause 分发并原样保留双许可文件头，切勿将其改标为 GPL-2.0-only。
2. **`touch-drivers/raydium/rad_fw_image_30.h`**：内嵌固件数组（381 KB），头部声明 BSD/GPLv2 双许可，按原头保留或按需法律复核后移除。
3. **`qca/`**：采用 Qualcomm ISC 风格宽松许可（5,567 文件），请勿将整目录改标为 GPL-2.0。
4. **音频 35 模块（`audio-kernel-ar`）**：声明提交 `b25e24e65224ca1d7a820c1b663687d4cfbd66ad` 在官方 CodeLinaro 返回 404，源自未签名社区镜像 `meizu-8650-kernel`（树 `fbce5a263af02895db8fda42f46537ecc730b7ed`），特此如实标注。

---

## English

- **Scope:** 18 baseline external source archives (plus `camera-kernel`, `fastrpc-dsp`, `eva-msm`, and `stub-codecs`, totaling 22 directories / 9,683 files under `external/`, covering all 149 out-of-tree modules).
- **Method:** Read-only streaming inspection checking file extensions, ELF/archive magic headers, SPDX/MODULE_LICENSE markers, personal paths, and firmware arrays.
- **Key Findings:**
  - **Precompiled binaries:** 0 `.ko/.o/.a/.so/.bin/.fw/.elf/.img/.mbn/.dtb`, 0 hidden ELF or archive payloads.
  - **Local personal paths:** 0 hits.
  - **Licenses:** Predominantly `GPL-2.0-only`; `qca` uses Qualcomm ISC-style permissive licensing; `vl53l1` is ST-proprietary / `BSD-3-Clause` dual-licensed (elect BSD-3-Clause and do not relabel as GPL-2.0-only); `touch-drivers/raydium/rad_fw_image_30.h` carries a Dual BSD/GPLv2 header.
  - **Firmware decoupling:** Both `camera` (DW9784 OIS) and `cs_press_m68` are decoupled from proprietary firmware arrays and load firmware at runtime via `request_firmware()` from `/lib/firmware/`.
  - **Remediation status:** `modules-src/.DS_Store` has been removed; the previously missing `fastrpc-dsp`, `eva-msm`, `stub-codecs`, and `camera-kernel` trees have been added and verified in the 486-module zero-cache cold build.

### 1. Honest Provenance Classification

External module sources come from distinct origins and are explicitly labeled:

| Category | Base Count | Meaning | Publication Treatment |
| --- | ---: | --- | --- |
| `VENDOR-SOURCE-DECLARED` | 29 | Source present in archive matching declared vendor repo/commit | Retain upstream headers/NOTICE; describe as declared vendor source |
| `COMMUNITY-MIRROR-DERIVED` | 35 | Audio modules (`audio-kernel-ar`); declared commit returns HTTP 404 on inspected CodeLinaro projects and exists in unsigned community mirror `meizu-8650-kernel` | Label explicitly as community-mirror-derived; never claim official drop |
| `VENDOR-SOURCE-CLOSED-DELTA` | 9 | Only open portion present in original archive (key gaps such as `goodix_ts` were subsequently recovered via stock-parity patches) | Publish open/clean-room portions only; document remaining gaps |
| `LOCAL-REBUILD` | 46 | Reconstructed locally from headers/disassembly with no upstream drop (e.g., `mz_*` modules) | Label as locally reconstructed; license reconstruction under GPL-2.0 |
| `PARTIAL-COMPLETION` | 23 | Partial local completion, not a full upstream drop | Publish with explicit gap disclosure |
| `UNKNOWN` | 1 | `mz_network_wakeup_hook`; upstream origin unresolved | Disclose unresolved origin |
| `ARCHIVE-MISSING` (Resolved) | 3 | `frpc-adsprpc`, `msm-eva`, `stub_dlkm`: missing from the original 18-pack, subsequently restored into `external/{fastrpc-dsp,eva-msm,stub-codecs}` and build-verified | Restored and verified in the 149-module build |

### 2. Archive & Directory Inventory

| Directory | Files | Source Files | License Summary | Status |
| --- | ---: | ---: | --- | --- |
| `audio-kernel-ar` | 400 | 341 | GPL-2.0-only (NOTICE present) | PASS (with community-mirror disclosure) |
| `dataipa-7239069` | 378 | 312 | GPL-2.0-only + BSD-3-Clause in 130 files | PASS |
| `display-drivers` | 358 | 313 | GPL-2.0-only (NOTICE present) | PASS (63-func OEM xOFP gap in `QCOM-OUTLIERS-AUDIT.md`) |
| `graphics-kernel` | 194 | 166 | GPL-2.0-only | PASS (I4 delta applied) |
| `meizu-modules` | 97 | 39 | GPL-2.0-only | PASS |
| `mmrm-driver` | 48 | 36 | GPL-2.0-only | PASS |
| `modules-src` | 745 | 493 | Mixed: GPL-2.0 / BSD-3 / `vl53l1` ST+BSD-3 dual | CONDITIONAL (elect BSD-3-Clause for `vl53l1`) |
| `msm-ext-display` | 3 | 1 | GPL-2.0-only | PASS |
| `nxp-driver` | 27 | 17 | GPL-2.0-only (LICENSE present) | PASS |
| `qca` | 6,148 | 5,971 | Qualcomm ISC-style permissive + 6 Dual BSD/GPL | PASS (retain ISC text) |
| `securemsm-kernel` | 104 | 92 | GPL-2.0-only | PASS |
| `sync-fence` | 3 | 1 | GPL-2.0-only | PASS |
| `synx-kernel` | 33 | 27 | GPL-2.0-only | PASS |
| `touch-drivers` | 166 | 149 | GPL-2.0-only / GPL-2.0-or-later; `raydium` Dual BSD/GPLv2 fw header | PASS (retain headers) |
| `video-driver` | 119 | 111 | GPL-2.0-only | PASS (I4 delta applied) |
| `wlan-platform` | 177 | 50 | GPL-2.0-only | PASS |
| `camera-kernel` (added) | 597+ | 590+ | GPL-2.0-only (DW9784 OIS firmware decoupled) | PASS |
| `fastrpc-dsp` / `eva-msm` / `stub-codecs` (added) | 280 | 260+ | GPL-2.0-only | PASS |

### 3. Special Licensing Notes

1. **`modules-src/vl53l1/**` (56 files):** Dual-licensed under STMicroelectronics Proprietary or BSD-3-Clause. Redistribute under BSD-3-Clause with dual headers intact; never relabel as GPL-2.0-only.
2. **`touch-drivers/raydium/rad_fw_image_30.h`:** 381 KB embedded firmware hex array under a Dual BSD/GPLv2 header. Retain the header verbatim or exclude pending review.
3. **`qca/`:** Qualcomm ISC-style permissive license across 5,567 files; do not relabel the directory as GPL-2.0.
4. **35 audio modules (`audio-kernel-ar`):** Declared commit `b25e24e65224ca1d7a820c1b663687d4cfbd66ad` returned HTTP 404 on official CodeLinaro; sourced from unsigned community mirror `meizu-8650-kernel` (tree `fbce5a263af02895db8fda42f46537ecc730b7ed`).
