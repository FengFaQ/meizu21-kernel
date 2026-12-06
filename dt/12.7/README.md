# Flyme 12.7 运行时设备树（dt/12.7）

本目录是 Flyme 12.7 运行时设备树的**可复现重建**，替代 12.6 的 `dt/m2461-flyme12.6-v2.dts`。
所有输入都是从原厂镜像里按偏移切出来的只读字节，未经修改。

## 目录内容

| 文件 | 字节 | 说明 |
| --- | ---: | --- |
| `vendor_boot-12.7.dtb` | 1,171,449 | 12.7 `vendor_boot.img` 的 dtb 段，**两个 FDT 顺序拼接** |
| `base-fdt1-pineapple.dtb` | 587,384 | FDT#1 @0 — Pineapple SoC（msm-id 第二元素 `0x10000`） |
| `base-fdt2-pineapple-v2.dtb` | 584,065 | FDT#2 @587384 — Pineapple **v2** SoC（msm-id 第二元素 `0x20000`），**运行时树的基座** |
| `overlay-m2461-*.dtb` | 16 个 | 12.7 `dtbo.img` 中 `meizu,board-id` 首元素为 `0x0` 的 M2461 板级 overlay |
| `overlay-m2461-mp-v2.dtb` | 391,162 | **实际采用**的那条：dtbo #13，M2461 MP，`meizu,board-id <0x0 0xf>` |
| `m2461-flyme12.7-v2.dts` | 1,356,576 | 重建后的运行时树（基础树 + 板级 overlay 合并） |
| `MANIFEST.tsv` | — | 所有输入的序号/字节/sha256/board-id/msm-id/fragment 数/model |
| `DIFF-12.6-12.7.md` | — | 与 12.6 的逐节点差异清单（**先读这个**） |
| `diff-clean.json` | — | 差异清单的机器可读版本 |
| `check-runtime-dtb.py` | — | 运行时树的**结构断言**（CI 与本地同一脚本） |
| `verify-artifacts.py` | — | 提取产物的**字节/sha256 断言** |
| `tools/` | — | 重建工具（split / extract / merge / dts），纯 python，不依赖 dtc |

## 关键结论

- 12.7 的 dtbo.img 是 **40 条** overlay，覆盖 M2461（`board-id 0x0/*`，16 条）、
  M2469（`0x2/*`，6 条）、M2481（`0x1/*`，16 条）、EVB（`0x3/0x0`，2 条）。
  偶数序号是 v1 stepping，奇数是 v2 —— 本机型 v2 必须取奇数序号。
- 重建树与 12.6 的运行时树**节点集合完全相同**（4,978 节点、24,245 属性、2,119 个
  `__symbols__` 标签），差异只有 47 处 phandle 数值重编号和 2 处子节点顺序，
  **0 处**功能属性（compatible / reg / clocks / 电源域 / status）变化。
- 因此 12.7 的 CI 校验**不再逐字节比对**（旧基线 899,323 B 是特定 dtc 版本的产物），
  改为结构断言：magic、根 `model`、`compatible`、`qcom,msm-id` 第二元素 `0x20000`、
  `meizu,board-id` 首元素 `0x0`、phandle 唯一且引用可解析、魅族板级节点存在。

## 编译产物尺寸与 sha256

本机没有 gcc/dtc/make（也没有 WSL），DTB **只能由 CI 编译**：

- 工作流：`.github/workflows/build-dtb.yml` 的 `dtb_12_7` job（GitHub 的 job id 不允许含点号）
- 校验脚本：`check-runtime-dtb.py`（结构）+ `verify-artifacts.py`（字节）
- 产物落在 `ci-artifacts` 分支的 `ci-artifacts/03-dtb-12.7/<run-id>-<conclusion>/`

本地用与仓库同源的序列化器（`tools/fdtwrite.py`）得到的**参考值**：

| | 字节 | sha256 |
| --- | ---: | --- |
| 12.7 重建树（参考序列化） | 900,221 | `79c90b6cdaa4e1370c77bc9fae96bb51ded80f81645403477181615083b7a7ba` |
| 12.6 树的同一序列化器输出 | 900,221 | — |
| 12.6 的真实 dtc 产物 | 899,323 | `f5dd706d…b8d1` |

参考序列化器比真实 dtc 多 898 B，原因是原厂 dtc 会对字符串表做后缀去重而我们没有复制
该去重。所以 **12.7 的 dtc 产物会落在 899,3xx–900,2xx 区间**，CI 会打印真实字节数与
sha256 并写入 `ci-artifacts` 分支 —— **以那里为准，不要在文档里硬编码尺寸**。

## 复现

```bash
cd dt/12.7
python3 tools/rebuild.py split   vendor_boot-12.7.dtb
python3 tools/rebuild.py extract /path/to/dtbo.img
python3 tools/rebuild.py merge   base-fdt2-pineapple-v2.dtb overlay-m2461-mp-v2.dtb
python3 tools/rebuild.py dts     merged.dtb m2461-flyme12.7-v2.dts --provenance
python3 verify-artifacts.py .            # 输入字节/sha256
python3 check-runtime-dtb.py merged.dtb  # 运行时树结构断言
```

最后一条 `dts --provenance` 复现出来的 DTS 应与本目录里的**逐字节相同**
（sha256 `b221b652…65e415`）—— 这就是"可复现"的判据：树内容来自镜像字节，
注释块来自 `tools/provenance.py`。

`merge` 的 stats 应为
`delta=1528(0x5f8) applied=94 local_fixups=384 base_refs=403 symbols=2119 missing_symbol_paths=0`。
