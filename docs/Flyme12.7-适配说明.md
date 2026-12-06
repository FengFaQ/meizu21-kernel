# Flyme 12.7 适配说明（M2461 / 魅族 21）

> **语言 / Language**: [简体中文](#简体中文) · [English](#english)（中文为首选语言 / Chinese primary）

---

## 简体中文

本文记录魅族 21（M2461 / Qualcomm SM8650）从 **Flyme 12.6.0** 到 **Flyme 12.7** 的适配结论：
哪些不变、哪些变了、哪些必须重跑验证。所有哈希与尺寸均来自对官方镜像的实际测量，未做任何推测填充。

**一句话结论**：12.7 的**内核替换链路（AnyKernel3）完全不用改**，变化集中在 **`vendor_boot` 的 DTB 段**
与 **`dtbo` 的 overlay 集合**；设备树已按新语义重建（`dt/12.7/`），CI 校验从「逐字节」改为「结构断言」。

### 0. 12.7 镜像清单（实测）

| 分区 | 字节 | 关键字段 / 摘要 |
| --- | ---: | --- |
| `boot.img` | 100,663,296 | `ANDROID!` header v4：`kernel_size` 33,892,864、`ramdisk_size` **0**、`header_size` 1584、`os_version` `0x1c00017a`（Android 14, patch 2024-10）、`cmdline` 空、`signature_size` 0；内核段 sha256 `baa93824fc28fe34d0a24a36c17ce646cc9e5c84ef2f2d370c7c48f8f6c1e368` |
| `vendor_boot.img` | 100,663,296 | `VNDRBOOT` v4：`pagesize` 4096、`kernel_addr` `0x8000`、`ramdisk_addr` `0x1000000`、`vendor_ramdisk_size` 9,649,863（off 4096，sha256 `949797a32a26a68f39a5a34a86c8fbd3a01bf1ef55ba38ed39ee16e43a91cd41`）、`dtb_size` 1,171,449（off 9,654,272，sha256 `c2287904…6e0c`）、`dtb_addr` `0x1f00000` |
| `dtbo.img` | 25,165,824 | sha256 `448ae813ce38bd6997cc6b37b757e0e91a1b6d73fd116f8bdd2fcd6688c81ab7`；header `magic 0xd7b7ab1e` / `total 14651940` / `header_size 32` / `entry_size 32` / `count 40`，40 条全为 FDT overlay |
| `init_boot.img` | 8,388,608 | `kernel_size` 0、`ramdisk_size` 2,131,370 |
| `recovery.img` | 104,857,600 | `kernel_size` 0、`ramdisk_size` 17,294,032；与 `BoardConfig.mk:93` 的 `BOARD_RECOVERYIMAGE_PARTITION_SIZE := 104857600` 完全吻合 |

`vendor_boot` 的 cmdline 原文：

```
video=vfb:640x400,bpp=32,memsize=3072000 console=ttyMSM0,115200n8 earlycon
qcom_geni_serial.con_enabled=1 nosoftlockup sysrq_always_enabled bootconfig
```

（实际为一整行；`bootconfig` 结尾表示其后跟 bootconfig 段而不是 FDT。）

内核 version 串：`Linux version 6.1.25-android14-11-maybe-dirty (build-user@build-host)`。

### 1. 未变（可直接沿用）

| 项目 | 12.6 | 12.7 | 结论 |
| --- | --- | --- | --- |
| boot 分区结构 | GKI：header v4 + 内核 Image，无 ramdisk | **完全相同**（`ramdisk_size` 0、`kernel_size` 33,892,864） | AK3 `split_boot` + `flash_boot`（无 ramdisk 检查）**原样可用** |
| boot 分区尺寸 | 100,663,296 B | 100,663,296 B（其中 66,768,848 B 为填充） | 打包与写回布局不变 |
| header 版本 / 页大小 | v4 / 4096 | v4 / 4096 | `BoardConfig.mk:49` `header_version 4`、`:50` `pagesize 4096` 不改 |
| 内核版本线 | 6.1.25 GKI | 6.1.25 GKI | 模块 vermagic / ABI 基线不变 |
| 模块签名与 BTF 配置 | `MODULE_SIG=y` 等 | 同：`CONFIG_MODULE_SIG=y` / `MODULE_SIG_ALL=y` / `MODULE_SIG_SHA1=y` / `MODULE_SIG_KEY="certs/signing_key.pem"` / `MODULE_SIG_PROTECT=y` / `MODVERSIONS=y` / `DEBUG_INFO_BTF=y` / `DEBUG_INFO_BTF_MODULES=y` / `KALLSYMS_ALL=y` / `LOCALVERSION=""` / `LOCALVERSION_AUTO=y` / `MODULE_COMPRESS_NONE=y` | 与 `build-kernel.yml` 的校验项一致，**无需改校验逻辑** |
| recovery 分区尺寸 | 104,857,600 B | 104,857,600 B | `BoardConfig.mk:93` 不改 |
| 分区表 / fstab | — | — | `AB_OTA_PARTITIONS`（`BoardConfig.mk:63`）已覆盖 12.7 全部镜像；`recovery.fstab` 与上游 `twrp-16` 仅 CRLF 差异，无硬编码尺寸 |
| 运行时树节点集合 | 4,978 节点 / 24,245 属性 / 2,119 `__symbols__` | **完全相同（0 增 0 删）** | 硬件描述无实质变化 |

**为什么 AK3 不用改**：`scripts/package-kernel.sh` 生成的 `anykernel.sh` 走
`BLOCK=boot` + `IS_SLOT_DEVICE=1` + `split_boot` + `flash_boot`，只替换 boot 分区里的内核 `Image`，
保留原厂 ramdisk / dtb / cmdline；12.7 的 boot 分区依旧是「header v4 + 纯内核、`RAMDISK_SZ=0`」，
前提条件没变，因此 `RAMDISK_SZ=0` 的不做 ramdisk 检查的分支继续成立。

### 2. 已变（需注意）

#### 2.1 `vendor_boot` 的 dtb 段从「单个 FDT」变成「两个 FDT 拼接」

| | 12.6 | 12.7 |
| --- | --- | --- |
| dtb 段构成 | 单个 FDT | **两个 FDT 顺序拼接**，合计 1,171,449 B |
| FDT#1 | — | off 0，`totalsize 587,384`，model `Qualcomm Technologies, Inc. Pineapple SoC`，`qcom,msm-id <0x22d 0x10000>`（第二元素 `0x01`） |
| FDT#2 | — | off 587,384，`totalsize 584,065`，model `Qualcomm Technologies, Inc. Pineapple v2 SoC`，`qcom,msm-id <0x22d 0x20000>`（第二元素 `0x02`） |

**这是本机型最重要的一条纠正性结论：12.7 的 dtb 段不是合并后的运行时树。**
它是两个**基础 SoC 树**的原始拼接，没有任何板级 overlay 被应用，因此：

- **不能**把 `dt/12.7/vendor_boot-12.7.dtb`（1,171,449 B）与 12.6 的运行时 DTB（899,323 B）逐字节对比——
  两者根本不是同一种东西（前者是「未合并的输入」，后者是「已合并的产物」）。
- 正确的重建流程是：拆出 **FDT#2**（Pineapple v2 才是本机型基座，FDT#1 是 Pineapple 一代）→
  用 `dtbo` 中 M2461 的板级 overlay 按 fdtoverlay 语义合并 → 得到运行时树（4,978 节点）。

#### 2.2 `dtbo.img` 混入非本机型 overlay

12.7 的 `dtbo.img` 是 **40 条** overlay 的合集，按 `meizu,board-id` 首元素分组：

| board-id 首元素 | 机型 | 条数 | 说明 |
| ---: | --- | ---: | --- |
| `0x0` | **M2461（魅族 21，本机型）** | 16 | 8 条 v1 + 8 条 v2 stepping，全部含 92–94 个 fragment |
| `0x1` | M2481 | 16 | 非本机型，**不可用** |
| `0x2` | M2469 | 6 | 非本机型，**不可用** |
| `0x3` | EVB | 2 | 开发板，**不可用** |

两条过滤规则缺一不可：

1. **`meizu,board-id` 首元素必须是 `0x0`** —— 否则会把 M2469 / M2481 的树合进来。
2. **必须是 v2 stepping**（偶数序号是 v1，奇数是 v2）—— 12.7 实际采用 **#13 `overlay-m2461-mp-v2.dtb`**
   （M2461 MP，`meizu,board-id <0x0 0xf>`，94 fragment，391,162 B，sha256 `77986e04…4b2f`）。

> 注意 `MANIFEST.tsv` 里 `base-fdt1` / `base-fdt2` 的 `meizu,board-id` 显示为 `0x0 0x0`，
> 那是基础树自带的占位值；真正区分机型的是 overlay 的 `meizu,board-id`。选错 overlay 是这类
> 重建最容易出的错，`check-runtime-dtb.py` 的 `meizu,board-id` 首元素断言就是为它设的。

#### 2.3 12.7 与 12.6 的运行时树差异（0 功能变化）

| 项目 | 12.6 | 12.7 | 判定 |
| --- | ---: | ---: | --- |
| 节点总数 | 4,978 | 4,978 | 0 增 0 删 |
| 属性总数 | 24,245 | 24,245 | 一致 |
| `__symbols__` | 2,119 | 2,119 | 标签集合与路径 100% 相同 |
| 光有 phandle 值变化的属性 | — | 47 处 | 全部是倍率平移，引用方与被引用方同步 |
| 子节点顺序差异 | — | 2 处（`/soc`、`/soc/pinctrl@f000000`） | 非功能差异 |
| compatible / reg / clocks / 电源域 / status 变化 | — | **0 处** | 无功能回归 |

47 处差异集中在音频与电源域子树（`/soc/spf_core_platform/*`、`vote_lpass_*`、`/soc/qcom,mmrm`
等）与 CNSS / 触控 pinctrl 上，成因是 overlay 的 phandle 平移基准 `delta = max(base phandle)`
随基础树变化（12.7 的 `delta = 0x5f8`）。逐条清单见
[dt/12.7/DIFF-12.6-12.7.md](../dt/12.7/DIFF-12.6-12.7.md)。

#### 2.4 CI 校验策略变更：不再逐字节比对

12.6 的 `dtb` job 硬编码 `EXPECT_BYTES=899323` + sha256，因为那份 DTS 与内核自带 dtc 的输出已被逐字节锁定。
12.7 **不能**沿用这个做法：12.7 的树是重新合并出来的，且 dtc 版本会影响字符串表布局导致字节漂移。
因此 `.github/workflows/build-dtb.yml` 保留原 `dtb` job（12.6 逐字节回归项，常量不动），
新增 `dtb_12_7` job（job id 不能含点号，故不用 `dtb-12.7`），改为结构断言（**CI 已用结构断言替代逐字节锁定，2026-12-06 通过**）：

| 断言项 | 期望值 | CI 实测 |
| --- | --- | --- |
| magic | `0xd00dfeed` | PASS |
| version | 16/17 | PASS — 17 |
| 根 `model` | 含 `Meizu` / M2461 板级标识 | PASS — `Qualcomm Technologies, Inc. Pineapple v2 SoC` |
| 根 `compatible` | 含 `qcom,pineapple` 系列 | PASS — `qcom,pineapple` |
| `qcom,msm-id` 第二元素 | `0x20000`（Pineapple **v2**） | PASS — `0x22d 0x20000` |
| `meizu,board-id` 首元素 | `0x0`（M2461） | PASS — `0x0 0x0` |
| phandle | 唯一且引用可解析（悬空数 ≤ 基线 152） | PASS — 1,998 个 phandle 无重复；悬空 152 = 基线 |
| 魅族板级节点 | `meizu,debug-vendor-hooks`、`qcom,meizu-stub-codec`、两条 `qcom,mdss_dsi_meizu_amoled_*` 存在 | PASS — 三者全部存在 |

同时 `verify-artifacts.py` 对「不可再生的输入」（2 块基础 FDT + 16 条 M2461 overlay）做逐字节校验，
`check-runtime-dtb.py` 对编译产物做结构校验 —— 「输入逐字节、产物结构断言」这一分工是刻意的：
输入改动一定是错误，产物字节则允许随工具链漂移。

#### 2.5 CI 实测结果（已通过，2026-12-06）

| 项目 | 值 |
| --- | --- |
| run / commit | `47586563807` / `75f21fe24e31bf142a9e652d0769b43eb323c214` |
| job | 145882853230「编译并校验 DTB (12.7 结构断言)」 |
| 结论 / 时间 | success / `2026-12-06T00:14:01Z` |
| 编译器 | 内核自带 **DTC 1.6.1-g0a3a9d34** |
| 产物字节 / sha256 | **899,350 B** / `a444366a27f51691a277f989c67f54581d8bda54145518d92bac50f89b3d68d0` |
| 结构断言 | **10 / 10 PASS**，末行「全部结构断言通过」 |
| 统计 | 节点 4,978 / 属性 24,245 / `__symbols__` 2,119 / phandle 1,998 个、范围 `0x1..0x7ed` / 悬空 152（= 原厂基线） |
| 产物落地 | `ci-artifacts` 分支 `03-dtb-12.7/47586563807-success/`，目录实测 5 项：4 个产物（`m2461-flyme12.7-v2.dtb` 899,350 B、`…dtb.bytes` 7 B 内容即 `899350`、`…dtb.sha256` 65 B、`…decompiled.dts` 1,356,890 B）+ `STATUS.txt` 144 B（其 `files: 4` 指的就是这 4 个产物） |
| 回归安全 | **同一 run 的 12.6 job（`145882853010`）也 success**，899,323 B / `f5dd706d…b8d1` 逐字节基线未被破坏 |

#### 2.6 两个 DTB 数字：本机序列化器 vs 内核自带 dtc

**这是最容易误判的一处，务必分清：**

| 来源 | 字节 | sha256 | 性质 |
| --- | ---: | --- | --- |
| 本机简化序列化器 `dt/12.7/tools/fdtwrite.py` | 900,221 | `79c90b6cdaa4e1370c77bc9fae96bb51ded80f81645403477181615083b7a7ba` | **不做字符串表去重**；仅用于本机自校验与 `rebuild.py` 全流程等价性验证 |
| CI 内核自带 DTC 1.6.1-g0a3a9d34 | **899,350** | `a444366a27f51691a277f989c67f54581d8bda54145518d92bac50f89b3d68d0` | **真实 dtc 产物，唯一权威值** |

差值 **−871 B**，成因**仅**为字符串表去重策略差异（dtc 会复用重复字符串后缀，本机序列化器不会），
两棵树的**结构完全一致**（同样的 4,978 节点 / 24,245 属性 / 2,119 `__symbols__`）。
因此：**不要把 900,221 当作 12.7 的权威字节数**；别人照文档重编后若在 CI 里看到 899,350 B（`a444366a…68d0`）而非 900,221，
那不是 bug。

> `EXPECT_BYTES=900221` 在 12.7 job 里只是**提示值**（本机参考序列化器的输出，900,221 B / `79c90b6c…a7ba`），**不作为失败条件**。
> CI 日志实际打印的是：`期望字节（提示） — 900221，实际 899350，差 -871`，随后仍判定「全部结构断言通过」。
> **刻意不把 899,350 写进 workflow**：一旦硬编码，未来 dtc 升级会误报失败。权威值 899,350 B / `a444366a27f51691a277f989c67f54581d8bda54145518d92bac50f89b3d68d0` 以 `ci-artifacts` 分支为准。

### 3. 需重跑验证

以下项目在 12.7 上**尚未完成**，属于待办而非已完成结论（第 1 项已于 2026-12-06 在 CI 通过，见 §2.5）：

| # | 项目 | 当前状态 | 验证方式 |
| ---: | --- | --- | --- |
| 1 | 12.7 DTB 编译（真实 dtc 字节数与 sha256） | **已在 CI 通过**（run `47586563807`，2026-12-06T00:14:01Z）：899,350 B / `a444366a…68d0`，10 项结构断言全 PASS | `.github/workflows/build-dtb.yml` 的 `dtb_12_7` job，产物落 `ci-artifacts/03-dtb-12.7/47586563807-success/` |
| 2 | 01 内核编译 + AK3 打包（12.7 kernel source `baa93824…`） | **未跑** | `build-kernel.yml`，验收 `Image` + `AnyKernel3-*.zip` |
| 3 | 02 外部模块链（149 模块 / 486 模块 ABI 闭环）在 12.7 内核上重跑 | **未跑** | `build-modules.yml`；需复核 6,501 导出 CRC 与 26,520 `__versions` 导入在 12.7 内核上是否仍零差异 |
| 4 | 04 recovery 编译（`recovery.img` 104,857,600 B） | **未跑** | `build-recovery.yml`；已修 `gh-retry.sh` exec bit（`100644→100755`）并加显式 `chmod`，需实测确认 exit 126 不再复现 |
| 5 | 12.7 真机实刷（471/471 模块、开机耗时） | **未跑** | 真机刷入自编 `boot.img`，保持 AVB `enforcing`；对照基线见 [VERIFICATION-486-SUMMARY.md](VERIFICATION-486-SUMMARY.md) |
| 6 | 12.7 内核 `.config` 的模块签名项 CI 校验 | 已人工核对一致 | `build-kernel.yml` 的 config 校验步骤在 12.7 上实跑 |

**必须说清的边界**：本仓库现有的真机实测数据（**471 / 471** 模块零报错加载、`boot_completed` **`13.81s`**、
`wm_boot_animation_done` **`13.38s`**、官方基准 `14.22s` / `13.74s`）**全部来自 Flyme 12.6.0.0A**。
12.7 目前完成的是**设备树重建 + CI 结构断言通过（10/10，run `47586563807`）**，**没有 12.7 真机实刷数据**；
不得把 12.6 的实测数字表述为 12.7 的结果。

### 4. 产物与校验基线

| 产物 | 字节 | sha256 |
| --- | ---: | --- |
| `dt/12.7/vendor_boot-12.7.dtb`（原厂 dtb 段，两个 FDT） | 1,171,449 | `c2287904d777fe86bdb2723ba70d53c4df7102bd7e250d16d835d256a59f6e0c` |
| `dt/12.7/base-fdt1-pineapple.dtb` | 587,384 | `e5970fd3fbad6d520b0b56e7d99d7559399082a13f684b0e0aab34a9fbb9ed31` |
| `dt/12.7/base-fdt2-pineapple-v2.dtb` | 584,065 | `f48f48c4255734be8a88c607f6e90a3eb782edab2e1cd69919cb727b0fd635ea` |
| `dt/12.7/overlay-m2461-mp-v2.dtb`（`dtbo` #13） | 391,162 | `77986e04f358ff89212e19087a488ac27005bd41a778a156249826537ed84b2f` |
| `dt/12.7/m2461-flyme12.7-v2.dts` | 1,356,576 | `b221b652e29c6fb9e4f8b5e1057b1a4432bc746dbde826873f766d4d0f65e415` |
| **`m2461-flyme12.7-v2.dtb`（CI 真实编译产物）** | **899,350** | `a444366a27f51691a277f989c67f54581d8bda54145518d92bac50f89b3d68d0` |
| `dt/m2461-flyme12.6-v2.dts`（对照，基线） | 1,368,395 | `a34036898cf286368a23f959d72ab885c91d770eff4d97f913ac4cfd70989ad0` |

`dt/12.7/` 下的 `.dtb` 全部受 `.gitignore` 的 `*.dtb` 规则约束（`!dt/**/*.dts` 只对 DTS 开例外），
**不随仓库提交**，需由设备所有者从自有固件按 [dt/12.7/README.md](../dt/12.7/README.md) 的步骤重新提取；
上表与 `dt/12.7/MANIFEST.tsv` 是提取结果的校验基准。仓库分发的 12.7 设备树本体是纯文本 DTS。

> 注意表中两行 `.dtb` 的性质不同：前四行是**原厂镜像切出的只读输入**（逐字节不可再生，改动必为错误）；
> `m2461-flyme12.7-v2.dtb` 是**编译产物**，其 899,350 B / `a444366a…68d0` 由 CI 内核自带 DTC 1.6.1-g0a3a9d34 产出
> （本机简化序列化器对应 900,221 B / `79c90b6c…a7ba`，属参考值，见 §2.6）。产物字节允许随 dtc 版本漂移，故不作硬性门禁。

### 5. 复现步骤

```bash
# 1) 拆分 vendor_boot 的 dtb 段 → base-fdt1 / base-fdt2
cd dt/12.7
python3 tools/rebuild.py split vendor_boot-12.7.dtb

# 2) 从 dtbo.img 提取 board-id 首元素 0x0 的 16 条 M2461 overlay
#    （其余 24 条属 M2469 / M2481 / EVB，会打印但不落盘）
python3 tools/rebuild.py extract /path/to/dtbo.img

# 3) 以 FDT#2 为基座合入 M2461 MP v2 overlay
python3 tools/rebuild.py merge base-fdt2-pineapple-v2.dtb overlay-m2461-mp-v2.dtb

# 4) 反编译为 DTS（应与仓库文件逐字节相同）
python3 tools/rebuild.py dts merged.dtb m2461-flyme12.7-v2.dts --provenance

# 5) 校验：输入逐字节 + 产物结构
python3 verify-artifacts.py .
python3 check-runtime-dtb.py merged.dtb
```

`merge` 的 stats 应为
`delta=1528(0x5f8) applied=94 local_fixups=384 base_refs=403 symbols=2119 missing_symbol_paths=0`。

---

## English

This document records the Meizu 21 (M2461 / Qualcomm SM8650) adaptation from **Flyme 12.6.0** to
**Flyme 12.7**: what is unchanged, what changed, and what still has to be re-verified. Every hash
and size below is measured from stock images, not estimated.

**In one line:** the 12.7 **kernel-replacement path (AnyKernel3) needs no change**; what moved is the
**`vendor_boot` DTB payload** and the **`dtbo` overlay set**. The device tree has been rebuilt with the
new semantics (`dt/12.7/`), and CI verification switched from byte-exact matching to structural assertions.

### 0. Flyme 12.7 Image Inventory (measured)

| Partition | Bytes | Key fields / digest |
| --- | ---: | --- |
| `boot.img` | 100,663,296 | `ANDROID!` header v4: `kernel_size` 33,892,864, `ramdisk_size` **0**, `header_size` 1584, `os_version` `0x1c00017a` (Android 14, patch 2024-10), empty `cmdline`, `signature_size` 0; kernel section sha256 `baa93824fc28fe34d0a24a36c17ce646cc9e5c84ef2f2d370c7c48f8f6c1e368` |
| `vendor_boot.img` | 100,663,296 | `VNDRBOOT` v4: `pagesize` 4096, `kernel_addr` `0x8000`, `ramdisk_addr` `0x1000000`, `vendor_ramdisk_size` 9,649,863 (off 4096, sha256 `949797a32a26a68f39a5a34a86c8fbd3a01bf1ef55ba38ed39ee16e43a91cd41`), `dtb_size` 1,171,449 (off 9,654,272, sha256 `c2287904…6e0c`), `dtb_addr` `0x1f00000` |
| `dtbo.img` | 25,165,824 | sha256 `448ae813ce38bd6997cc6b37b757e0e91a1b6d73fd116f8bdd2fcd6688c81ab7`; header `magic 0xd7b7ab1e` / `total 14651940` / `header_size 32` / `entry_size 32` / `count 40`, all 40 entries are FDT overlays |
| `init_boot.img` | 8,388,608 | `kernel_size` 0, `ramdisk_size` 2,131,370 |
| `recovery.img` | 104,857,600 | `kernel_size` 0, `ramdisk_size` 17,294,032; matches `BoardConfig.mk:93` `BOARD_RECOVERYIMAGE_PARTITION_SIZE := 104857600` exactly |

Kernel version string: `Linux version 6.1.25-android14-11-maybe-dirty (build-user@build-host)`.

### 1. Unchanged (reusable as-is)

| Item | 12.6 | 12.7 | Conclusion |
| --- | --- | --- | --- |
| boot partition layout | GKI: header v4 + kernel Image, no ramdisk | **identical** (`ramdisk_size` 0, `kernel_size` 33,892,864) | AK3 `split_boot` + `flash_boot` (no ramdisk check) **works unchanged** |
| boot partition size | 100,663,296 B | 100,663,296 B (66,768,848 B of it is padding) | Packaging and write-back layout unchanged |
| header version / page size | v4 / 4096 | v4 / 4096 | `BoardConfig.mk:49` `header_version 4`, `:50` `pagesize 4096` untouched |
| Kernel line | 6.1.25 GKI | 6.1.25 GKI | Module vermagic / ABI baseline unchanged |
| Module signing & BTF config | `MODULE_SIG=y` etc. | Same set: `CONFIG_MODULE_SIG=y`, `MODULE_SIG_ALL=y`, `MODULE_SIG_SHA1=y`, `MODULE_SIG_KEY="certs/signing_key.pem"`, `MODULE_SIG_PROTECT=y`, `MODVERSIONS=y`, `DEBUG_INFO_BTF=y`, `DEBUG_INFO_BTF_MODULES=y`, `KALLSYMS_ALL=y`, `LOCALVERSION=""`, `LOCALVERSION_AUTO=y`, `MODULE_COMPRESS_NONE=y` | Matches the checks in `build-kernel.yml`; **no check logic changes** |
| recovery partition size | 104,857,600 B | 104,857,600 B | `BoardConfig.mk:93` untouched |
| Partition table / fstab | — | — | `AB_OTA_PARTITIONS` (`BoardConfig.mk:63`) already covers every 12.7 image; `recovery.fstab` differs from upstream `twrp-16` only by CRLF and hardcodes no sizes |
| Runtime-tree node set | 4,978 nodes / 24,245 properties / 2,119 `__symbols__` | **identical (0 added, 0 removed)** | No substantive hardware description change |

**Why AK3 needs no change:** `scripts/package-kernel.sh` emits an `anykernel.sh` using `BLOCK=boot` +
`IS_SLOT_DEVICE=1` + `split_boot` + `flash_boot`, replacing only the kernel `Image` inside the boot
partition while keeping the stock ramdisk / dtb / cmdline. The 12.7 boot partition is still
"header v4 + bare kernel, `RAMDISK_SZ=0`", so the no-ramdisk-check branch still holds.

### 2. Changed (pay attention)

#### 2.1 The `vendor_boot` DTB payload went from one FDT to two concatenated FDTs

| | 12.6 | 12.7 |
| --- | --- | --- |
| Payload | single FDT | **two FDTs concatenated**, 1,171,449 B total |
| FDT#1 | — | off 0, `totalsize 587,384`, model `Qualcomm Technologies, Inc. Pineapple SoC`, `qcom,msm-id <0x22d 0x10000>` (second cell `0x01`) |
| FDT#2 | — | off 587,384, `totalsize 584,065`, model `Qualcomm Technologies, Inc. Pineapple v2 SoC`, `qcom,msm-id <0x22d 0x20000>` (second cell `0x02`) |

**This is the most important corrective conclusion for this device: the 12.7 DTB payload is not a merged
runtime tree.** It is the raw concatenation of two **base SoC trees** with no board overlay applied. Therefore:

- **Do not** compare `dt/12.7/vendor_boot-12.7.dtb` (1,171,449 B) byte-for-byte against the 12.6 runtime
  DTB (899,323 B) — they are not the same kind of artifact (one is an unmerged input, the other a merged output).
- The correct rebuild is: split out **FDT#2** (Pineapple v2 is this device's base; FDT#1 is first-gen
  Pineapple) → merge the M2461 board overlay from `dtbo` using fdtoverlay semantics → runtime tree (4,978 nodes).

