# Flyme 12.6 → 12.7 运行时设备树差异清单

> 生成时间：2026-12-06 · 生成方式：把 12.6 的 `dt/m2461-flyme12.6-v2.dts` 反向解析成树，
> 与 12.7 重建树（`dt/12.7/m2461-flyme12.7-v2.dts`）逐节点/逐属性比对。
> 比对脚本与原始 JSON：`diff-clean.json`（本次重建工作区产物，见文末“复现”）。

## 0. 结论（先看这里）

| 项目 | 12.6 | 12.7 | 判定 |
| --- | ---: | ---: | --- |
| 节点总数 | 4,978 | 4,978 | **完全一致（0 增 0 删）** |
| 属性总数 | 24,245 | 24,245 | 完全一致 |
| `__symbols__` 标签数 | 2,119 | 2,119 | 标签集合与路径 100% 相同 |
| phandle 节点数 | 1,998 | 1,998 | 一致（无重复值） |
| 根属性 | 8 个 | 8 个 | 顺序与内容一致 |
| `/soc` 子节点 | 549 | 549 | 数量一致，顺序有差异 |
| `/reserved-memory` 子节点 | 55 | 55 | 一致 |
| 功能性属性差异（compatible/reg/clocks/电源域/status） | — | — | **0 处** |

**结论：Flyme 12.7 的运行时设备树与 12.6 在结构上等价，差异只有 47 处 phandle 数值重编号
和 2 处子节点排列顺序。因此 12.7 的 CI 校验改为结构断言（model / msm-id / board-id /
节点与属性计数），不再沿用 899,323 字节的逐字节硬断言。**

## 1. 来源差异（为什么会变）

| | Flyme 12.6 | Flyme 12.7 |
| --- | --- | --- |
| vendor_boot DTB | 单个 FDT（Pineapple v2 基础树） | **两个 FDT 顺序拼接**：FDT#1 @0 `totalsize 587384`（Pineapple SoC，msm-id 第二元素 `0x10000`），FDT#2 @587384 `totalsize 584065`（Pineapple **v2** SoC，msm-id 第二元素 `0x20000`）；合并文件 1,171,449 B |
| dtbo.img | 未保留本机 | 25,165,824 B，8 个 u32 大端 header，**40 条** FDT overlay |
| 采用的板级 overlay | M2461 MP（94 fragment） | 同型号 **#13 `overlay-m2461-mp-v2.dtb`**（94 fragment，`meizu,board-id <0x0 0xf>`） |

12.7 的 FDT#2 与 12.6 的基础树同源同版本：把 overlay 触碰的路径排除后，两者在
**3,516 条共同路径上只有 12 处 phandle 数值差异、0 处属性内容差异、0 处节点增删**。

「排除」的定义（口径，2026-12-06 12:56 补；缺了它这 3,516 复现不出来）：

```
common        = 12.7 与 base-fdt2 的共有属性路径                    → 3,593
prop_touched  = common 中属性值与 base-fdt2 不同的                  →    66
child_touched = common 中被 overlay 追加了子节点的                  →    30
touched       = prop_touched | child_touched                       →    77
scope         = common 中排除 touched 的                            → 3,516 ✔
scope 内 12.6 vs 12.7 的 phandle 不同                                →    12 ✔
scope 内非 phandle 的属性内容不同                                    →     0 ✔
```

即「被 overlay 改过属性**或**被追加过子节点」的路径都排除；`diff-clean.json` 的
`base.compared = 3516` 与这个口径一致（old = 12.6，new = 12.7）。

## 2. 12 处基础树 phandle 差异（12.7 相对 12.6）

全部集中在 `/soc` 的音频与电源域子树上，属于 phandle 编号整体平移 1 位，
引用方与被引用方同步改变，**不影响任何硬件行为**。

