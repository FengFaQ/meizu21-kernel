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

## 一句话结论

- **01 内核链**：编译一直是成功的。失败点是 `build-kernel.yml` 的「产物自检」在找一个
  **在任何内核树上都不存在的文件** `out/drivers/kernelsu/kernelsu.o`（composite object
  被 kbuild 展开进 `built-in.a`，磁盘上不落该文件）。stock 变体因跳过该断言而通过，
  三个 SU 变体全红。**这是假阳性断言，不是集成失败。**
- **04 recovery 链**：既有的「runner 内存不足 / OOM」判断是**错的**。实测
  `Mem available 14 GB`、`nproc=4`。真正死因是**磁盘**：`repo sync` 后
  `/dev/root 146G` 已用 `138G`，只剩 `7.4G`（95%），soong bootstrap 到 130/131 就被
  shutdown 信号打断。同时 `actions/cache` 缓存 76 GB 源码树**永远不可能命中**
  （单仓缓存上限 10 GB），而 8 GB swap 步骤因镜像自带 3 GB `/swapfile` 而**从未执行过**。