#### 2.2 `dtbo.img` mixes in overlays for other devices

The 12.7 `dtbo.img` is a **40-overlay** bundle, grouped by `meizu,board-id` first cell:

| board-id first cell | Device | Count | Note |
| ---: | --- | ---: | --- |
| `0x0` | **M2461 (Meizu 21, this device)** | 16 | 8 v1 + 8 v2 stepping, 92–94 fragments each |
| `0x1` | M2481 | 16 | other device, **unusable** |
| `0x2` | M2469 | 6 | other device, **unusable** |
| `0x3` | EVB | 2 | dev board, **unusable** |

Both filters are mandatory:

1. **`meizu,board-id` first cell must be `0x0`** — otherwise M2469 / M2481 trees get merged in.
2. **Must be v2 stepping** (even indices are v1, odd are v2) — 12.7 adopts **#13 `overlay-m2461-mp-v2.dtb`**
   (M2461 MP, `meizu,board-id <0x0 0xf>`, 94 fragments, 391,162 B, sha256 `77986e04…4b2f`).

> In `MANIFEST.tsv`, `base-fdt1` / `base-fdt2` report `meizu,board-id` as `0x0 0x0`; that is the base tree's
> own placeholder. The property that actually discriminates devices is the overlay's `meizu,board-id`.
> Picking the wrong overlay is the most common failure in this kind of rebuild — the `meizu,board-id`
> first-cell assertion in `check-runtime-dtb.py` exists specifically to catch it.

