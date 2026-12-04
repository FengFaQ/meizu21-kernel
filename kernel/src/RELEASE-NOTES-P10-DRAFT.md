# RELEASE NOTES — P10 CANDIDATE DRAFT（未发布）

> **状态：DRAFT / NOT PUBLISHED / CANDIDATE NOT STABLE**
> 本文件是候选分支的发布说明草稿，**不是**已发布版本说明。
> 历史发布资产 `v1.0-m2461-flyme12.6`（tag 对象 `965aced9e` → `b6abd4b7b`）及其
> `RELEASE-NOTES.md`、`Image`、`Module.symvers`、`SHA256SUMS` **保持原字节不动**。
> 本文件**不覆盖**、**不重写**、**不重新打包**任何 v1.0 资产。

- 草稿日期：2026-11-28
- 基线（已发布 v1.0）：`b6abd4b7b5b284807d76efdf296d97798206ea20`（46 提交，线性，tag `v1.0-m2461-flyme12.6`）
- 候选：`codex/p10-integration`（P10-I1 pinned tree；构建产物由 I1 批次生成，哈希/日志见 I1 报告与构建收据）
- 交付状态：**INCOMPLETE**（不是 COMPLETE，不是 DEVICE-VERIFIED）

---

## 0. 一句话结论

I1 整合候选从 pinned tree 离线构建；**未做设备测试**，A19 仍 = **FAIL**（P8b 基线）。
boot AVB 未重签，本候选的判定以自身 Image 实测为准（签名身份未知则 BLOCKED）；
稳定性仍存在**未判定（flaky）**的相机冻结。因此本候选**不得发布为正式版**，
也**不得表述为“AVB 通过”/ COMPLETE / DEVICE-VERIFIED**。

---

## 1. 与已发布 v1.0 的关系

| 项 | v1.0（已发布，冻结） | P10 候选（本分支） |
|---|---|---|
| 提交 | `b6abd4b7b`（46 提交，tag `v1.0-m2461-flyme12.6`） | `b6abd4b7b` + 本文档所在追加提交 |
| 构建产物 | `Image e9ddfd76…` / `Module.symvers 8e588220…`（由 `3f6020ba7` 构建） | **I1 从 pinned tree 重建**（哈希见 I1 报告）；**不复用** v1.0 产物 |
| 设备验收 | 历史自报 A19 10/10 | **A19 = FAIL（P8b 基线）** |
| boot AVB | 未重签（历史发布说明已述及） | **未重签；对 I1 自身 Image 实测判定；签名身份未知 ⇒ BLOCKED** |
| 状态 | 已发布 | **DRAFT / 未稳定 / 不发布** |

说明：`b6abd4b7b` 是 `3f6020ba7`（= 内部主线 `d632151a2`，tree `12381c75…`）之上的**打包提交**
（新增 `m2461_defconfig`、`kmi_symbol_list_full.raw`、`tools/mz21/make-boot-img.py`、双语 `README.md`，
以及 3 个驱动文件的注释清理）。`Image` 与 `Module.symvers` **不是从 `b6abd4b7b` 构建的**，
因此“发布源 = 构建源”**未证明**；二进制绑定仍为 `d632151a2` / `3f6020ba7`。

---

## 2. 口径更正（相对 v1.0 发布资产）

以下是 P10 审计确认的错误口径，候选分支文档已更正；**v1.0 历史资产保留原字节**。

### 2.1 系统版本

| 位置 | v1.0 原文 | 正确值 |
|---|---|---|
| 发布 README 标题 | `Linux 6.1.25 / Android 14 / KMI 11` | `Linux 6.1.25-android14-11 (KMI 11) / device userspace Android 16` |
| 发布 RELEASE-NOTES | `Flyme 12.6.0.0A（Android 14，GKI，KMI 11）` | `Flyme 12.6.0.0A（设备用户态 Android 16；原厂内核 6.1.25-android14-11，GKI，KMI 11）` |

三口径必须分开：设备用户态 = **Android 16**；原厂内核分支 = `6.1.25-android14-11`；
AOSP LLVM 工具链分支 = `android-14`（工具链源码分支，不是系统版本）。

### 2.2 P8d 实测口径

v1.0 发布资产写“后续 3 轮 × 600 s 复测未复现”“连续 ≥600 s”。
实测为**单次会话、uptime 605 s、同一会话内 3 段相机**（3 轮开相机 / 3 张照片 / 3 次 CAM-ISP First SOF）。
“3 轮 × 600 s”与“连续 ≥600 s”均**不成立**。

### 2.3 A19 计数

P8b 矩阵实际为 **PASS=7**（`#1,#2,#4,#6,#7,#8,#9`）/ **PARTIAL=1**（`#3`）/ **FAIL=2**（`#5` 相机、`#10` R1）。
历史文本“6 项 PASS”“其余 6 项实测 PASS”少计 1 项；P10 视图按 7/1/2 计，A19 仍为 **FAIL**。

---

## 3. AVB 边界（重点，禁止误读）

- 候选 boot **未重新签 AVB**：只替换原厂 boot 容器内的内核载荷，保留原厂 header / vbmeta / footer 字节。
- 原厂 vbmeta 的 `SHA256_RSA4096` **签名结构本身有效**，但其中的 `boot` **hash descriptor 摘要**针对原厂镜像；
  替换内核载荷后摘要失配，离线 `avbtool verify_image` → **`sha256 digest of boot.img does not match digest in descriptor`**。
