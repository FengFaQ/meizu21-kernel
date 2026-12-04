# Meizu 21 (M2461) Kernel Source — Linux 6.1.25-android14-11 (KMI 11) / device userspace Android 16

"> **P10-I1 整合候选状态（2026-11-28）：OFFLINE CANDIDATE — DELIVERY INCOMPLETE**
> 本树为 pinned 整合候选；构建源与二进制绑定以候选构建收据（build receipt）为准，**不沿用旧提交号冒充**。
> **未重新签 AVB**；未经设备支持的显式可信公钥与厂商签名材料前，AVB 结论只能是 `untrusted` / `BLOCKED`，
> **禁止表述为“AVB 通过”**。A19 仍为 **FAIL（P8b 基线）**，**不得称 COMPLETE / DEVICE-VERIFIED**。
> 历史 `a4e43215…` 候选的 AVB 缺口（207,360 B 载荷 / 208,896 B 含填充）只属于该历史产物，
> **不得套用到本 I1 的新 Image**；本候选的 AVB 状态由构建后对自身镜像实测得出。
> v1.0 已发布资产仍绑定 `3f6020ba7`；I1 的新二进制**不是** v1.0 资产，也不改写历史 tag。

面向 **魅族 21（Meizu 21, 型号 M2461, 高通 SM8650 "pineapple"）**、**Flyme 12.6** 的内核源码树。
本仓库以高通 `kernel.lnx.6.1.r2-rel` 为基座，按官方 ROM 的 `6.1.25-android14-11` 内核逐函数重建并对齐，
可直接用 AOSP Clang 17.0.2 构建。设备验收仍有 FAIL 项（见 §5），**本分支不声称已通过验收**。

> **A community-maintained kernel source tree for the Meizu 21 (M2461, Qualcomm SM8650 "pineapple"), targeting the
> `6.1.25-android14-11` kernel of Flyme 12.6 (device userspace Android 16; Android Common Kernel branch android14-11, KMI 11).**
> Base: Qualcomm `kernel.lnx.6.1.r2-rel`; reconstructed function-by-function against the stock ROM.
> **Candidate acceptance is INCOMPLETE: A19 = FAIL (P8b baseline); boot AVB verification FAILS offline.
> Do not describe it as "AVB passed", COMPLETE, or DEVICE-VERIFIED.**
>
> 上游 Android Common Kernel 的提交规范文档保留在 [`README.android-common-kernel.md`](README.android-common-kernel.md)。

---

## 1. 目标环境 / Target

| 项 | 值 |
|---|---|
| 机型 | Meizu 21 / M2461（CN） |
| SoC | Qualcomm SM8650 `pineapple` |
| ROM 基线 | Flyme 12.6.0.0A（设备用户态 **Android 16**；原厂内核 `6.1.25-android14-11`） |
| 内核 | Linux `6.1.25-android14-11`（GKI，KMI 11） |
| 工具链 | Android Clang/LLVM **17.0.2**（`r487747c`，`+pgo +bolt +lto`） |
| 配置 | `arch/arm64/configs/m2461_defconfig`（`make m2461_defconfig` 复现设备 `/proc/config.gz`；除 `CONFIG_UNUSED_KSYMS_WHITELIST` 的本机路径改为仓库相对路径 `kmi_symbol_list_full.raw` 外，其余全部键逐字节一致，基线 sha256 `9ca90ed4…`） |

## 2. 本仓库做了什么 / What this tree contains

在 `bb6fdb8a0472` 基座之上共 **22 个主题化提交**（`git log --oneline bb6fdb8a0472..main`）：

- **ROM 语义对齐（安全/ABI 关键）**：`__folio_lock_or_retry`、`expand_stack`、`cgroup_procs_write_start`、
  `read_swap_cache_async`、`sysctl_sched_uclamp_get/set`、`command_abort_matching`、`pkvm` hyp host FP pages、`uart_printk_control`；
- **kCFI / 外部可见性修复**：`shrink_slab` 去 `static`（恢复 kCFI 前导）、`soc-core` 顶部 `#define DEBUG`、
  `shrink_one` 第二处 vendor hook、`dwc3 ep_dequeue` 的 EP0/1 分支、`lock_vma_under_rcu` 两道门、`binder_alloc` 钩子位置；
- **Meizu 私有钩子**：11 条 sched-boost / VIP hook；`qcom_dma_heaps` 的 `mm_boost_pool`（25 函数 + 3 钩子 + 2 GPL 导出）；
  5 个 sched 伴随模块（`mz_sched_boost` / `mz_vip_task` / `mz_thermal_boost` / `mzprobe` 等，作为树内模块）；