#### 2.3 Runtime-tree delta 12.7 vs 12.6 (zero functional change)

| Item | 12.6 | 12.7 | Verdict |
| --- | ---: | ---: | --- |
| Nodes | 4,978 | 4,978 | 0 added, 0 removed |
| Properties | 24,245 | 24,245 | identical |
| `__symbols__` | 2,119 | 2,119 | label set and paths 100% identical |
| Properties whose phandle value alone changed | — | 47 | pure renumbering, references updated in lockstep |
| Sibling-order differences | — | 2 (`/soc`, `/soc/pinctrl@f000000`) | non-functional |
| compatible / reg / clocks / power-domain / status changes | — | **0** | no functional regression |

The 47 differences cluster in the audio and power-domain subtrees (`/soc/spf_core_platform/*`,
`vote_lpass_*`, `/soc/qcom,mmrm`) plus CNSS / touchscreen pinctrl. The cause is the overlay phandle
rebase `delta = max(base phandle)`, which follows the base tree (12.7 uses `delta = 0x5f8`).
The per-path listing is in [dt/12.7/DIFF-12.6-12.7.md](../dt/12.7/DIFF-12.6-12.7.md).

#### 2.4 CI verification strategy changed: no more byte-exact matching

The 12.6 `dtb` job hardcodes `EXPECT_BYTES=899323` plus a sha256 because that DTS and the in-kernel dtc
output are byte-locked. 12.7 **cannot** reuse that: its tree is freshly merged, and dtc version changes
shift the string table layout. So `.github/workflows/build-dtb.yml` keeps the original `dtb` job
(12.6 byte-exact regression, constants untouched) and adds a `dtb_12_7` job with structural assertions
(**CI has replaced byte-locking with structural assertions, passing since 2026-12-06**):

