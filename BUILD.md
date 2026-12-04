# 构建与离线验证指南 / BUILD — Cold Build and Offline Verification

> **语言 / Language**: [简体中文](#简体中文) · [English](#english)（中文为首选语言 / Chinese primary）

---

## 简体中文

本指南说明如何在 **纯离线环境** 下从源码零缓存冷构建 **魅族 21（M2461 / Qualcomm SM8650 / Flyme 12.6.0 / Linux 6.1.25 Android 14 GKI）** 内核与全部 149 个外部驱动模块，并完成全套 486 模块离线验证。适用于配备原生 `ext4`、`xfs` 或 `btrfs` 工作区的 Linux 主机。

以下占位符路径按你的本机环境替换：

- `<repo-root>`：本开源仓库根目录（包含 `kernel/`、`external/`、`dt/`、`scripts/`）。
- `<toolchain>`：与项目基线一致的 Android Clang/LLVM 17.0.2 工具链目录（含 `bin/clang` 与 `bin/ld.lld`）。
- `<build-out>`：位于原生 Linux 文件系统上的构建输出目录（如位于 exFAT/vfat，脚本支持 `--ext4-image` 自动隔离）。

本指南所有步骤均不访问网络，也不接触实体手机。

### 1. 环境准备

- Linux 主机（推荐 16 GiB+ 内存、25 GiB+ 空闲磁盘），安装 `bash`、`make`、`git`、`python3`、`sha256sum`、`readelf`（或 `llvm-readelf`）、`dtc`（推荐 `1.7.2`）及 `pahole`。
- 与原厂 GKI 一致的 Clang/LLVM 17.0.2（`r487747c`）工具链。
- 本仓库已内置完整源码：
  - `kernel/src/`：完整 Linux 6.1.25 GKI 内核源码树（含时钟 PLL、TLMM pinctrl、`qcom-reboot-reason` 及已真机实测的开机性能优化提交）。
  - `external/`：22 个外部源码目录（9,683 个文件，覆盖全部 149 个外部模块，已应用 10 项原厂等效补丁与 I4 工作区增量补丁）。
  - `dt/m2461-flyme12.6-v2.dts`：脱敏重编逐字节一致的设备树 v2 源码。

### 2. 一键零缓存全量冷构建（6 件核心 + 337 树内 + 149 外部 = 486 模块）

```sh
./scripts/cold-build.sh \
  --repo-root . \
  --toolchain <toolchain> \
  --out       <build-out> \
  --defconfig m2461_defconfig \
  --jobs      12
```

脚本会自动串联以下 5 个阶段（均可通过参数单独跳过，详见 `--help`）：

1. 自动识别 `kernel/src/`（或离线归档的 `kernel/*.bundle`）作为 Linux 6.1.25 内核源码树；若 `--out` 位于 exFAT/vfat，则在传入 `--ext4-image` 时自动创建并挂载私有 ext4 镜像承载构建。
2. 设置确定性构建环境变量并记录工具链摘要，以 `m2461_defconfig` 编译内核 `Image`、`vmlinux`、337 个树内 `.ko` 与 `Module.symvers`。
3. 使用 `dtc` 编译 `dt/m2461-flyme12.6-v2.dts`，严格校对字节数（`899323`）与 SHA-256。
4. 调用 `scripts/build-external-149.py`（读取 `scripts/external-build-149.tsv`），按 `pass1 -> retry -> special3 -> addons3` 顺序编译全部 149 个外部模块（143 基座 + 3 特殊模块 + 3 补充模块）。
5. 汇总输出 6 件核心产物与 486 个 `.ko` 清单、`SHA256SUMS` 和 `build-summary.json`。

可加 `--dry-run` 仅打印命令而不实际编译。

#### 在 exFAT / 非 Linux 分区上构建

若工作目录位于 exFAT/vfat（不支持大小写同名文件、符号链接或 `make` FIFO），请移至原生 ext4/xfs/btrfs 分区，或使用私有 ext4 隔离镜像模式：

```sh
./scripts/cold-build.sh \
  --repo-root  . \
  --toolchain  <toolchain> \
  --out        <build-out> \
  --ext4-image /path/to/private-build.ext4 \
  --image-size 24G \
  --jobs       12
```

### 3. 离线验收（不触碰手机）

```sh
./scripts/verify-offline.sh \
  --build-dir        <build-out> \
  --dtb              <build-out>/dts/m2461-flyme12.6-v2.dtb \
  --ext-dir          <build-out>/external \
  --expect-dtb-sha   f5dd706d325275f5f4181f03229f103746ea4d02b97b5cd54e7e9daaf4a7b8d1 \
  --expect-dtb-bytes 899323
```

验收内容包括：

- 6 件核心产物（`Image`、`vmlinux`、`System.map`、`Module.symvers`、`.config`、DTB）完整性；
- DTB 字节数与 SHA-256 逐字节比对；
- 模块总数（337 树内 + 149 外部 = 486 个合法 AArch64 ELF）及 `IDENTITY-472` 原厂模块名全覆盖；
- 全量 `__versions` ELF 符号导入闭环（0 缺失提供者、0 CRC 失配）与原厂 6,501 项 GKI 导出精确匹配。

### 4. 单独编译验证设备树 v2

```sh
dtc -I dts -O dtb -o /tmp/m2461-flyme12.6-v2.dtb dt/m2461-flyme12.6-v2.dts
stat -c %s /tmp/m2461-flyme12.6-v2.dtb
sha256sum /tmp/m2461-flyme12.6-v2.dtb
```

预期结果：`899323` 字节，SHA-256 为 `f5dd706d325275f5f4181f03229f103746ea4d02b97b5cd54e7e9daaf4a7b8d1`。

### 5. 开源发布前合规体检

```sh
./scripts/oss-hygiene-check.sh --root .
```

发布或提交 PR 前须确认无本机个人路径、无隐私信息、无私钥凭据、无受限二进制残留。

### 6. 常见问题排查

| 现象 | 原因 | 解决方法 |
| --- | --- | --- |
| 退出码 4，`cannot host kernel build` | `--out` 位于 exFAT/vfat | 换至 ext4/xfs/btrfs 或添加 `--ext4-image` |
| 退出码 3，`not a kernel source tree` | `--kernel-src` 路径有误或缺少 `kernel/src/Makefile` | 确认 `kernel/src/` 完整存在或正确传入 `--kernel-src` |
| DTB SHA-256 不一致 | `dtc` 版本不匹配或节点被改动 | 使用内核内置 `$KOUT/scripts/dtc/dtc` 或 `DTC 1.7.2` |
| 符号闭环报未解析符号 | 外部模块未完整编齐或缺少 `Module.symvers` | 完整执行 486 模块冷构建，勿将单个自编外部 `.ko` 混插原厂未改模块集 |

---

## English

This guide describes how to perform an **offline, zero-cache cold build** of the **Meizu 21 (M2461 / Qualcomm SM8650 / Flyme 12.6.0 / Linux 6.1.25 Android 14 GKI)** kernel and all 149 out-of-tree modules from source, and how to run offline verification. It targets a Linux host with a native `ext4`, `xfs`, or `btrfs` work area.

Placeholder paths used below:

- `<repo-root>` — root directory of this repository (`kernel/`, `external/`, `dt/`, `scripts/`).
- `<toolchain>` — Android Clang/LLVM 17.0.2 (`r487747c`) toolchain directory containing `bin/clang` and `bin/ld.lld`.
- `<build-out>` — output directory on a Linux-native filesystem (if on exFAT/vfat, use `--ext4-image`).

Nothing in this workflow requires network access or a connected phone.

### 1. Prerequisites

- Linux host (16 GiB+ RAM and 25 GiB+ free disk recommended) with `bash`, `make`, `git`, `python3`, `sha256sum`, `readelf` (or `llvm-readelf`), `dtc` (`1.7.2` recommended), and `pahole`.
- Android Clang/LLVM 17.0.2 (`r487747c`) toolchain matching the stock GKI baseline.
- All required sources are included in this repository:
  - `kernel/src/`: complete Linux 6.1.25 GKI kernel source tree (including clock PLL, TLMM pinctrl, `qcom-reboot-reason`, and device-verified boot-performance fixes).
  - `external/`: 22 external source trees (9,683 files covering all 149 external modules, with all 10 stock-parity patches and I4 worktree deltas applied).
  - `dt/m2461-flyme12.6-v2.dts`: scrubbed, byte-reproducible device tree v2 source.

### 2. Zero-Cache Cold Build (6 Core + 337 In-Tree + 149 External = 486 Modules)

```sh
./scripts/cold-build.sh \
  --repo-root . \
  --toolchain <toolchain> \
  --out       <build-out> \
  --defconfig m2461_defconfig \
  --jobs      12
```

The script executes five stages (each individually skippable; see `--help`):

1. Auto-detects `kernel/src/` (or an offline `kernel/*.bundle` archive) as the Linux 6.1.25 kernel tree; if `--out` resides on exFAT/vfat, isolates the build inside a private ext4 image when `--ext4-image` is supplied.
2. Exports a deterministic build environment and builds `Image`, `vmlinux`, 337 in-tree `.ko` modules, and `Module.symvers` using `m2461_defconfig`.
3. Compiles `dt/m2461-flyme12.6-v2.dts` and verifies exact size (`899323` bytes) and SHA-256.
4. Runs `scripts/build-external-149.py` with `scripts/external-build-149.tsv` (`pass1 -> retry -> special3 -> addons3`) to build all 149 external modules (143 base + 3 special + 3 addons).
5. Emits the 6 core artifacts, 486 `.ko` inventory, `SHA256SUMS`, and `build-summary.json`.

Use `--dry-run` to preview commands without compiling.

#### Building on exFAT / Non-Linux Filesystems

If `<build-out>` is on exFAT/vfat (which lacks case-sensitive names, symlinks, and `make` FIFOs), move to ext4/xfs/btrfs or use an isolated ext4 image:

```sh
./scripts/cold-build.sh \
  --repo-root  . \
  --toolchain  <toolchain> \
  --out        <build-out> \
  --ext4-image /path/to/private-build.ext4 \
  --image-size 24G \
  --jobs       12
```

### 3. Offline Verification

```sh
./scripts/verify-offline.sh \
  --build-dir        <build-out> \
  --dtb              <build-out>/dts/m2461-flyme12.6-v2.dtb \
  --ext-dir          <build-out>/external \
  --expect-dtb-sha   f5dd706d325275f5f4181f03229f103746ea4d02b97b5cd54e7e9daaf4a7b8d1 \
  --expect-dtb-bytes 899323
```

Checks performed:

- Presence of the six core artifacts (`Image`, `vmlinux`, `System.map`, `Module.symvers`, `.config`, DTB);
- Byte-exact DTB size and SHA-256 check;
- Complete module count (337 in-tree + 149 external = 486 valid AArch64 ELFs) and `IDENTITY-472` coverage;
- Full `__versions` ELF import closure (0 missing providers, 0 CRC mismatches) and 6,501/6,501 stock GKI export parity.

### 4. Device-Tree-Only Reproduction

```sh
dtc -I dts -O dtb -o /tmp/m2461-flyme12.6-v2.dtb dt/m2461-flyme12.6-v2.dts
stat -c %s /tmp/m2461-flyme12.6-v2.dtb
sha256sum /tmp/m2461-flyme12.6-v2.dtb
```

Expected: `899323` bytes and SHA-256 `f5dd706d325275f5f4181f03229f103746ea4d02b97b5cd54e7e9daaf4a7b8d1`.

### 5. Pre-Publish Hygiene Gate

```sh
./scripts/oss-hygiene-check.sh --root .
```

Ensure zero personal paths, zero secrets, and zero restricted binaries before pushing or releasing.

### 6. Troubleshooting

| Symptom | Cause | Fix |
| --- | --- | --- |
| exit 4, `cannot host kernel build` | `--out` is on exFAT/vfat | Use ext4/xfs/btrfs or pass `--ext4-image` |
| exit 3, `not a kernel source tree` | Wrong `--kernel-src` or missing `kernel/src/Makefile` | Ensure `kernel/src/` is present or pass `--kernel-src` |
| DTB SHA-256 mismatch | Wrong `dtc` version or modified nodes | Use kernel-built `$KOUT/scripts/dtc/dtc` or `DTC 1.7.2` |
| Unresolved symbols in verifier | Incomplete 486-module build or missing `Module.symvers` | Rebuild the complete 486-module set together; do not mix individual self-built external `.ko` files with stock modules |