- **线性马达**：`qcom_hv_haptics` 集成 realitytap 字符设备与 `lra_f0_calibrate`；
- **串口（GENI）**：`qcom_geni_serial_probe` 块顺序对齐 ROM、恢复早置 `pm_runtime_set_active`、rx-gpio 打印级别对齐；
- **信任链**：纳入原厂 GKI **公开验证证书** `certs/stock_gki_pub.pem`（`CONFIG_SYSTEM_TRUSTED_KEYS`）。

> 22 thematic commits: ROM-semantics alignment for security/ABI-critical functions, kCFI/external-visibility fixes,
> Meizu private scheduler hooks and DMA-heap boost pool, haptics integration, GENI serial probe ordering,
> and the stock GKI public verification certificate.

> 发布仓库的历史是自包含的线性快照：根提交即高通 `kernel.lnx.6.1.r2-rel` 合并快照，其上游父提交不在公开发布范围内。

## 3. 构建 / Build

前置：AOSP Clang 17.0.2（含 `clang`、`ld.lld`、`llvm-*`）、`python3`、`make`。

```bash
export PATH=/path/to/toolchain/bin:$PATH      # 目录需包含 clang / ld.lld / llvm-*
make ARCH=arm64 LLVM=1 LLVM_IAS=1 m2461_defconfig
make ARCH=arm64 LLVM=1 LLVM_IAS=1 -j$(nproc)
```

产物：`arch/arm64/boot/Image`、`vmlinux`、`Module.symvers`、`System.map`。
（参考：16 核 / 32 GB 机器全量约 30 分钟。）

```bash
export PATH=/path/to/toolchain/bin:$PATH
make ARCH=arm64 LLVM=1 LLVM_IAS=1 m2461_defconfig
make ARCH=arm64 LLVM=1 LLVM_IAS=1 -j$(nproc)
```

## 4. 打包 boot.img 与刷入 / Packaging & flashing

本机 ABL 要求 boot 分区保留原厂 AVB 容器结构（header / vbmeta / footer），因此**不要**用 `mkbootimg` 重新生成容器，
而是用原厂 `boot_a` 作模板替换内核载荷：

```bash
# 1) 备份原厂 boot_a（强烈建议）并把它作为模板
fastboot getvar current-slot            # 确认当前是 _a
python3 tools/mz21/make-boot-img.py \
    --stock-boot boot_a-stock.img \
    --kernel arch/arm64/boot/Image \
    --out boot-m2461.img

# 2) 只刷 boot_a
fastboot flash boot_a boot-m2461.img
fastboot reboot
```

**重要注意事项**

- ⚠ **本机 ABL 不支持 `fastboot boot`**（实测直接失败）——只能 `fastboot flash boot_a` 后重启验证。
- 只操作 `boot_a`；**不要**触碰 `init_boot` / `vendor_boot` / `vbmeta*` / `vendor_dlkm` / `system_dlkm` / `dtbo`。
- 不要关闭或伪造 AVB；本方案只替换 boot 容器内的内核载荷，保留原厂 vbmeta 字节。
- **AVB 实际结果（候选）**：原厂 vbmeta 的 RSA 签名结构保留且签名本身有效，但其中的 `boot` hash descriptor
  摘要针对原厂镜像；替换内核载荷后摘要失配，离线 `avbtool verify_image` **FAIL**（digest mismatch）。
  描述符覆盖 33,898,496 B，候选 original image size 34,107,392 B，差 **208,896 B**
  （其中 **207,360 B** 为描述符未覆盖的载荷，1,536 B 为 AVB footer/填充）。
  因此 boot 分区在 AVB 意义上**不可信（untrusted）**；**不得表述为“AVB 通过”**。
  P6a 历史状态为 `orange`/`unlocked`；Codex 留存的 P8b 日用机证据为 `green`/`locked` 且 boot 哈希 `a4e43215`；
  green/locked 下为何仍能启动**原因未知，不作因果归属**。
- 刷机前务必备份原厂 `boot_a`，以便随时回滚。

`make-boot-img.py` 自带**合法范围门禁**：只接受 GKI 布局模板（`ramdisk_size=0`、
`signature_size=0`）、结构自洽的 AVB 容器（footer magic/版本/边界/页对齐、段不重叠、
descriptor 分区名匹配），越界输入一律 `REJECT <CODE>` 拒绝、不产出镜像。
装配后自动调用离线校验器，退出码如实区分：

| 退出码 | 含义 |
|---|---|
| 0 | 结构 PASS + AVB 载荷 PASS |
| 2 | 输入被拒绝（`REJECT <CODE>: 原因`） |
| 3 | 结构 PASS，但 AVB 载荷 FAIL → **RELEASE BLOCKED**（换内核后原厂 vbmeta 摘要必然不匹配） |
| 4 | 结构 FAIL，禁止出包 |

离线校验（只读，不改镜像、不重签、无任何绕过开关）：

```bash
python3 tools/mz21/avb_verify.py --image boot-m2461.img --partition boot
python3 tools/mz21/avb_verify.py --image boot-m2461.img --json
```