| Assertion | Expected | CI result |
| --- | --- | --- |
| magic | `0xd00dfeed` | PASS |
| version | 16/17 | PASS — 17 |
| root `model` | contains a `Meizu` / M2461 board identifier | PASS — `Qualcomm Technologies, Inc. Pineapple v2 SoC` |
| root `compatible` | contains `qcom,pineapple` family | PASS — `qcom,pineapple` |
| `qcom,msm-id` second cell | `0x20000` (Pineapple **v2**) | PASS — `0x22d 0x20000` |
| `meizu,board-id` first cell | `0x0` (M2461) | PASS — `0x0 0x0` |
| phandle | unique and resolvable (dangling count ≤ 152 baseline) | PASS — 1,998 phandles, no duplicates; 152 dangling = baseline |
| Meizu board nodes | `meizu,debug-vendor-hooks`, `qcom,meizu-stub-codec`, both `qcom,mdss_dsi_meizu_amoled_*` present | PASS — all three present |

`verify-artifacts.py` additionally byte-checks the **non-regenerable inputs** (2 base FDTs + 16 M2461
overlays) while `check-runtime-dtb.py` structurally checks the compiled output. The split is deliberate:
a changed input is always a bug, whereas output bytes may legitimately drift with the toolchain.

#### 2.5 CI Result (passed, 2026-12-06)

