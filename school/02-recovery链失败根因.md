# 04 recovery 链失败根因与修复

## 一、现象与历史

`04 · AERA/TWRP Recovery 编译` 在 main 上一共跑过 11 次，**没有一次成功**：

| run | 编号 | 结论 | 时长 | 死亡形态 |
| --- | --- | --- | --- | --- |
| 47490397332 | #1 | failure | — | — |
| 47494209393 | #2 | failure | — | — |
| 47502451960 | #3 | failure | — | — |
| 47502702345 | #4 | cancelled | — | — |
| 47502702856 | #5 | failure | — | — |
| 47583201696 | #6 | failure | 15.6 min | `Invalid lunch combo: twrp_m2461-eng` |
| 47585939734 | #7 | cancelled | — | — |
| 47586563549 | #8 | failure | 65 min | runner lost communication |
| 47591911578 | #9 | cancelled | — | — |
| 47592950196 | #10 | failure | 68 min | runner lost communication |
| 47612275804 | #11 | failure | **21.8 min** | shutdown signal |

`ci-artifacts` 分支上 6 个历史目录的 `STATUS.txt` **全部 `files: 0`** ——
11 次运行从未产出过任何 `recovery.img`。

## 二、既有诊断是错的

`build-recovery.yml` 里那段长注释（配置 swap 步骤上方）把失败归因为：

> 「ubuntu-22.04 托管 runner 只有 2 核 / 7 GB」
> 「runner 进程被内核 OOM killer 杀掉」
> 「于是这里补 8 GB swap」

实测全部证伪：

| 断言 | 实测 | 出处 |
| --- | --- | --- |
| 只有 2 核 | `nproc` = **4** | `recovery-47612275804.log:725` |
| 只有 7 GB 内存 | `Mem: 15Gi`，`available 14Gi` | 同上 `:723` |
| 峰值需要 8 GB swap | 全程 `Swap: 3.0Gi used 1.0Mi`（几乎没用到） | 同上 `:724`、ci-live 快照 |
| 8 GB swap 已创建 | **从未创建**，见下文 | 同上 `:726` |

## 三、真正的死因：磁盘

run `47612275804`（#11，push，sha `14893e32`）的完整时间线（UTC）：

```
05:16:39  checkout（85064 个文件）
05:16:59  计算构件名
05:16:59  安装宿主依赖          → df -h / : /dev/root 146G 62G 84G 43%   ← 剩 84G
05:17:27  actions/cache         → "Cache not found for input keys: aera-src-aera-16.0-v1"
05:17:27  repo sync 开始
05:34:34  repo sync 结束（17 分 07 秒）→ df -h / : /dev/root 146G 138G 7.4G 95%  ← 只剩 7.4G
05:34:34  放置设备树 / 补齐 blobs
05:34:36  配置 swap（打印「swap 已存在，跳过」）
05:34:36  构建 recoveryimage 开始
05:38:16  Got signal: terminated
05:38:17  soong bootstrap failed with: signal: killed
05:38:17  ##[error]The operation was canceled.
```

**`repo sync` 一步吃掉约 76 GB**，把 146 GB 根分区从 43% 推到 95%。
而 AOSP recovery 的 `out/` 还要 40 GB 量级 —— 空间根本不够。

取消发生在 soong bootstrap 阶段（`[100% 131/131] analyzing Android.bp files` 刚打印完），
连 ninja 编译都没开始。日志尾（`:1108-1117`）：

```
05:38:16 Got signal: terminated
##[error]The runner has received a shutdown signal. This can happen when the runner
          service is stopped, or a manually started runner is canceled.
05:38:17 Still alive, killing subprocesses...
05:38:17 soong bootstrap failed with: signal: killed
[100% 131/131] analyzing Android.bp files and generating ninja file at .../build.twrp_m2461.ninja
FAILED: .../build.twrp_m2461.ninja
error: action cancelled when ninja exited
##[error]The operation was canceled.
```

全日志 grep `No space left|ENOSPC|Cannot allocate|Out of memory|oom-kill|Killed process`
= **0 命中**。磁盘写满时没有 ENOSPC 痕迹，因为进程是被 runner 侧直接 SIGTERM 掉的。
**这正是「磁盘不足」极难定位的原因：它的表象与「被取消」完全一样。**

## 四、决定性证据：ci-live 上的死前快照

`repo sync` 之后 31 秒（05:35:07），构建步里的周期外推把一份快照 PUT 到了 `ci-live`：

```
路径: 04-live/47612275804/snap-053507.txt   (404 B)
https://raw.githubusercontent.com/FengFaQ/meizu21-kernel/ci-live/04-live/47612275804/snap-053507.txt

== free -m ==
               total        used        free      shared  buff/cache   available
Mem:           15988         857         524          49       14606       14734
Swap:           3071           1        3070
== swapon --show ==
NAME      TYPE SIZE USED PRIO
/swapfile file   3G   1M   -2
== df -h / ==
Filesystem      Size  Used Avail Use% Mounted on
/dev/root       146G  138G  7.3G  96% /
```

这一份 404 字节的文件同时判定了三件事：
1. **内存不是瓶颈**（available 14.7 GB）；
2. **swap 只有 runner 自带的 3 GB**，`fallocate -l 8G` 从未执行；
3. **磁盘只剩 7.3 GB（96%）** ← 真正死因。

`ci-live` 下只有这一个目录、这一份文件 —— 外推链路可用，但 run 在 05:38 就被终止，
后续快照再没推出去。

## 五、三个独立的缺陷

### 缺陷 1：`actions/cache` 缓存整个源码树（不可能命中）

```yaml
- name: 缓存 AERA 源码树
  uses: actions/cache@v4
  with:
    path: android-src
    key: aera-src-${{ inputs.sync_branch || 'aera-16.0' }}-v1
```

