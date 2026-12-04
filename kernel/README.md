# kernel/ — Linux 6.1.25 GKI 内核源码 / Linux 6.1.25 GKI Kernel Source

> **语言 / Language**: [简体中文](#简体中文) · [English](#english)（中文为首选语言 / Chinese primary）

---

## 简体中文

本目录 `kernel/src/` 包含完整的 **魅族 21（M2461 / SM8650 / Flyme 12.6.0 / Linux 6.1.25 Android 14 GKI）** 树内内核源码（75,288 个文件），可直接被仓库根目录的 `./scripts/cold-build.sh` 自动识别并零缓存冷构建。

- **来源基线提交**：`a13b69fc2cf4f695fdf01f897b54ce6167297d01`（分支 `main`，树哈希 `09599193ebff141748c430f89f78562eb21fdc65`，父提交 `bddc2c75e7a1`）
- **已集成树内核心修复**：
  1. 高通时钟 PLL 表修复（`clk_alpha_pll_regs = 0x589c9783`）；
  2. TLMM pinctrl 结构与直连提供者修复（`msm_pinctrl_probe = 0xfcde6e4b`、`msm_pinctrl_probe_with_direct = 0x6f3a410f`）；
  3. `qcom-reboot-reason` 魅族 panic 导出修复（`get_fastboot_panic = 0x2b2b75ef`、`get_recovery_panic = 0x0dc99d25`）；
  4. **真机实测开机性能优化（提交 `a13b69fc`）**：修复 `drivers/tty/serial/qcom_geni_serial.c`（`/proc/uart_printk` 默认关闭并在 `earlycon`/`console_write` 拦截，消除 115,200 bps 串口限速）与 `drivers/cpufreq/cpufreq_powersave.c`（恢复原厂 `policy->min + 1000000` 开机保频）；实测开机完成由 43.70s 降至 **13.81s**（官方原版 14.22s），6,501/6,501 原厂 GKI 导出零差异。

### 克隆注意事项（文件系统要求）

> **重要**：Linux 内核源码树包含大小写同名文件（如 `xt_CONNMARK.c` 与 `xt_connmark.c`）及 POSIX 符号链接。请在**区分大小写的原生 Linux 文件系统**（`ext4` / `xfs` / `btrfs`）上执行 `git clone`，不要直接克隆到 Windows NTFS 默认目录或 exFAT 分区，否则会丢失大小写同名文件。

---

## English

The `kernel/src/` directory contains the complete **Meizu 21 (M2461 / SM8650 / Flyme 12.6.0 / Linux 6.1.25 Android 14 GKI)** in-tree kernel source tree (75,288 files), automatically detected by `./scripts/cold-build.sh` for offline zero-cache cold builds.

- **Origin commit (`main`):** `a13b69fc2cf4f695fdf01f897b54ce6167297d01` (tree `09599193ebff141748c430f89f78562eb21fdc65`, parent `bddc2c75e7a1`)
- **Included in-tree fixes:**
  1. Qualcomm clock PLL table fix (`clk_alpha_pll_regs = 0x589c9783`);
  2. TLMM pinctrl struct and direct-connect provider fix (`msm_pinctrl_probe = 0xfcde6e4b`, `msm_pinctrl_probe_with_direct = 0x6f3a410f`);
  3. `qcom-reboot-reason` Meizu panic recording exports (`get_fastboot_panic = 0x2b2b75ef`, `get_recovery_panic = 0x0dc99d25`);
  4. **Device-verified boot-performance fix (commit `a13b69fc`):** restores default-disabled `/proc/uart_printk` gating in `drivers/tty/serial/qcom_geni_serial.c` and stock `policy->min + 1000000` boot frequency floor in `drivers/cpufreq/cpufreq_powersave.c`, cutting real-device `boot_completed` from 43.70s to **13.81s** (stock: 14.22s) with 6,501/6,501 stock GKI export CRCs unchanged.

### Cloning Requirements (Filesystem)

> **Important:** The Linux kernel source tree contains case-colliding filenames (such as `xt_CONNMARK.c` and `xt_connmark.c`) and POSIX symlinks. Always clone this repository onto a **case-sensitive Linux filesystem** (`ext4`, `xfs`, or `btrfs`), not exFAT or a case-insensitive Windows/macOS volume.