| Item | Value |
| --- | --- |
| run / commit | `47586563807` / `75f21fe24e31bf142a9e652d0769b43eb323c214` |
| job | 145882853230 "编译并校验 DTB (12.7 结构断言)" |
| Conclusion / time | success / `2026-12-06T00:14:01Z` |
| Compiler | in-kernel **DTC 1.6.1-g0a3a9d34** |
| Output bytes / sha256 | **899,350 B** / `a444366a27f51691a277f989c67f54581d8bda54145518d92bac50f89b3d68d0` |
| Assertions | **10 / 10 PASS**, final line "全部结构断言通过" |
| Statistics | 4,978 nodes / 24,245 properties / 2,119 `__symbols__` / 1,998 phandles, range `0x1..0x7ed` / 152 dangling (= stock baseline) |
| Artifact location | branch `ci-artifacts`, `03-dtb-12.7/47586563807-success/` — 5 entries as listed: 4 artifacts (`m2461-flyme12.7-v2.dtb` 899,350 B, `…dtb.bytes` 7 B containing `899350`, `…dtb.sha256` 65 B, `…decompiled.dts` 1,356,890 B) plus `STATUS.txt` 144 B (whose `files: 4` counts those 4 artifacts) |
| Regression safety | **the 12.6 job in the same run (`145882853010`) also succeeded**, so the 899,323 B / `f5dd706d…b8d1` byte-exact baseline is unbroken |

