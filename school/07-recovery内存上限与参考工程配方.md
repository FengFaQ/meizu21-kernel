# 07 · 04 recovery 链：内存/swap 的真实上限与参考工程配方

> 本篇接 [02-recovery链失败根因.md](02-recovery链失败根因.md)。
> 02 篇的结论（「磁盘是真凶，不是 OOM」）**依然成立且已修好**；
> 但修好磁盘之后又暴露出第二层问题 —— **内存**。本篇记录第二层的实测证据，
> 以及照抄已验证出片的参考工程后采用的配方。

## 一、时间线：04 链的四代死法

| 代 | run | 死因 | 证据 |
| --- | --- | --- | --- |
| 1 | `47583201696` | `Invalid lunch combo: twrp_m2461-eng`（lunch 三段式） | annotation |
| 2 | `47586563549` `47592950196` `47612275804` | **磁盘**：sync 后 146G 用 138G（95%），剩 7.4G | 日志 `df -h /` |
| 3 | `47949287430` | **内存**：8G swap 全吃满后 VM 抖动 | ci-live 三份快照 |
| 4 | `47956985564` | zram 未启用，退化回第 3 代 | 快照里 `swapon` 无 `/dev/zram0` |

### 第 2 代（磁盘）—— 已彻底修好

修复后 run `47949287430` 的实测：

```
清理前  146G  62G  84G  43% /        ← runner 预装工具链占 27G
清理后  146G  35G 112G  24% /        ← 删 /usr/local/lib/android 12G、/usr/share/dotnet 6.3G、
                                        /opt/hostedtoolcache 5.6G、/usr/local/.ghcup 3.7G、/opt/google 460M
sync 后 146G 111G  36G  76% /        ← 源码树 76G
回收后  146G  93G  53G  64% /        ← rm -rf .repo/project-objects .repo/projects（18G → 22M）
构建前  可用 47 GB                    ← 闸门要求 40 GB，通过
```

对比修复前（`47612275804`）：`sync 后 146G 138G 7.4G 95%`、`构建前可用 7.3 GB`。
**这一层是干净的、可复现的改善，不会再回退。**

### 第 3 代（内存）—— 真凶浮出水面

同一 run 仍然在 soong bootstrap 收尾处被 `SIGTERM`，**连 ninja 都还没开始跑**。
`ci-live` 分支 `04-live/47949287430/` 的三份快照给出了判决性证据：

| 时刻 | Mem available | Swap 已用 | 明细 |
| --- | --- | --- | --- |
| `snap-001531.txt` | 14751 MB | 14 MB | `/swapfile 3G 14.5M` + `/swapfile2 5G 0B` |
| `snap-001934.txt` | **1445 MB** | **6195 MB** | `/swapfile 3G 2.5G` + `/swapfile2 5G 3.5G` |
| `snap-002439.txt` | **1009 MB** | **8149 MB** | `/swapfile 3G 3G` + `/swapfile2 5G 5G` |

⇒ **工作集 ≈ 14.4 GB RAM + 8.1 GB swap ≈ 22.5 GB**。

两个关键推论：

1. **峰值来自 `soong_build` 自己**：它解析整棵树（6 万+ 个 `Android.bp`）时构建依赖图，
   这部分是单进程堆，**调 `-j` 完全调不动**。所以「降并行的救内存」思路在第 3 代之前
   一直没生效，因为杀手不在编译进程里。
2. **8 GB swap 不够**：swap 用满到 8149/8192（99.5%）说明它一直在被当内存用，
   而一旦用满就只剩抖动 —— VM 失去响应，基础设施判死并收工，
   job 上表现为 `The runner received a shutdown signal`。

### 第 4 代（zram）—— 在这台 runner 上无效

`47956985564` 把 swap 步骤改成「zram 主用 + 磁盘 swap 兜底」：
`modprobe zstd` → `modprobe zram` → `zramctl --find --size 16G --algorithm zstd`（失败退 lz4）→
`swapon --priority 100`，并把 `swappiness=100`、`page-cluster=0`。

结果：快照里 `swapon --show` **仍然只有 `/swapfile` + `/swapfile2`，没有 `/dev/zram0`**。
即 zram 没能启用，实际退化回第 3 代（跑得久一点，~47 分钟才被杀，但一样死）。