| 路径 | 12.6 | 12.7 |
| --- | --- | --- |
| `/soc/vote_lpass_core_hw` | `<0x510>` | `<0x50f>` |
| `/soc/vote_lpass_audio_hw` | `<0x511>` | `<0x510>` |
| `/soc/qcom,msm-stub-codec` | `<0x512>` | `<0x511>` |
| `/soc/qcom,audio-pkt-core-platform` | `<0x513>` | `<0x512>` |
| `/soc/qcom,msm-adsp-loader` | `<0x514>` | `<0x513>` |
| `/soc/qcom,msm-adsp-notify` | `<0x515>` | `<0x514>` |
| `/soc/spf_core_platform/qcom,msm-audio-ion` | `<0x517>` | `<0x516>` |
| `/soc/spf_core_platform/qcom,msm-audio-ion-cma` | `<0x518>` | `<0x517>` |
| `/soc/remoteproc-adsp@03000000/glink-edge/qcom,gpr` | `<0x525>` | `<0x524>` |
| `/soc/remoteproc-adsp@03000000/glink-edge/qcom,gpr/q6prm` | `<0x526>` | `<0x525>` |
| `/soc/qcom,mmrm` | `<0x5ea>` | `<0x5e9>` |
| `/soc/qcom,mmrm-test` | `<0x5e9>` | `<0x5ea>` |

## 3. 合并后（运行时树）的完整差异：49 处

### 3.1 子节点顺序（2 处，非功能差异）

| 路径 | 子节点数 | 说明 |
| --- | ---: | --- |
| `/soc` | 549 → 549 | `qcom,qbt_handler` 在 12.6 中位于第 424 位（`qcom,smmu_sde_sec_cb` 之后），在 12.7 中位于第 431 位（`vote_lpass_audio_hw` 之后）；12.6 中 `/soc` 末尾由 overlay 追加的 `reboot_reason`、`regulator-dbo3`、`pmic-pon-log`、`regulator-ocp-notifier`、`gpio_keys`、`meizu,debug-vendor-hooks` 6 个节点，12.7 同样追加，但落位由 fragment 顺序决定 |
| `/soc/pinctrl@f000000` | 163 → 163 | 同上，pinctrl 组插入位置由 fragment 顺序决定 |

节点数量、每个节点的属性与取值都相同，只是兄弟节点在 DTS 中的先后不同。Linux 内核按
`compatible` 与 `reg` 枚举设备，**不依赖兄弟顺序**，因此不构成功能回归。

### 3.2 phandle 重新编号（47 处）

overlay 内的 501 个节点声明了 phandle，合并进运行时树后其中 475 个路径是 base 里没有的新节点
（其余 26 个与 base 路径重合）；运行时树共 1,998 个 phandle = 基础树侧 1,523 + overlay 附加侧 475。

这 47 处数值变化**不是**「12.7 的 base 分配与 12.6 不同」，恰恰相反：**是 12.6 偏离了厂商
base 的分配，12.7 回归了它**。判据如下：

- 26 处重编号中，16 处的路径在 `base-fdt2-pineapple-v2.dtb` 里；
  **这 16 处 `12.6` 与 base 原值相同的为 0/16，`12.7` 与 base 原值相同的为 16/16**。
- 另 10 处落在 overlay 新增节点上（base 里没有对应路径）。
- 以 base-fdt2 的 1,523 条 phandle 路径为基准：`12.7 != base` 有 26 条、`12.6 != base` 有 42 条、
  `12.6 != 12.7` 且都在 base 里的有 16 条，且 `12.7 != base` 是 `12.6 != base` 的子集。
  （那 26 条两侧数值相同，属于 merge 流程对基础树侧的整体重排，与 12.6→12.7 这次变化无关。）
- **注意口径**：「12.7 == base 原值 16/16」只在那 16 个重编号点上成立，不等于 12.7 整棵树等于
  base-fdt2。那 26 条重合路径上 12.7 仍与 base 不同，只是与 12.6 的同位值相同。

机制是**兄弟顺序**，不是 `delta` 平移：`qcom,qbt_handler` 在 `/soc` 下 12.6 位于第 424 位、
12.7 位于第 431 位（base 也是 431）。phandle 按节点遍历顺序分配，它挪位后身后那 14 个节点整体
前移 1、phandle 各减 1，它自己则从 `0x50f` 变成 `0x526`。merge.py 的 `delta = max(base phandle)`
两次构建都相同（基础树侧 max 两侧都是 `0x07d7`，delta 差为 0），**不能**用来解释这次差异。

另，§2 的 12 行表格记录的是**运行时树 12.6 → 12.7** 的变化（old = 12.6，new = 12.7），不是
base 侧的分配差异；`diff-clean.json` 的 `base.changed` 与之同源，`removed_from_base` 与
`added_to_base` 均为 0。

以上数值的复现材料：`MEIZU21/out/reports/16-DTB对比与基线工具.md` §5.1–§5.6（dt-dev，2026-12-06），
`out/reports/16-doc-claims.log` 逐条对照。本节于 2026-12-06 12:56 按该报告改正（原句见 git 历史）。