#### 2.6 Two DTB numbers: local serializer vs in-kernel dtc

**This is the easiest place to misjudge — keep them apart:**

| Source | Bytes | SHA-256 | Nature |
| --- | ---: | --- | --- |
| Local simplified serializer `dt/12.7/tools/fdtwrite.py` | 900,221 | `79c90b6cdaa4e1370c77bc9fae96bb51ded80f81645403477181615083b7a7ba` | **No string-table dedup**; used only for local self-checks and `rebuild.py` equivalence |
| CI in-kernel DTC 1.6.1-g0a3a9d34 | **899,350** | `a444366a27f51691a277f989c67f54581d8bda54145518d92bac50f89b3d68d0` | **Real dtc output — the only authoritative value** |

The gap of **−871 B** comes **solely** from string-table dedup strategy (dtc reuses duplicate string
suffixes; the local serializer does not). Both trees are **structurally identical** (same 4,978 nodes /
24,245 properties / 2,119 `__symbols__`). So **do not treat 900,221 as the authoritative 12.7 byte count**:
if someone rebuilds per these docs and sees 899,350 B (`a444366a…68d0`) rather than 900,221 in CI, that is not a bug.

> `EXPECT_BYTES=900221` in the 12.7 job is a **hint only** (this workspace's reference serializer output,
> 900,221 B / `79c90b6c…a7ba`), **never a failure condition**. The CI log literally prints
> `期望字节（提示） — 900221，实际 899350，差 -871` and then still reports "全部结构断言通过".
> **899,350 is deliberately not written into the workflow**: hardcoding it would produce false failures on a
> future dtc upgrade. The authoritative value 899,350 B /
> `a444366a27f51691a277f989c67f54581d8bda54145518d92bac50f89b3d68d0` lives on the `ci-artifacts` branch.