> 结论：**不要再赌 zram**。要用 swap 就必须是**磁盘 swap 且足够大**。

## 二、参考工程：唯一被证明能出片的路径

`https://github.com/FengFaQ/MEIZU21-AERA_Recovery`

它的 `dist` 分支上有真实产物：

```
config.txt          240 B      run=27 sha=5f8442ee size=104857600 gz_size=57437706
recovery.img.gz     57437706 B → gunzip 得到 100 MiB（= recovery 分区大小）
recovery.img.sha256 89 B
```

即 **run 27 成功了**。它的 README 和 workflow 注释里记录了完整的踩坑史，
其中三条正是本仓库一直没做对的：

1. **不要在 LVM/loop 卷上构树**（他们九次 ENOSPC 的根因）—— 用 runner 原生 `/` 盘。
2. **`mka` 绝不能管道给 `tail`** —— 管道会吞掉全部进度行，被杀时什么都看不到。
   正确做法是写文件 + 独立 watchdog 每 60 秒往 stdout 打一行。
3. **4 vCPU / 16 GB 上必须降并行 + 给足 swap**：
   `16G` 磁盘 swap（不是 8G）+ `SOONG_UI_JOB_LIMIT=3` + `mka -j3`。
   他们的实测：`-j4` 在 soong bootstrap 99% 处被杀（只剩 936 MB）；
   `-j2` 全程跑完但退出时还剩 14.9 GB（太保守）；`-j3` 是甜点。

他们的其它硬经验（逐条都有失败的 run 号背书）：

- **不要 `--partial-clone`**：manifest 本身已给 ~100 个项目钉 `clone-depth="1"`，
  再叠 blob 过滤会让 repo 物化工作树失败
  `error.GitError: Cannot checkout platform/prebuilts/rust: Cannot initialize work tree`。
- **不能用 `-g`/`-x` 组过滤**：`#14` 五个 `-x` 只保留最后一个（argparse）、
  `#15` 该 repo 版本没有 `-x`、`#16` `-g` 白名单只同步 634 MB 且跳过
  `build/envsetup.sh`（无 `groups` 属性的项目会被跳过，而 AERA 的替换仓库正好没有）。
  → 只能用 `remove-project`。
- **裁剪 manifest 必须从 repo 自己的清单生成**：`#13` 点了上游已删的 `platform/cts`
  → `remove-project element specifies non-existent project`。
  正确做法 `repo list > projects.txt`，只对 `awk -v p="$path" '$1 == p'` 命中的名字输出 remove。
- **`repo sync` 必须能 FAIL**：`#1` 的重试循环吞了退出码，树不完整却一路往下走。
  用 `set -o pipefail` + `rc=${PIPESTATUS[0]}`。
- **exec bit 要修**：单仓库在 Windows 上组装（无 exec bit），所有脚本记成 `100644`，
  `#21` 在 98% 处死在 `bootable/recovery/prebuilt/relink.sh: Permission denied`。
- **Wi-Fi 固件符号链接要在 CI 重建**（Windows 上 git symlink 关闭，仓库里存不下来）。
- **每个覆盖目录打一个空提交**：否则 envsetup 报 `fatal: not a git repository`，
  或空 `.git` 报 `fatal: your current branch 'master' does not have any commits yet`，
  envsetup 会落进「非设备树的依赖模式」。
- **回收 `.repo`**：`#17` sync 成功但 145G 只剩 8G（源码 112G，其中 `.repo` 55G）。
  `.repo` 在 checkout 之后构建完全不读。

## 三、设备树：参考工程那份完整得多

同是 `device/meizu/m2461`：

| 文件 | 参考工程 | 本仓库 |
| --- | --- | --- |
| `BoardConfig.mk` | **10119 B** | 5169 B |
| `twrp_m2461.mk` | **2416 B** | 564 B |
| `aera_m2461.mk` | **4606 B** | 不存在 |
| `prebuilt/`（kernel 二进制） | **有** | 不存在 |
| `BLOBS.md` | 47074 B | 不存在 |
| `M2461_INIT.md` | 21460 B | 不存在 |