校验器分两层输出，互不掩盖：`STRUCTURE`（boot header/段布局/footer/vbmeta 字段边界）
与 `AVB_PAYLOAD`（vbmeta RSA 签名、hash/hashtree descriptor 摘要）。替换内核的镜像
`AVB_PAYLOAD` 一定是 **FAIL**——这是如实结论，合法修复只能由厂商用其私钥重签 vbmeta。

回归测试（全部离线、合成样本、无真实私钥）：

```bash
tools/mz21/tests/run_tests.sh
```

## 5. 验证状态 / Verified status
## 5. 验证状态 / Verification status

**当前候选未达交付：DELIVERY INCOMPLETE。** 不得称 COMPLETE / DEVICE-VERIFIED。

A19（逐子系统真机对照）取 P8b 基线 = **FAIL**（PASS 7：`#1,#2,#4,#6,#7,#8,#9`；PARTIAL 1：`#3`；
FAIL 2：`#5` 相机、`#10` R1 稳定性）。P8d 的**单次** 605 s 实测（同一会话内 3 段相机）自报 10/10，
只是“单次未复现”记录，**不构成 A19 通过**，也不改变 P8b 的 FAIL。

A1–A20 审计视图：PASS=2（A2、A20）、FAIL=1（A19）、PARTIAL=17；A7 仍为 PARTIAL
（模块签名机制等效、56/56 验签；原厂私钥 UNKNOWN/BLOCKED；boot AVB 校验失败）。

| 项 | 结果 |
|---|---|
| 开机 | `boot_completed=1`（P8b 实测约 54 s） |
| 相机 | P8b 出现冻结 FAIL；P8d 单次 605 s、3 段相机未复现 —— **未判定（flaky）** |
| 无线 / 音频 / 显示触控 / 马达 / 电源温控 / 存储 | 见 A19 矩阵：7 PASS、1 PARTIAL；马达实测为未触碰的原厂 `vendor_dlkm` 模块 |
| 稳定性 | P8b R1 FAIL；P8d 单次 605 s 0 CFI / 0 Oops / 0 panic / 0 复位，仅作未复现记录 |
| 签名链 / AVB | 模块 56/56 验签；**boot AVB 校验 FAIL（hash mismatch + coverage gap）**，boot 分区不可信 |

- `Image` SHA256：`e9ddfd765de3d43089e3f390c69a84a31ac5fb044bfe51cf8ef5a0312e484065`（由 `3f6020ba7` 构建）
- 打包后 `boot.img` SHA256：`a4e4321528279090b702168a10ab967e2fdcc5b5c59ddf4d3c1e131547a51236`
- `Module.symvers` 与基线逐字节一致（`8e588220…`）；原厂 696 个模块合计 36,748 条导入 CRC 全部匹配（0 不一致）。

> **Not delivery-ready.** A19 = FAIL on the P8b baseline; the P8d single 605 s run is "not reproduced" only.
> Boot AVB verification FAILS offline (hash mismatch + 207,360 B / 208,896 B coverage gap). Do not claim
> "AVB passed", COMPLETE, or DEVICE-VERIFIED.

## 6. 已知边界 / Known limitations

1. **签名身份**：仓库只包含原厂 **公开** GKI 验证证书（`certs/stock_gki_pub.pem`，公钥/证书，**非私钥**）。
   厂商签名私钥不可得；本树不伪造签名、不关闭签名校验。
2. **kCFI**：静态分析仍无法覆盖全部间接调用点（约 26,746 处标记 `UNVERIFIED`）；运行期实测 0 次 CFI 失败。
3. 上游源码为**单一快照**（`kernel.lnx.6.1.r2-rel`），未做 6.1.y 长期追平。
4. 原厂相机 HAL 自身在部分场景会在约 30 s 后报 `cameraDevice error:4` 并重启 provider（原厂系统同样存在），与本内核无关。
5. 开发过程中出现过一次"开相机后界面冻结"（P8b）；后续**单次 605 s** 实测（同一会话内 3 段相机）未复现。
   该问题仍为**未判定（flaky）**，需要独立复跑才能定论。

## 7. 许可证 / License

内核源码遵循 **GPL-2.0**（见 `COPYING`）。`certs/stock_gki_pub.pem` 为原厂 GKI 的**公开验证证书**，随 ROM 分发，
仅用于模块签名信任链配置，不含任何私钥。

> The kernel source is licensed under **GPL-2.0** (see `COPYING`). `certs/stock_gki_pub.pem` is the stock GKI **public**
> verification certificate shipped with the ROM; it contains no private key.

## 8. 免责声明 / Disclaimer

刷机有风险。请自行备份并自行承担设备损坏 / 数据丢失的后果；本仓库不提供任何担保。

> Flashing is at your own risk. Back up your device first; no warranty of any kind is provided.