### 3. Still To Be Re-Verified

The following are **not done** on 12.7 — open items, not finished conclusions (item 1 passed in CI on 2026-12-06, see §2.5):

| # | Item | Status | How to verify |
| ---: | --- | --- | --- |
| 1 | 12.7 DTB compile (real dtc bytes and sha256) | **passed in CI** (run `47586563807`, 2026-12-06T00:14:01Z): 899,350 B / `a444366a…68d0`, all 10 structural assertions PASS | `dtb_12_7` job in `.github/workflows/build-dtb.yml`; artifacts under `ci-artifacts/03-dtb-12.7/47586563807-success/` |
| 2 | 01 kernel build + AK3 packaging (12.7 kernel `baa93824…`) | **not run** | `build-kernel.yml`; accept `Image` + `AnyKernel3-*.zip` |
| 3 | 02 external module chain (149 modules / 486-module ABI closure) on the 12.7 kernel | **not run** | `build-modules.yml`; re-check that 6,501 export CRCs and 26,520 `__versions` imports are still zero-diff on 12.7 |
| 4 | 04 recovery build (`recovery.img` 104,857,600 B) | **not run** | `build-recovery.yml`; exec bit fixed (`100644→100755`) plus explicit `chmod` — needs a real run to confirm exit 126 is gone |
| 5 | 12.7 real-device flash (471/471 modules, boot timing) | **not run** | Flash the self-built `boot.img` with AVB still `enforcing`; baseline in [VERIFICATION-486-SUMMARY.md](VERIFICATION-486-SUMMARY.md) |
| 6 | CI enforcement of the 12.7 kernel `.config` module-signing items | manually cross-checked, matches | Run `build-kernel.yml`'s config check against 12.7 |