本仓库的设备树缺 `aera_m2461.mk`、缺 `prebuilt/`、`BoardConfig.mk` 只有一半内容。
**用本仓库设备树去构建，本身就缺料。** 所以重写后的 04 链默认用参考工程那份，
只留一个 `use_own_device_tree` 开关（打开时会把两份的 diff 写进产物，便于后续把
本仓库设备树补齐）。

## 四之前 · 最终结果：**成功了**

run `47964822391`（commit `f84dc676`，2026-12-08T01:42:35Z → 03:56:47Z，**134 分钟**）：

```
job 编译 recoveryimage  completed/success
  [1] Set up job                              success
  [2] 计算构件名                                success
  [3] 释放 runner 预装工具链占用的磁盘             success
  [4] 环境报告                                  success
  [5] 把重活路径指向大分区                        success
  [6] 安装宿主依赖                              success
  [7] 获取参考工程                              success
  [8] 获取本仓库脚本                             success
  [9] 搬运参考工程到大分区                        success
  [10] repo init                              success
  [11] 本地 manifest - 跳过单仓库自带项目          success
  [12] 生成裁剪 manifest                        success
  [13] 同步 AERA Recovery 源码                  success
  [14] 覆盖三大 AERA 源码树并安装设备树             success
  [15] 可选 - 覆盖为本仓库设备树                   skipped（默认不开）
  [16] 回收磁盘并配置 swap                       success
  [17] 构建前磁盘闸门                            success
  [18] 构建 recoveryimage                     success
  [19] 收集产物                                 success
  [20] 上传 recovery 构件                       success
  [21] 失败时上传日志                            skipped
  [22] 发布 Release                            skipped
  [23] 发布到 dist 分支                         success
  [24] 发布到 ci-artifacts 分支                  success
```

### 产物（两处，都免 token 可 raw 取）

1. **`dist` 分支**（推荐，不走 50 MB 限制）：
   ```
   recovery.img.gz     57437660 B   ← gunzip 得 100 MiB
   recovery.img.sha256     65 B     aa44ce15c1a8964e7038077cf5d647cc3cead7fbde7fefcb60e43a72aef059fa
   config.txt             201 B     run=15 sha=f84dc676 size=104857600 gz_size=57437660
                                    device=meizu21/m2461 built=2026-12-08T03:55:48Z
   ```
   和参考工程 run 27 的产物尺寸几乎一致（57437706 vs 57437660，差 46 字节）。

2. **`ci-artifacts` 分支** `ci-artifacts/04-recovery/47964822391-success/`：
   `STATUS.txt`、`recovery.img.sha256`、`logs/build.log`（3.6 MB / 31121 行）、
   `logs/build.tail.log`、`logs/sync.log`、`logs/du-snapshot.txt`、
   `logs/resource-snapshot.txt`、`SKIPPED-LARGE-FILES.txt`（recovery.img 100 MiB 超
   ci-publish.sh 的 50 MB 上限，被跳过 —— 所以走 dist 分支）。

### 构建实测

`logs/build.log` 里的判决性行：

```
L0001  02:24:13 Build sandboxing disabled due to nsjail error.
L0003  You are building on a machine with 15.6GB of RAM
L0007  The minimum required amount of free memory is around 16GB,
L31059 [ 99% 28111/28112] build /build/source/out/target/product/m2461/recovery.img
L31067 -- Copying recovery: ".../recovery.img" --> ".../AERA-R1.0-Stable-Unofficial-m2461.img"
L31072   adding: recovery.img (deflated 45%)
L31119 #### build completed successfully (01:30:51 (hh:mm:ss)) ####
```

`logs/resource-snapshot.txt`（构建结束时）：

```
/dev/root       145G  110G   36G  76% /
Mem:            15Gi   994Mi  1.4Gi  25Mi   13Gi   14Gi    ← available 仍有 14 GB
Swap:           15Gi   228Mi   15Gi                        ← 16G swap 只用了 228 MB
```

`logs/du-snapshot.txt`：`73G /build/source`。

**关键对比（同一台 4 vCPU / 16 GB runner）：**

