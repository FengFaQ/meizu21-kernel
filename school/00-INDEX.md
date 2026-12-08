# meizu21-kernel CI 失败分析与修复记忆库

本目录是 `FengFaQ/meizu21-kernel` 仓库 CI（GitHub Actions）排障的经验沉淀。
每条结论都标注了**证据出处**（日志行号 / API 端点 / 分支路径），便于复算与反驳。

## 索引

| 文件 | 内容 |
| --- | --- |
| [01-ak3-内核链失败根因.md](01-ak3-内核链失败根因.md) | 01 内核链（AK3 四变体矩阵）失败根因与修复 |
| [02-recovery链失败根因.md](02-recovery链失败根因.md) | 04 recovery 链失败根因与修复 |
| [03-CI取证方法学.md](03-CI取证方法学.md) | 如何在无凭据、被墙的环境里取到 GitHub 上的证据 |
| [04-本机环境与访问通道.md](04-本机环境与访问通道.md) | 本机工具链、网络通道、凭据实况 |
| [05-教训清单.md](05-教训清单.md) | 踩过的坑，逐条可复用 |
| [06-修复落地说明.md](06-修复落地说明.md) | 补丁、应用方式、验证结果、预期观察点 |
| [07-recovery内存上限与参考工程配方.md](07-recovery内存上限与参考工程配方.md) | 修好磁盘后暴露的第二层（内存）与参考工程配方，**含成功 run 的完整记录** |

## 现状（2026-12-08）

| 工作流 | 状态 | 关键 run | 产物 |
| --- | --- | --- | --- |
| `01 · 内核编译（AK3，多 SU 变体）` | ✅ **success** | `47949287356`（commit `29d8eb18`） | 四变体各 13 个文件在 `ci-artifacts/01-kernel-*/47949287356-success/` |
| `04 · AERA/TWRP Recovery 编译` | ✅ **success** | `47964822391`（commit `f84dc676`） | `dist` 分支 `recovery.img.gz` 57437660 B（→ 100 MiB） |

recovery 取产物（免 token）：

```bash
curl -L -O https://raw.githubusercontent.com/FengFaQ/meizu21-kernel/dist/recovery.img.gz
gunzip recovery.img.gz
# sha256 = aa44ce15c1a8964e7038077cf5d647cc3cead7fbde7fefcb60e43a72aef059fa
fastboot flash recovery_a recovery.img
fastboot flash recovery_b recovery.img
```


## 一句话结论

- **01 内核链**：编译一直是成功的。失败点是 `build-kernel.yml` 的「产物自检」在找一个
  **在任何内核树上都不存在的文件** `out/drivers/kernelsu/kernelsu.o`（composite object
  被 kbuild 展开进 `built-in.a`，磁盘上不落该文件）。stock 变体因跳过该断言而通过，
  三个 SU 变体全红。**这是假阳性断言，不是集成失败。**
- **04 recovery 链**：既有判断错了两次。
  1. 「runner 内存不足 / OOM」→ 实测 `Mem available 14 GB`、`nproc=4`。
     第一层真因是**磁盘**：`repo sync` 后 `/dev/root 146G` 已用 `138G`，只剩 `7.4G`（95%）。
     已修（清理预装工具链 27G + 回收 `.repo` 18G），修后构建前可用 47 GB。
  2. 磁盘修好后暴露第二层：**内存**。`ci-live` 快照显示工作集 ≈ **14.4 GB RAM + 8.1 GB swap
     ≈ 22.5 GB**，8 GB swap 被吃到 99.5% 后 VM 抖动，被基础设施以 shutdown 信号收工。
     zram 在这台 runner 上没能启用，不要赌。
  ⇒ 正解是照抄唯一出过片的
  [MEIZU21-AERA_Recovery](https://github.com/FengFaQ/MEIZU21-AERA_Recovery)（`dist` 分支
  有 run 27 的 `recovery.img.gz` 57 MB）：**16 GB 磁盘 swap + `SOONG_UI_JOB_LIMIT=3` +
  `mka -j3` + 绝不管道给 tail + 用它的设备树（本仓库那份缺 `aera_m2461.mk`/`prebuilt/`，
  `BoardConfig.mk` 只有一半）**。
- **01 内核链已修复并验证通过**：run `47949287356` 五个 job 全绿，四变体全部产出
  `Image-*` / `System.map-*` / AnyKernel3 zip；新断言实测打印
  `OK KSU 内建归档 = out/drivers/kernelsu/built-in.a (4254 bytes)` +
  `OK System.map 中 KSU 实体符号 344 个`（sukisu）。

## 两条链的最终 run（判据基线）

| 工作流 | run | 提交 | 时长 | 结论 |
| --- | --- | --- | --- | --- |
| 01 · 内核编译（AK3，多 SU 变体） | `47949287356` | `29d8eb18` | 约 40 分 | success（5 job 全绿） |
| 04 · AERA/TWRP Recovery 编译 | `47964822391` | `f84dc676` | **134 分**（构建 90 分 51 秒） | success（24 step 全绿） |

参照：参考工程 `MEIZU21-AERA_Recovery` 的成功档位是 124–125 分钟，134 分钟在正常范围。

## 后续观察点

1. 两条链现在都是**单次成功**，还没有「连续两次绿」的证据；下一次 `main` 推送若改动
   `kernel/src/**` 或 `device/meizu/m2461/**` 会自动重跑，届时看是否复现。
2. 04 链 `cancel-in-progress: true`，若同一分支连续推送会取消前一跑 —— 想拿到产物时
   不要连推。
3. 构建在 15.6 GB RAM 的边界上（`logs/build.log` L0003/L0007 明确警告「minimum required
   is around 16GB」）。`-j3` 是安全点，**不要为了赶时间改回 `-j4`/`-j$(nproc)`**。
4. `dist` 分支的 `recovery.img.gz` 是 gzip 换来的体积（100 MiB → 57 MB），因为
   `ci-publish.sh` 有 50 MB 单文件上限；刷机前必须 `gunzip`。