AERA-16 的 manifest 有 **989 个项目**，`repo sync` 后 76 GB+；
而 GitHub Actions 单仓缓存总量上限 **10 GB**，上传阶段必然失败/被跳过。
实测每次都是 `Cache not found for input keys: aera-src-aera-16.0-v1`，
其后的「恢复源码树（缓存命中）」步骤在 11 次 run 里 **11 次 skipped** ——
纯死代码，且每次白付一次缓存探测的时间。

### 缺陷 2：swap 步骤因镜像自带 swap 而短路

```yaml
if swapon --show | grep -q '/swapfile'; then
  echo "swap 已存在，跳过"
else
  sudo fallocate -l 8G /swapfile || sudo dd if=/dev/zero of=/swapfile bs=1M count=8192
  ...
fi
```

ubuntu-22.04 托管镜像自带 3 GB `/swapfile` 且已 swapon，所以 `grep` 必然命中，
`fallocate` 分支**从来不会执行**。设计意图（8 GB）与实现（3 GB）差 5 GB，
而且这 5 GB 本来也救不了磁盘。

### 缺陷 3：没有构建前的磁盘闸门

没有闸门时，磁盘不够会先浪费 17 分钟 repo sync + 3 分钟 soong bootstrap，
然后以「runner 收到 shutdown signal」的形式失败，日志里一个 ENOSPC 都没有。
排查成本极高（本项目为此误判成 OOM，浪费了多轮修复）。

## 六、修复

### 6.1 磁盘腾挪前移到 `repo sync` 之前

新增「释放 runner 预装工具链占用的磁盘」步骤，删除与本构建无关的预装物：

```
/usr/local/lib/android    /usr/share/dotnet     /opt/ghc
/usr/local/.ghcup          /usr/local/share/boost
/opt/hostedtoolcache       /opt/google
+ docker image prune -af、apt-get autoremove/clean、清 /var/lib/apt/lists
```

ubuntu-22.04 镜像里这些合计 20~30 GB，全部让给源码树与 `out/`。

### 6.2 同步后回收 git 对象库（磁盘不足时）

新增「回收 repo git 对象库（磁盘不足时）」步骤，安全阀为可用空间 < 65 GB 时触发：

```bash
rm -rf .repo/project-objects
rm -rf .repo/projects
find . -path ./.repo -prune -o -name '.git' -print0 | xargs -0 -r rm -rf
```

**为什么安全**：`mka recoveryimage` 全程只读工作树里的文件与 `Android.bp/Android.mk`，
不读 git 历史；`envsetup.sh` 的 `gettop` 是 `realpath`，`lunch`/`mka` 都不调 git。
sync 之后本 workflow 不再需要 git/repo。删之前先把 manifest 摘到 `../sync-meta/` 留档。

`.repo/projects/<name>.git` 才是各项目实际的对象库（工作树里的 `.git` 只是 gitfile
指回它），所以必须连它一起删，否则空间回收不彻底。

### 6.3 移除死缓存

删掉 `actions/cache` 缓存 `android-src` 的步骤与对应的「恢复源码树（缓存命中）」步骤。
`repo sync` 增加 `--optimized-fetch`。

### 6.4 swap 判据改成「总量够不够」

```bash
cur_mb=$(free -m | awk '/^Swap:/ {print $2}')
want_mb=8192
if [ "${cur_mb:-0}" -lt "$want_mb" ]; then
  add_mb=$(( want_mb - cur_mb ))
  # 先确认磁盘余量，不够就跳过（磁盘本来就是瓶颈，绝不能为救内存先撑爆磁盘）
  avail_mb=$(df -Pm / | awk 'NR==2 {print $4}')
  if [ "${avail_mb:-0}" -lt $(( add_mb + 8192 )) ]; then
    echo "::warning::磁盘仅剩 ${avail_mb} MB，跳过补 swap"
  else
    sudo fallocate -l "${add_mb}M" /swapfile2 || sudo dd ... of=/swapfile2
    sudo chmod 600 /swapfile2; sudo mkswap /swapfile2; sudo swapon /swapfile2
  fi
fi
```

### 6.5 新增构建前磁盘硬闸门

```bash
avail_gb=$(df -Pm / | awk 'NR==2 {printf "%d", $4/1024}')
need_gb=40
if [ "${avail_gb:-0}" -lt "$need_gb" ]; then
  echo "::error::磁盘余量不足：可用 ${avail_gb} GB < 需求 ${need_gb} GB"
  exit 1
fi
```

失败立刻以明确结论出现，并附 `du -sh android-src android-src/.repo android-src/out` 明细。

### 6.6 关闭 ccache

```bash
export USE_CCACHE=0
export CCACHE_DISABLE=1
```

原配置 `USE_CCACHE=1` + `CCACHE_DIR="$PWD/.ccache"` 在只剩个位数 GB 的磁盘上是纯负担：
缓存目录在本次 runner 工作区，run 结束即销毁，跨 run 零命中，还要把每个编译产物再复制一份。

## 七、剩余风险（诚实标注）

磁盘腾挪能否把可用空间从 7.4 GB 提到 40 GB 以上，**本地无法验证**
（约束禁止本地编译）。可能的结局：

- 成功：腾挪 + 回收 git 对象库合计释放 ~30-50 GB，够 `out/` 用；
- 仍不够：构建前闸门会明确报出「可用 X GB < 需求 40 GB」，此时需要换更大磁盘的
  runner（或自托管），或按 recovery 实际需要裁剪 989 个 manifest 项目。

无论哪种，**都不会再出现「跑了 20 分钟然后被 shutdown signal 静默杀掉」这种形态** ——
这是本次修复最确定的部分。