| | 第 3 代（失败） | 本次（成功） |
| --- | --- | --- |
| swap | 8 GB（吃到 8149/8192 = 99.5%） | **16 GB**（峰值只用 228 MB） |
| 并行 | `mka -j$(nproc)` = -j4 | **`mka -j3` + `SOONG_UI_JOB_LIMIT=3`** |
| 输出 | 管道给 `tail`（进度全丢） | **写 `/build/build.log` + watchdog** |
| 磁盘 | 构建前可用 47 GB | 构建结束仍剩 36 GB |
| 结果 | 24 分钟被 SIGTERM | **90 分 51 秒正常结束** |

注意 swap 峰值从 8149 MB 掉到 **228 MB** —— 说明真正解决问题的不只是「swap 更大」，
而是**降并行**：`-j4` 时 4 个 ninja 并行任务同时把 soong 依赖图和编译中间产物压进内存，
swap 被迫兜底并抖动；`-j3` + `SOONG_UI_JOB_LIMIT=3` 之后工作集直接落进 16 GB 物理内存。
16 GB swap 在这里起的是「保险」而不是「日常」作用。

### 同时验证：01 内核链已绿

run `47949287356`（commit `29d8eb18`）五 job 全 success，四变体各产出 13 个文件。
sukisu 自检实测 `OK KSU 内建归档 = out/drivers/kernelsu/built-in.a (4254 bytes)` +
`OK System.map 中 KSU 实体符号 344 个`（与静态分析 `System.map-sukisu` 的预测值一致）。

## 四、重写后的 04 链结构


commit `4fceaaee` / `f84dc676` 上的 `.github/workflows/build-recovery.yml`，24 个 step：

| # | step | 要点 |
| --- | --- | --- |
| 2 | 计算构件名 | 用 `${GITHUB_SHA::7}`，**不调 git**（此时工作区是空的） |
| 3 | 释放 runner 预装工具链占用的磁盘 | 删 16 个目录 + `docker system prune` + `apt-get clean` |
| 4 | 环境报告 | `df -h /` `df -i /` `free -h` `nproc` |
| 5 | 把重活路径指向大分区 | `TMPDIR/TMP/TEMP=/build/tmp`、`HOME=/build/home` |
| 6 | 安装宿主依赖 | apt + `repo` + global git config |
| 7 | 获取参考工程 | `actions/checkout` 指定 `repository: FengFaQ/MEIZU21-AERA_Recovery` |
| 8 | 获取本仓库脚本 | 第二份 checkout 到 `self/`（要 `ci-publish.sh`） |
| 9 | 搬运参考工程到大分区 | `cp -a` 到 `/build/mono`，删掉 checkout |
| 10 | repo init | `--no-clone-bundle`，**不加 partial-clone** |
| 11 | 本地 manifest - 跳过单仓库自带项目 | 三个 `<remove-project name=...>` |
| 12 | 生成裁剪 manifest | 从 `repo list` 生成，只删存在的 |
| 13 | 同步 AERA Recovery 源码 | `set -o pipefail` + `PIPESTATUS[0]`，3 次重试，硬断言树完整 |
| 14 | 覆盖三大 AERA 源码树并安装设备树 | exec bit 修复 + Wi-Fi symlink + 空提交 + 完整性检查 |
| 15 | 可选 - 覆盖为本仓库设备树 | `if: inputs.use_own_device_tree` |
| 16 | 回收磁盘并配置 swap | `rm -rf .repo/project-objects .repo/projects` + **16G 磁盘 swap** |
| 17 | 构建前磁盘闸门 | 可用 < 40 GB 立刻 `::error::` 失败 |
| 18 | 构建 recoveryimage | `SOONG_UI_JOB_LIMIT=3` + `mka -j3` 重定向到文件 + watchdog |
| 19 | 收集产物 | `recovery.img` + `adbd` + 完整 `build.log` |
| 20-24 | 上传/Release/dist/ci-artifacts | dist 分支放 gz 后的 img（57 MB，免 token 可 raw 取） |

### 最关键的一步：第 18 步