47 处属性的 phandle 数值不同，逐条如下：

| 路径 | 12.6 | 12.7 |
| --- | --- | --- |
| `/reserved-memory/cnss_wlan_region` | `<0x7db>` | `<0x7df>` |
| `/soc/pinctrl@f000000/cnss_pins/cnss_wlan_en_active` | `<0x7d8>` | `<0x7dc>` |
| `/soc/pinctrl@f000000/cnss_pins/cnss_wlan_en_sleep` | `<0x7d9>` | `<0x7dd>` |
| `/soc/pinctrl@f000000/goodix_irq` | `<0x7df>` | `<0x7d9>` |
| `/soc/pinctrl@f000000/m68_irq` | `<0x7e0>` | `<0x7da>` |
| `/soc/pinctrl@f000000/qupv3_se4_spi_cs_sleep` | `<0x7de>` | `<0x7d8>` |
| `/soc/qcom,audio-pkt-core-platform` | `<0x513>` | `<0x512>` |
| `/soc/qcom,cnss-kiwi@b0000000` | `<0x7dc>` 及 `<0x7d9>` `<0x7d8>` | `<0x7e0>` 及 `<0x7dd>` `<0x7dc>` |
| `/soc/qcom,mmrm` | `<0x5ea>` | `<0x5e9>` |
| `/soc/qcom,mmrm-test` | `<0x5e9>` | `<0x5ea>` |
| `/soc/qcom,msm-adsp-loader` | `<0x514>` | `<0x513>` |
| `/soc/qcom,msm-adsp-notify` | `<0x515>` | `<0x514>` |
| `/soc/qcom,msm-stub-codec` | `<0x512>` | `<0x511>` |
| `/soc/qcom,pcie@1c00000/pcie0_rp/cnss_pci0` | `<0x7dd>` `<0x7db>` `<0x7da>` | `<0x7e1>` `<0x7df>` `<0x7de>` |
| `/soc/qcom,pcie@1c00000/pcie0_rp/cnss_pci0/cnss_pci_iommu_group0` | `<0x7da>` | `<0x7de>` |
| `/soc/qcom,qbt_handler` | `<0x50f>` | `<0x526>` |
| `/soc/qcom,qupv3_1_geni_se@ac0000/spi@a90000` | `<0x133 0x7de>` | `<0x133 0x7d8>` |
| `/soc/qcom,qupv3_1_geni_se@ac0000/spi@a90000/goodix-berlin@0` | `<0x7df>` | `<0x7d9>` |
| `/soc/qcom,qupv3_i2c_geni_se@9c0000/i2c@990000/forcetouch@72` | `<0x7e1>` `<0x7e0>` | `<0x7db>` `<0x7da>` |
| `/soc/remoteproc-adsp@03000000/glink-edge/qcom,gpr` | `<0x525>` | `<0x524>` |
| `/soc/remoteproc-adsp@03000000/glink-edge/qcom,gpr/q6prm` | `<0x526>` | `<0x525>` |
| `/soc/spf_core_platform` | `<0x516>` | `<0x515>` |
| `/soc/spf_core_platform/lpass-cdc` | `<0x51a>`、`<0x510 0x00 0x511 0x00>` | `<0x519>`、`<0x50f 0x00 0x510 0x00>` |
| `/soc/spf_core_platform/lpass-cdc/rx-macro@6AC0000/rx_swr_master` | `<0x510 0x00 0x511 0x00>` | `<0x50f 0x00 0x510 0x00>` |
| `/soc/spf_core_platform/lpass-cdc/va-macro@6D44000` | `<0x511 0x00>` | `<0x510 0x00>` |
| `/soc/spf_core_platform/lpass-cdc/va-macro@6D44000/va_swr_master` | `<0x510 0x00 0x511 0x00>` | `<0x50f 0x00 0x510 0x00>` |
| `/soc/spf_core_platform/lpass-cdc/wsa-macro@6B00000/wsa_swr_master` | `<0x510 0x00 0x511 0x00>` | `<0x50f 0x00 0x510 0x00>` |
| `/soc/spf_core_platform/lpass-cdc/wsa-macro@6B00000/wsa_swr_master/wsa884x@02170220` | `<0x51a>` | `<0x519>` |
| `/soc/spf_core_platform/lpass-cdc/wsa-macro@6B00000/wsa_swr_master/wsa884x@02170221` | `<0x51a>` | `<0x519>` |
| `/soc/spf_core_platform/lpass-cdc/wsa2-macro@6AA0000/wsa2_swr_master` | `<0x510 0x00 0x511 0x00>` | `<0x50f 0x00 0x510 0x00>` |
| `/soc/spf_core_platform/lpass-cdc/wsa2-macro@6AA0000/wsa2_swr_master/wsa884x@02170220` | `<0x51a>` | `<0x519>` |
| `/soc/spf_core_platform/lpass-cdc/wsa2-macro@6AA0000/wsa2_swr_master/wsa884x@02170221` | `<0x51a>` | `<0x519>` |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000` | `<0x519>`、`<0x510 0x00 0x511 0x00>` | `<0x518>`、`<0x50f 0x00 0x510 0x00>` |
| `/soc/spf_core_platform/qcom,msm-audio-ion` | `<0x517>` | `<0x516>` |
| `/soc/spf_core_platform/qcom,msm-audio-ion-cma` | `<0x518>` | `<0x517>` |
| `/soc/spf_core_platform/sound` | `<0x511 0x00>`；`<0x525 0x519 0x51a>`；`<0x512 0x51a 0x6dc 0x6ea 0x6eb 0x6ec 0x6ed 0x6ee>` | `<0x510 0x00>`；`<0x524 0x518 0x519>`；`<0x511 0x519 0x6dc 0x6ea 0x6eb 0x6ec 0x6ed 0x6ee>` |
| `/soc/vote_lpass_audio_hw` | `<0x511>` | `<0x510>` |
| `/soc/vote_lpass_core_hw` | `<0x510>` | `<0x50f>` |

（上表按路径聚合，多值单元格表示同一节点内多个属性的变化。）

### 3.3 引用完整性

对 `phandle` / `*-supply` / `*-handle` / `pinctrl-N` / `memory-region` / `clocks` /
`power-domains` / `interconnects` / `resets` / `iommus` / `dmas` / `thermal-sensors` 等
逐 cell 校验：12.6 与 12.7 均为 **1,998 个 phandle、4,027 处 phandle 引用、152 处“悬空”**，
且**悬空集合逐条相同**。这些悬空是原厂 DTB 自带的假阳性（`thermal-sensors` 第二个 cell
是传感器 id、`pinctrl-names` 被误判为 phandle 列表等），12.6 已接受为基线，12.7 继承同一基线。
`dt/12.7/check-runtime-dtb.py` 的 `KNOWN_DANGLING_BASELINE = 152` 就取自这里：悬空数
超过 152 即判定为引入了新的坏引用。

## 4. 12.7 新增/确认的事实

- overlay 的 94 个 fragment 落到 **45 个不同 target**：`/soc` 19 个、`/soc/thermal-zones` 9 个、
  `/soc/pinctrl@f000000` 9 个、`/soc/qcom,spmi@c42d000` 7 个、`/soc/spf_core_platform/lpass-cdc` 4 个、
  `/reserved-memory` 4 个、`/soc/sdhci@8804000` 2 个、`/soc/ssusb@a600000` 2 个等。
- `__fixups__` 的 199 个符号在基础树 2,119 条 `__symbols__` 中**0 缺失**；`__local_fixups__`
  的 384 个偏移全部命中；phandle 平移 `delta = 0x5f8`，overlay 的 501 个 phandle
  （`0x1..0x1f5`）映射到 `0x5f9..0x7ed`，占用连续、无冲突。
- 仅由 overlay 带入的 `/reserved-memory` 节点 6 个，与 12.6 注释的 fragment 归属完全一致：
  `mzversion_region@0xd4e00000`（fragment@28，phandle `0x679`）、
  `bootloader_mem@0x81ce4000`（fragment@32，`0x62a`）、`splash_region`（fragment@56，`0x6cf`）、
  `demura_region_0`（`0x6d0`）、`demura_region_1`（`0x6d1`）、
  `cnss_wlan_region`（fragment@80，`0x7df`）。
- 魅族板级专属节点 4 个：`/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_meizu_amoled_m2461_cmd`、
  `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_meizu_amoled_default_vid`、
  `/soc/meizu,debug-vendor-hooks`、`/soc/qcom,meizu-stub-codec`。

## 5. 产物尺寸与哈希

| 产物 | 字节 | sha256 |
| --- | ---: | --- |
| `dt/12.7/vendor_boot-12.7.dtb`（原厂 dtb 段，两个 FDT） | 1,171,449 | `c2287904d777fe86bdb2723ba70d53c4df7102bd7e250d16d835d256a59f6e0c` |
| `dt/12.7/base-fdt1-pineapple.dtb` | 587,384 | `e5970fd3fbad6d520b0b56e7d99d7559399082a13f684b0e0aab34a9fbb9ed31` |
| `dt/12.7/base-fdt2-pineapple-v2.dtb` | 584,065 | `f48f48c4255734be8a88c607f6e90a3eb782edab2e1cd69919cb727b0fd635ea` |
| `dt/12.7/overlay-m2461-mp-v2.dtb`（dtbo #13） | 391,162 | `77986e04f358ff89212e19087a488ac27005bd41a778a156249826537ed84b2f` |
| `dt/12.7/m2461-flyme12.7-v2.dts` | 1,356,576 | `b221b652e29c6fb9e4f8b5e1057b1a4432bc746dbde826873f766d4d0f65e415` |
| `dt/m2461-flyme12.6-v2.dts`（对照） | 1,368,395 | — |

> 全部 16 条 M2461 overlay 的字节数与 sha256 见 `dt/12.7/MANIFEST.tsv`。

**编译后 DTB 尺寸**：本机没有 dtc/gcc，编译只能由 `.github/workflows/build-dtb.yml` 完成。
工作区的参考序列化器对 12.6 树输出 900,221 B（真实 dtc 产物 899,323 B，差 898 B 来自
原厂字符串表去重，我们不复制该去重），对 12.7 树输出同样的 900,221 B；因此 12.7 的
dtc 产物应落在 899,3xx–900,2xx 区间。**CI 会打印真实字节数与 sha256 并写进
`ci-artifacts` 分支，请以那里为准，不要在文档里硬编码尺寸。**

## 6. 复现

重建工具随仓库提交在 `dt/12.7/tools/`（纯 python，不需要 dtc / fdtoverlay / gcc）：

```bash
cd dt/12.7