- 覆盖缺口：hash descriptor 覆盖 **33,898,496 B**；候选 `Original image size` = **34,107,392 B**；
  差 **208,896 B**，其中 **207,360 B** 为描述符未覆盖的载荷，**1,536 B** 为 AVB footer/填充。
- 结论：boot 分区在 AVB 意义上**不可信（untrusted）**。
- **禁止表述为“AVB 通过”/“AVB 验证通过”/“签名校验通过”。**
- 设备状态记录（仅陈述，不作因果归属）：P6a 历史状态为 `orange`/`unlocked`；
  Codex 留存的 P8b 日用机证据为 `green`/`locked` 且 boot 哈希 `a4e43215`；离线 AVB 校验 FAIL；
  green/locked 下为何仍能启动**原因未知**。

---

## 4. 验收状态（A1–A20，候选视图）

| 状态 | 数量 | 条目 |
|---|---:|---|
| PASS | 2 | A2（`__ksymtab` 名集 + CRC 6,501/6,501）、A20（归档完整性） |
| FAIL | 1 | **A19（逐子系统真机对照，P8b 基线）** |
| PARTIAL | 17 | A1、A3–A18 |

- **DELIVERY: INCOMPLETE**
- A7 = PARTIAL：模块签名机制等效、56/56 验签；原厂私钥 `UNKNOWN/BLOCKED`；boot AVB 校验失败。
- A15 = PARTIAL：工具链 clang `6b0fedc0…` / ld.lld `b72afef3…` 与锁一致；但发布 HEAD `b6abd4b7b` 未重建。
- A19 = FAIL：P8b 有相机冻结与 R1 稳定性 FAIL 现场；P8d 单次 605 s / 3 段相机**未复现**，
  仅为“单次未复现”记录，**不升级 A19**、不构成通过证据。

可重跑生成视图（治理仓库）：`40-phase10/governance/A1-A20-CANDIDATE.md`
（由 `gen_a1a20.py` 生成；无候选构建收据时显式 `BINDING: NOT-BOUND` / `CANDIDATE: NOT-BUILT`）。

---

## 5. 稳定性与已知问题

1. **相机冻结（未判定 / flaky）**：P8b 出现“开相机后界面冻结”及 ANR 现场；P8d 单次 605 s、3 段相机未复现。
   需要独立复跑（≥2 次、含相机）才能定论。
2. **smcinvoke / SCM 楔死根因未判定**：P8c 推翻 P8b 归因；P8d 仍有 1 个 adci hung_task 记录。
3. **线性马达归属**：P8b/P8d 设备日志中的 `richtap_*` 来自**未触碰的原厂 `vendor_dlkm/qcom_hv_haptics.ko`**；
   P6-2 重建件（`realitytap_*`）只做离线 build/loadcheck，**从未上机**。
4. **kCFI 静态未解**：约 26,746 处间接调用点仍 `UNRESOLVED`；运行期 0 CFI 失败仅行为学佐证。
5. 上游源码为单一快照（`kernel.lnx.6.1.r2-rel`），未做 6.1.y 长期追平。

---

## 6. 构建与打包（与 v1.0 相同，未变）

```bash
export PATH=/path/to/toolchain/bin:$PATH
make ARCH=arm64 LLVM=1 LLVM_IAS=1 m2461_defconfig
make ARCH=arm64 LLVM=1 LLVM_IAS=1 -j$(nproc)
python3 tools/mz21/make-boot-img.py --stock-boot boot_a-stock.img \
    --kernel arch/arm64/boot/Image --out boot-m2461.img
fastboot flash boot_a boot-m2461.img
```

- 只刷 `boot_a`；不要触碰 `init_boot` / `vendor_boot` / `vbmeta*` / `vendor_dlkm` / `system_dlkm` / `dtbo`。
- 打包工具只搬运**用户自己设备固件中的**原厂 boot header / vbmeta / AVB footer 字节，不生成、不伪造签名。
- **不要**把“能启动”理解为“AVB 通过”。

---

## 7. 归档

- 源码归档（基线）：`mz21-kernel-m2461-p10-selfcontained.bundle`
  （256,801,632 B，sha256 `763cb30b…`，46 提交，自包含，可空仓库恢复）。
- 该归档对应**基线 `b6abd4b7b`**，**不是候选归档**；候选 bundle 状态 **PENDING**，
  等候选稳定（构建收据 + A1–A20 复核）后再生成。
- 许可索引中无 SPDX/无 `MODULE_LICENSE` 声明者一律记 `UNKNOWN`（未推断）。

---

## 8. 发布门槛（本稿未满足）

| # | 门槛 | 当前 |
|---|---|---|
| 1 | A19 真机对照 PASS（独立复跑，含相机与 R1） | **FAIL** |
| 2 | boot AVB 可信（重签或明确豁免并记录） | **FAIL（未重签）** |
| 3 | 候选构建收据 + 源码闭合（发布源 = 构建源） | **未绑定（NOT-BOUND）** |
| 4 | A1–A20 无 FAIL / 无关键 PARTIAL | **未满足**（FAIL=1，PARTIAL=17） |
| 5 | 稳定候选 bundle + 恢复实测 | **PENDING** |

在以上门槛满足前，本候选**不得**标 COMPLETE / DEVICE-VERIFIED，**不得**表述为“AVB 通过”。
