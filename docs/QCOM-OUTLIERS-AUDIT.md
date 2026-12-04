# 高通大型外部模块差异审计 / Qualcomm Large-Module Outliers Audit

> **语言 / Language**: [简体中文](#简体中文) · [English](#english)（中文为首选语言 / Chinese primary）

---

## 简体中文

本审计文档记录了对原厂 Flyme 12.6.0 ROM 与本开源仓构建产物之间若干高通大模块差异的核查结论。此处**未强行生成伪造空桩补丁**，这是一项基于证据的诚实工程决策。

### 1. `qca_cld3_kiwi_v2`（Wi-Fi）——无真实功能缺失

此前怀疑原厂与自编之间约 30 项导出符号 / 138 项函数差异系配置宏关闭所致，经逐项核验后证实并非如此：

- `external/qca/qcacld-3.0/configs/pineapple_gki_kiwi_v2_defconfig` 已全部开启 `CONFIG_WLAN_FEATURE_11BE_MLO=y`、`CONFIG_DP_TRACE=y`、`CONFIG_WLAN_CFR_ENABLE=y`、`CONFIG_WLAN_ENH_CFR_ENABLE=y`、`CONFIG_WLAN_FEATURE_11BE=y`。
- 16,627 / 16,726 个原厂函数名与 987 / 989 个原厂导出名已存在于当前源码树中。
- 仅存在于原厂的少量符号为 debugfs 处理函数、ETSI-13 地区法规辅助函数、`readl`/`writel` 内联差异以及上游已移除的旧拼写 `cm_csr_diconnect_done_ind`。
- `__qdf_bug` 仅在开启 `CONFIG_SLUB_DEBUG` 时非内联展开；`cfr_set_filter` 为 `static`；`cdp_mlo_dev_ctxt_attach` 属编译内联形态差异，非功能关闭。
- 全量原厂 472 模块中，上述 989 个 `qca` 导出符号的**外部模块导入消费者为 0**，不会影响任何模块加载或功能。

### 2. `msm_drm`（显示驱动）——存在 63 项原厂闭源 OEM xOFP 层缺口

- `external/display-drivers` 内已包含魅族显示适配层（`msm/meizu/meizu_display_{private,adfr,adfr_logic,brightness}.c`），覆盖 AOD 息屏显示、ADFR 自适应刷新率、星光亮度与同步背光。
- 原厂 `msm_drm.ko` 额外包含一套闭源 **OEM xOFP** 层，涉及 **63 个函数**（完整清单见同目录 `MSM-DRM-OEM-GAP.tsv`）：
  - 屏下指纹局部/全局高亮度激发（OFP/FOD/HBM）；
  - PWM / DC 调光切换；
  - 屏幕 Demura / Mura 补偿；
  - 面板寄存器 / DSI 命令调试与 ESD 状态查询。
- 上述 63 个函数在现有开源显示源码树中均不存在；如伪造空壳函数只会导致“编译通过但运行时静默失效”，因此诚实保留缺口并记录在 `MSM-DRM-OEM-GAP.tsv`。

### 3. `qcom_hv_haptics` 与 `machine_dlkm`

- `qcom_hv_haptics`（高通马达）源码未随当前外部包分发（注：魅族 21 实机主用瑞声线性马达 `haptic_aac`）。
- `machine_dlkm` 缺少 4 个模拟 Type-C 耳机检测辅助函数（`usbc_analog_*`）。

### 4. 补齐所需外部输入汇总

| 缺口项 | 所需补充输入 |
| --- | --- |
| `msm_drm` OEM xOFP 显示层（63 函数） | 原厂闭源 `msm_drm`/`dsi` xOFP/HBM/PWM-DC/Demura 源码或深度反汇编重建 |
| `qcom_hv_haptics` | 对应版本上游 `qcom-hv-haptics` 源码树 |
| `machine_dlkm` `usbc_analog_*` | 含模拟 Type-C 检测逻辑的音频源码修订 |

---

## English

This decision record documents the audit of Qualcomm large-module outliers between the stock Flyme 12.6.0 ROM and this open-source build. No fake stub patch is emitted; that is a deliberate, evidence-backed engineering decision.

### 1. `qca_cld3_kiwi_v2` (Wi-Fi) — No Functional Feature Gap

We checked whether the ~30 export / 138 function differences came from disabled Kbuild feature flags (`CONFIG_DP_TRACE`, MLO, CFR, etc.). Evidence shows otherwise:

- `external/qca/qcacld-3.0/configs/pineapple_gki_kiwi_v2_defconfig` already enables `CONFIG_WLAN_FEATURE_11BE_MLO=y`, `CONFIG_DP_TRACE=y`, `CONFIG_WLAN_CFR_ENABLE=y`, `CONFIG_WLAN_ENH_CFR_ENABLE=y`, and `CONFIG_WLAN_FEATURE_11BE=y`.
- 16,627 / 16,726 stock function names and 987 / 989 stock export names already exist in the source tree.
- Stock-only symbols are debugfs handlers, ETSI-13 regulatory helpers, `readl`/`writel` arch inlines, and the removed upstream typo `cm_csr_diconnect_done_ind`.
- `__qdf_bug`, `cfr_set_filter`, and `cdp_mlo_dev_ctxt_attach` differ only by compiler/inlining shape, not disabled functionality.
- All 989 stock `qca` exports have **zero external module importers** across the entire stock module set, so module loading cannot be broken.

### 2. `msm_drm` (Display) — Real 63-Function Closed OEM xOFP Gap

- `external/display-drivers` includes the Meizu display layer (`msm/meizu/meizu_display_{private,adfr,adfr_logic,brightness}.c`) providing AOD state, ADFR min-fps/dynamic-TE, star brightness, and synclights.
- The stock `msm_drm.ko` additionally contains a closed-source **OEM xOFP** layer of **63 functions** (enumerated in `MSM-DRM-OEM-GAP.tsv`):
  - Under-display fingerprint dimlayer & local/global HBM;
  - PWM / DC dimming switch;
  - Mura / Demura compensation;
  - Panel register / DSI command debug and ESD / panel-dead status.
- None of those 63 symbols exist in the open-source display tree. Generating no-op stubs would silently fail at runtime, which is worse than documenting the gap honestly.

### 3. `qcom_hv_haptics` and `machine_dlkm`

- `qcom-hv-haptics` source is not shipped in this external source pack (note: Meizu 21 uses AAC linear motor `haptic_aac` as its primary haptics driver).
- `machine_dlkm` is missing four `usbc_analog_*` analog USB-C headset detection helpers.

### 4. Missing Inputs Summary

| Gap | Missing Input |
| --- | --- |
| `msm_drm` OEM display layer (63 funcs) | Closed OEM `msm_drm`/`dsi` source (xOFP, HBM, PWM/DC, Demura, panel-dead) or disassembly reconstruction |
| `qcom_hv_haptics` | Matching upstream `qcom-hv-haptics` source tree |
| `machine_dlkm` `usbc_analog_*` | Audio tree revision containing USB-C analog detection |