# 1) 拆分 vendor_boot 的 dtb 段 → base-fdt1-pineapple.dtb / base-fdt2-pineapple-v2.dtb
python3 tools/rebuild.py split vendor_boot-12.7.dtb

# 2) 提取 dtbo.img 中 meizu,board-id 首元素为 0x0 的 16 条 overlay
#    （其余 24 条属 M2469 / M2481 / EVB，会打印但不会落盘）
python3 tools/rebuild.py extract /path/to/dtbo.img

# 3) 按 fdtoverlay/libufdt 语义合并（__fixups__ + __local_fixups__ + phandle 平移）
python3 tools/rebuild.py merge base-fdt2-pineapple-v2.dtb overlay-m2461-mp-v2.dtb

# 4) 反编译成 DTS（dtc 1.7.0 -O dts 风格）
#    加 --provenance 会附上注释块，输出应与本目录的 m2461-flyme12.7-v2.dts 逐字节相同
python3 tools/rebuild.py dts merged.dtb m2461-flyme12.7-v2.dts --provenance

# 5) 校验
python3 verify-artifacts.py .          # 提取产物的字节 / sha256
python3 check-runtime-dtb.py merged.dtb # 运行时树的结构断言（CI 同一脚本）
```

`tools/` 里的模块：

| 文件 | 作用 |
| --- | --- |
| `dtlib.py` | FDT 二进制解析（header/rsvmap/struct 块）、节点模型、值格式化 |
| `merge.py` | fdtoverlay/libufdt 语义：`__fixups__` 符号解析、`__local_fixups__` 偏移修补、phandle 平移 `delta = max(base phandle)` |
| `dtsout.py` | dtc 1.7.0 `-O dts` 风格渲染（含 dtc 的“字符串 vs cells”判定规则） |
| `fdtwrite.py` | FDT 序列化，用于自检与产物尺寸预估 |
| `rebuild.py` | 命令行入口（split / extract / merge / dts / all） |

> 重跑一遍可验证：`merge` 得到 900,221 B / `79c90b6cdaa4e1370c77bc9fae96bb51ded80f81645403477181615083b7a7ba`，
> `dts` 的正文与仓库里 `m2461-flyme12.7-v2.dts` 的正文**逐字节相同**（仓库版本只是多了
> 文件头与文件尾的 provenance 注释）。