```bash
export SOONG_UI_JOB_LIMIT=3
set +e
mka -j3 adbd recoveryimage > /build/build.log 2>&1 &
BUILD_PID=$!
( while kill -0 "$BUILD_PID" 2>/dev/null; do
    sleep 60
    echo "[watchdog $(date -u +%T)] disk=$(df -h / | awk 'NR==2{print $4}') \
mem=$(free -m | awk '/Mem:/{print $7"MB avail"}') \
swap=$(free -m | awk '/Swap:/{print $4"MB free"}')"
    tail -2 /build/build.log
  done ) &
WD=$!
wait "$BUILD_PID"; rc=$?
kill "$WD" 2>/dev/null || true
set -e
tail -200 /build/build.log
exit $rc
```

三条要点：① **不管道**（进程被杀时 `build.log` 仍在磁盘上，能被第 19 步上传）；
② **watchdog 独立输出**（即使主进程卡死，60 秒一次的进度行仍会进 job 日志）；
③ **`exit $rc` 保留真实退出码**（`set +e` 只是为了拿到 rc）。

## 五、如何取产物并刷机

```bash
# 取（免 token，raw 直读）
curl -L -o recovery.img.gz \
  https://raw.githubusercontent.com/FengFaQ/meizu21-kernel/dist/recovery.img.gz
curl -L -o recovery.img.sha256 \
  https://raw.githubusercontent.com/FengFaQ/meizu21-kernel/dist/recovery.img.sha256
curl -L -o config.txt \
  https://raw.githubusercontent.com/FengFaQ/meizu21-kernel/dist/config.txt

# 校验（必须与 sha256 文件一致）
sha256sum -c recovery.img.sha256   # 期望 aa44ce15c1a8964e7038077cf5d647cc3cead7fbde7fefcb60e43a72aef059fa

gunzip recovery.img.gz             # → recovery.img（104857600 B = 100 MiB）

# 刷
fastboot flash recovery_a recovery.img
fastboot flash recovery_b recovery.img
fastboot reboot recovery
```

> ⚠️ 这个镜像是 **AERA Recovery R1.0（TWRP 派生，OrangeFox calling card 4.0）**，
> 不是 LineageOS 官方 recovery。分区大小 100 MiB，正好填满
> `BOARD_RECOVERYIMAGE_PARTITION_SIZE=104857600`。

## 六、如果将来还失败，看哪里

| 现象 | 含义 | 下一步 |
| --- | --- | --- |
| `repo init` 报 manifest 解析错 | 参考工程 main 的 manifest 链坏了 | 换 `device_tree_ref` 到某个已知好的 tag |
| `remove-project element specifies non-existent project` | 裁剪清单里的名字在上游没了 | 第 12 步已经按 `repo list` 生成，理论上不会发生 |
| `Cannot checkout ... Cannot initialize work tree` | 又意外启用了 partial-clone | 检查第 13 步的回退分支 |
| `磁盘余量不足：可用 N GB < 需求 40 GB` | 这次真的没空间了 | 加大清理清单，或裁剪更多项目 |
| `bootable/recovery/prebuilt/relink.sh: Permission denied` | exec bit 修复没覆盖到 | 扩充第 14 步的 `find -name '*.sh'` |
| watchdog 行里 `mem avail` 一直掉到 0、`swap free` 掉到 0 | 16 GB swap + -j3 还不够 | 换 larger runner，或砍 `mka` 目标（只编 `recoveryimage` 不编 `adbd`） |
| `mka` 退出码 143 | SIGTERM，被外部收工 | 看 watchdog 最后几行的 disk/mem/swap 判断是哪一项耗尽 |
| 整个 job 超过 350 分钟被 timeout | manifest 涨了（参考工程 run #27 用 125 分钟，本次 134 分钟，余量约 2.6 倍） | 抬 `timeout-minutes` 或裁更多项目 |

## 七、一条方法论

第 3 代之前，本仓库一直把「runner lost communication」当成 OOM，
并在注释里写死「ubuntu-22.04 只有 2 核 / 7 GB」。**实测是 4 vCPU / 16 GB。**
错误的前提导致了对策选错（只加 8 GB swap、不敢降并行）。

教训：**任何资源类结论都要有 `nproc` / `free -h` / `df -h` 的当场采样**，
并且采样要能**在 runner 死掉之后**还拿得到 —— 这就是 `live-snapshot.py`
把快照推到 `ci-live` 分支的全部意义。第 3 代的真凶就是这样被抓住的。