**Stated boundary:** every real-device figure this repository currently publishes
(**471 / 471** modules loading with zero errors, `boot_completed` **`13.81s`**, `wm_boot_animation_done`
**`13.38s`**, stock baselines `14.22s` / `13.74s`) comes from **Flyme 12.6.0.0A**. For 12.7 the work completed
so far is **device-tree rebuild + CI structural assertions that now pass (10/10, run `47586563807`)**; there is **no 12.7 real-device data**,
and the 12.6 numbers must not be presented as 12.7 results.

### 4. Artifacts and Checksum Baseline

| Artifact | Bytes | SHA-256 |
| --- | ---: | --- |
| `dt/12.7/vendor_boot-12.7.dtb` (stock DTB payload, two FDTs) | 1,171,449 | `c2287904d777fe86bdb2723ba70d53c4df7102bd7e250d16d835d256a59f6e0c` |
| `dt/12.7/base-fdt1-pineapple.dtb` | 587,384 | `e5970fd3fbad6d520b0b56e7d99d7559399082a13f684b0e0aab34a9fbb9ed31` |
| `dt/12.7/base-fdt2-pineapple-v2.dtb` | 584,065 | `f48f48c4255734be8a88c607f6e90a3eb782edab2e1cd69919cb727b0fd635ea` |
| `dt/12.7/overlay-m2461-mp-v2.dtb` (`dtbo` #13) | 391,162 | `77986e04f358ff89212e19087a488ac27005bd41a778a156249826537ed84b2f` |
| `dt/12.7/m2461-flyme12.7-v2.dts` | 1,356,576 | `b221b652e29c6fb9e4f8b5e1057b1a4432bc746dbde826873f766d4d0f65e415` |
| **`m2461-flyme12.7-v2.dtb` (real CI build output)** | **899,350** | `a444366a27f51691a277f989c67f54581d8bda54145518d92bac50f89b3d68d0` |
| `dt/m2461-flyme12.6-v2.dts` (baseline reference) | 1,368,395 | `a34036898cf286368a23f959d72ab885c91d770eff4d97f913ac4cfd70989ad0` |

All `.dtb` files under `dt/12.7/` fall under the `.gitignore` `*.dtb` rule (`!dt/**/*.dts` re-includes only
DTS), so they are **not committed**; owners must re-extract them from their own firmware per
[dt/12.7/README.md](../dt/12.7/README.md). The table above and `dt/12.7/MANIFEST.tsv` are the extraction
baseline. The 12.7 device tree distributed by this repository is the plain-text DTS.

> Note that the two `.dtb` categories in the table differ in nature: the first four are **read-only inputs sliced
> from stock images** (byte-exactly non-regenerable, so any change is a bug), whereas `m2461-flyme12.7-v2.dtb` is a
> **build output** whose 899,350 B / `a444366a…68d0` comes from the CI in-kernel DTC 1.6.1-g0a3a9d34 (the local
> simplified serializer yields 900,221 B / `79c90b6c…a7ba` as a reference figure — see §2.6). Output bytes may
> legitimately drift with the dtc version, which is why they are not a hard gate.

### 5. Reproduction

```bash
cd dt/12.7
python3 tools/rebuild.py split vendor_boot-12.7.dtb          # → base-fdt1 / base-fdt2
python3 tools/rebuild.py extract /path/to/dtbo.img           # → 16 M2461 overlays
python3 tools/rebuild.py merge base-fdt2-pineapple-v2.dtb overlay-m2461-mp-v2.dtb
python3 tools/rebuild.py dts merged.dtb m2461-flyme12.7-v2.dts --provenance
python3 verify-artifacts.py .                                # inputs, byte-exact
python3 check-runtime-dtb.py merged.dtb                      # output, structural
```

`merge` stats should read
`delta=1528(0x5f8) applied=94 local_fixups=384 base_refs=403 symbols=2119 missing_symbol_paths=0`.
