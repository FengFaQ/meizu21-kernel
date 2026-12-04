# 486 模块 ABI 闭环与真机实测验收摘要 / 486-Module ABI Closure & Real-Device Verification Summary

> **语言 / Language**: [简体中文](#简体中文) · [English](#english)（中文为首选语言 / Chinese primary）

---

## 简体中文

- **总体判定**：**PASS（离线 486 模块零缓存冷构建 + 真机实刷 `boot.img` 性能复测双通过）**
- **最新内核主干**：`a13b69fc2cf4f695fdf01f897b54ce6167297d01`（基于已通过 486 全量冷构建验收的 `bddc2c75e7a1` 合入 `0003-meizu-boot-perf-uart-and-powersave.patch`；复核 6,501/6,501 原厂 GKI 导出零差异）

### 1. 离线零缓存冷构建与 486 模块 ELF ABI 闭环总表

| 验收项 | 结论 | 实测结果 | 预期标准 |
| --- | --- | --- | --- |
| 模块总数（树内 / 外部 / 合计） | PASS | 337 / 149 / 486 | 337 / 149 / 486 |
| 合法 AArch64 ELF | PASS | 486 / 486 | 486 / 486 |
| `IDENTITY-472` 原厂模块名覆盖 | PASS | 472 / 472（缺失 0） | 472 / 472 |
| `Module.symvers` 存在且唯一符号完整 | PASS | 8,497 唯一符号 | 存在 |
| `__versions` 导入缺失提供者 | PASS | 0（26,520 / 26,520 满足） | 0 |
| `__versions` 导入 CRC 失配（含同批内部边） | PASS | 0 / 0（3,024 条内部边 100% 匹配） | 0 / 0 |
| 5 项核心重点导出 CRC | PASS | 5 / 5 精确匹配 | 5 / 5 |
| 5 项核心消费者导入 | PASS | 命中 13，失配 0 | 失配 0 |
| 原厂 GKI 6,501 项导出对照（含 `a13b69fc` 复验） | PASS | 6,501 / 6,501（0 缺失、0 差异） | 6,501 / 6,501 |
| 设备树 v2 重编逐字节校对 | PASS | 899,323 B（SHA-256 `f5dd706d...`） | 逐字节一致 |
| 原厂 472 模块逐函数对齐率 | PASS | 447 / 472（94.7%）高度一致 | 透明披露剩余缺口 |

#### 五项重点核心链路接口 CRC

| 模块 | 符号 | 原厂期望 CRC | 实测 CRC | 判定 |
| --- | --- | --- | --- | --- |
| `clk-qcom.ko` | `clk_alpha_pll_regs` | `0x589c9783` | `0x589c9783` | MATCH |
| `pinctrl-msm.ko` | `msm_pinctrl_probe` | `0xfcde6e4b` | `0xfcde6e4b` | MATCH |
| `pinctrl-msm.ko` | `msm_pinctrl_probe_with_direct` | `0x6f3a410f` | `0x6f3a410f` | MATCH |
| `qcom-reboot-reason.ko` | `get_fastboot_panic` | `0x2b2b75ef` | `0x2b2b75ef` | MATCH |
| `qcom-reboot-reason.ko` | `get_recovery_panic` | `0x0dc99d25` | `0x0dc99d25` | MATCH |

### 2. 真机实刷 `boot.img` A/B 对比实测（魅族 21 / Flyme 12.6.0.0A）

测试条件：仅刷入自编内核 `boot.img`（`boot_a`），**未禁用 AVB**（`ro.boot.veritymode=enforcing`），搭配原厂 `vendor_boot`/`vendor_dlkm`/`system_dlkm`。

| 实测指标 | 修复前初版 | 仅修串口（v2） | **合并版（`a13b69fc` / v3）** | **官方原版 `boot.img`** |
| --- | :---: | :---: | :---: | :---: |
| ADB 上线耗时 | 38 s | 24 s | **15 s** | 16 s |
| `Kernel_init_done` | 3.375 s | 0.223 s | **0.234 s** | 0.239 s |
| `boot_progress_start`（Zygote） | 26.94 s | 13.35 s | **5.17 s** | 5.09 s |
| `boot_progress_enable_screen`（亮屏） | 38.11 s | 26.75 s | **11.28 s** | 12.40 s |
| `wm_boot_animation_done`（进桌面） | 42.59 s | 31.24 s | **13.38 s** | 13.74 s |
| `INIT:boot_completed`（开机完成） | 43.70 s | 32.30 s | **13.81 s** | 14.22 s |
| 开机期卡最低频（364/480 MHz） | 38.16 s | 37.15 s | **0.00 s** | 0.00 s |
| 开机期主频（小核 / 超大核） | 364 / 480 MHz | 364 / 480 MHz | **1459 / 1593 MHz** | 1459 / 1593 MHz |
| 模块加载数 / 符号与 Panic 报错 | 471 / 0 | 471 / 0 | **471 / 0** | 471 / 0 |

硬件子系统实机在线确认：显示（`msm_drm`）、触控（`goodix_ts`）、Wi-Fi（`wlan0 UP`）、蓝牙（`bluetooth`/`btqca`/`btbcm`）、相机（`camera`）、音频（`pineapple-mtp-snd-card`/`cs35l43_dlkm`）、超声波指纹（`mz_qbt_handler`）、线性马达（`haptic_aac`）、压感（`ndt`）、Aicy 灵动环（`leds_aw20072`）、充电与 108 个温控区均正常。

---

## English

- **Overall Verdict:** **PASS (Offline 486-Module Zero-Cache Cold Build + Real-Device `boot.img` A/B Benchmark)**
- **Current Kernel HEAD:** `a13b69fc2cf4f695fdf01f897b54ce6167297d01` (built directly on top of the 486-verified `bddc2c75e7a1` with `0003-meizu-boot-perf-uart-and-powersave.patch` merged; 6,501/6,501 stock GKI export CRCs re-verified with 0 diffs)

### 1. Offline Zero-Cache Cold Build & 486-Module ELF ABI Closure

| Check | Verdict | Observed | Expected |
| --- | --- | --- | --- |
| Module count (in-tree / external / total) | PASS | 337 / 149 / 486 | 337 / 149 / 486 |
| Valid AArch64 ELF | PASS | 486 / 486 | 486 / 486 |
| `IDENTITY-472` stock module name coverage | PASS | 472 / 472 (0 missing) | 472 / 472 |
| `Module.symvers` unique symbols | PASS | 8,497 unique symbols | Present |
| `__versions` imports missing provider | PASS | 0 (26,520 / 26,520 satisfied) | 0 |
| `__versions` CRC mismatches (incl. internal edges) | PASS | 0 / 0 (3,024 internal edges 100% matched) | 0 / 0 |
| 5 key core export CRCs | PASS | 5 / 5 exact match | 5 / 5 |
| 5 key consumer imports | PASS | 13 hits, 0 mismatches | 0 mismatches |
| Stock GKI 6,501 exports (re-verified on `a13b69fc`) | PASS | 6,501 / 6,501 (0 missing, 0 diffs) | 6,501 / 6,501 |
| Device Tree v2 byte-exact rebuild | PASS | 899,323 B (SHA-256 `f5dd706d...`) | Byte-identical |
| Stock 472-module function-level parity | PASS | 447 / 472 (94.7%) high parity | Gaps honestly documented |

#### Five Key Core Interface CRCs

| Module | Symbol | Expected Stock CRC | Observed CRC | Verdict |
| --- | --- | --- | --- | --- |
| `clk-qcom.ko` | `clk_alpha_pll_regs` | `0x589c9783` | `0x589c9783` | MATCH |
| `pinctrl-msm.ko` | `msm_pinctrl_probe` | `0xfcde6e4b` | `0xfcde6e4b` | MATCH |
| `pinctrl-msm.ko` | `msm_pinctrl_probe_with_direct` | `0x6f3a410f` | `0x6f3a410f` | MATCH |
| `qcom-reboot-reason.ko` | `get_fastboot_panic` | `0x2b2b75ef` | `0x2b2b75ef` | MATCH |
| `qcom-reboot-reason.ko` | `get_recovery_panic` | `0x0dc99d25` | `0x0dc99d25` | MATCH |

### 2. Real-Device `boot.img` A/B Benchmark (Meizu 21 / Flyme 12.6.0.0A)

Test setup: only self-built `boot.img` flashed to `boot_a`; **AVB kept enforcing** (`ro.boot.veritymode=enforcing`) with unmodified stock `vendor_boot`, `vendor_dlkm`, and `system_dlkm`.

| Metric | Unpatched (v1) | UART Fix Only (v2) | **Merged (`a13b69fc` / v3)** | **Stock `boot.img`** |
| --- | :---: | :---: | :---: | :---: |
| ADB online | 38 s | 24 s | **15 s** | 16 s |
| `Kernel_init_done` | 3.375 s | 0.223 s | **0.234 s** | 0.239 s |
| `boot_progress_start` (Zygote) | 26.94 s | 13.35 s | **5.17 s** | 5.09 s |
| `boot_progress_enable_screen` | 38.11 s | 26.75 s | **11.28 s** | 12.40 s |
| `wm_boot_animation_done` | 42.59 s | 31.24 s | **13.38 s** | 13.74 s |
| `INIT:boot_completed` | 43.70 s | 32.30 s | **13.81 s** | 14.22 s |
| Boot time stuck at min freq (364/480 MHz) | 38.16 s | 37.15 s | **0.00 s** | 0.00 s |
| Boot-phase clocks (Silver / Prime) | 364 / 480 MHz | 364 / 480 MHz | **1459 / 1593 MHz** | 1459 / 1593 MHz |
| Loaded modules / symbol & panic errors | 471 / 0 | 471 / 0 | **471 / 0** | 471 / 0 |

Hardware verified online on device: display (`msm_drm`), touchscreen (`goodix_ts`), Wi-Fi (`wlan0 UP`), Bluetooth (`bluetooth`/`btqca`/`btbcm`), camera (`camera`), audio (`pineapple-mtp-snd-card`/`cs35l43_dlkm`), ultrasonic fingerprint (`mz_qbt_handler`), haptics (`haptic_aac`), ForceTouch (`ndt`), Aicy RGB halo (`leds_aw20072`), charging, and 108 thermal zones.
