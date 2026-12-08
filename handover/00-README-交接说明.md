# 交接说明：AI agent 在本仓库做过的全部改动

> 读者对象：本仓库的下一位维护者 / 另一位作者。
> 目的：让你在不读全部 CI 历史的前提下，知道**谁改了什么、为什么改、现在是什么状态、
> 哪些地方千万不要动**。
> 时间跨度：2026-12-06 ~ 2026-12-08（GitHub Actions run #4 ~ #18 区间）。

---

## 0. 一句话总结

两条 CI 链（01 内核 / 04 recovery）在此之前**连续全红**，根因都不是"代码坏了"，
而是**断言写错**和**资源规划错**：

- **01 内核链**：编译一直是成功的。挂掉的是"产物自检"在找一个
  **在任何内核树上都不会存在的文件** `out/drivers/kernelsu/kernelsu.o`。
  三个 SU 变体连坐失败，stock 因跳过该断言而通过。
- **04 recovery 链**：被误判成 OOM 两次。真因分两层：先**磁盘**
  （`repo sync` 后 146 G 盘只剩 7.4 G），修掉磁盘后暴露**内存**
  （在 15.6 GB RAM 的 runner 上用 `-j4` 构建）。

两条链现已修复并通过（证据见 §4）。

---

## 1. 我改了哪些文件

改动全部落在 **CI 侧**，没有碰内核源码、设备树、打包脚本的业务逻辑：

| 文件 | 改动性质 | 说明 |
| --- | --- | --- |
| `.github/workflows/build-kernel.yml` | 修改 | 重写"产物自检"的双闸门断言（§2.1） |
| `.github/workflows/build-recovery.yml` | **整体重写** | 从"渐进打补丁"改为照抄已验证出片的参考工程（§2.2） |
| `school/`（新增目录） | 新增 10 个文件 | 排障记忆库，含根因分析、取证方法、教训清单、两个 patch |
| `handover/`（本目录） | 新增 | 就是你现在读的这份 |

**没有改动的**：`kernel/src/**`、`device/meizu/m2461/**`、`dt/**`、`external/**`、
`patches/**`、`scripts/ksu-integrate.sh`、`scripts/package-kernel.sh`、
`.github/scripts/ci-publish.sh`、`.github/scripts/gh-retry.sh`、
`.github/scripts/live-snapshot.py`、`build-dtb.yml`、`build-modules.yml`。

---

## 2. 两处核心修复的技术细节

### 2.1 01 内核链：把假阳性断言换成双闸门

**旧断言**（`build-kernel.yml` 第 428 行附近）：

```bash
KOBJ=$(find out -path '*/drivers/kernelsu/kernelsu.o' -print -quit)
if [ -z "$KOBJ" ]; then
  echo "::error::找不到 out/**/drivers/kernelsu/kernelsu.o"
  exit 1
fi
```

**为什么它恒假**：三家上游（SukiSU-Nova / BakaSU / FinaSU）的 `kernel/Kbuild` 都是

```make
kernelsu-objs := core/init.o
kernelsu-objs += feature/xxx.o
...                            # 几十个成员
obj-$(CONFIG_KSU) += kernelsu.o
```

这是 kbuild 的 **composite object**。在**内建**（`=y`）场景下，kbuild 把
`kernelsu-objs` 展开成各个 `.o`，直接 `ar` 进 `out/drivers/kernelsu/built-in.a`，
**磁盘上从不出现 `kernelsu.o` 这个文件**。只有 LKM（`=m`）场景才会 `ld -r` 出
`kernelsu.ko`。

**证据**：失败 run 47627947575 的三份日志（sukisu/bakasu/finasu）里，
`AR drivers/kernelsu/built-in.a` 各有且仅有一条，而
`grep -E 'LD\s+drivers/kernelsu'` 零命中；同时 `System.map` 里有
**344 个 ksu 实体符号**（`T ksu_handle_umount`、`T kernel su_init` 等），
Image magic `0x644d5241` 校验通过。即：**产物完全正确，断言判错了对象**。

**新断言**改为双闸门：

1. `out/drivers/kernelsu/built-in.a` 存在且非空 —— 证明 KSU 代码被编译；
2. `out/System.map` 里 `ksu_*` / `kernelsu_*` 的**强符号**（`T/t/D/d/B/b/R/r`）
   ≥ 20 个 —— 证明它**真的被链接进了 vmlinux → Image**。

第 2 条才是"job 绿但 Image 里没 SU"的真正防线。**关键细节**：正则显式排除
`__kcfi_typeid_*` 这类 **CFI 类型哈希弱符号**（`W`/`v` 段）。实测本仓库
`System.map` 里 26 条 `__kcfi_typeid_*ksu*` 弱符号与 344 条实体符号并存 ——
**用弱符号当判据会重演一次假阴性**。

阈值取 20 而非更严：三家上游实体符号数都在 300 量级，留宽松下限既排除
"零星撞名"，又不会因上游增删函数而误报。

**约束（重要）**：`build-kernel.yml` 第 171-175 行的注释明确写着
`fail-fast: false` + **"编不过的变体必须自己 FAIL 并写明原因，不允许降断言让它变绿"**。
本次修复**不是降断言**，而是把断言换成真实存在的判据 —— 请保持这个原则。

### 2.2 04 recovery 链：为什么是整体重写而不是继续打补丁

我在这条链上前后试了**四代**方案，每代都死在不同地方：

| 代 | 方案 | 死法 |
| --- | --- | --- |
| 1 | 修 lunch 三段式自适应 | `repo sync` 后磁盘 96%，soong bootstrap 阶段被 SIGTERM |
| 2 | 加 8 G swap | swap 步骤被 `if swapon --show \| grep -q '/swapfile'` 短路，**从未执行** |
| 3 | 清理预装工具链 27 G + 回收 `.repo` 18 G | 磁盘解决，暴露内存：8 G swap 峰值吃到 99.5% |
| 4 | zram 承载 swap | zram 在该 runner 上未能启用 |
| **5** | **照抄 `MEIZU21-AERA_Recovery`** | **成功** |

**关键教训**：有一个"已经成功出片"的实现时，照抄优于渐进修补。
那个工程里包含大量未被写下来的隐性约束，逐条猜的成本远高于整体照抄。

重写后的关键参数（**这些数字是有依据的，不要随手改**）：

- `runs-on: ubuntu-latest` + `timeout-minutes: 350`
- `cancel-in-progress: true`
- **构建前释放磁盘**：删预装 dotnet/android SDK/ghc/hostedtoolcache 等，实测回收 27 G
  （`146G 62G 84G 43%` → `146G 35G 112G 24%`）
- **不用 loop 卷**：直接用 runner 原生 `/` 盘。参考工程历史上九次 ENOSPC 的根因
  就是 `maximize-build-space` 那类 action —— 在 `/` 里 fallocate 一个 `/pv.img`
  再挂到 `/build`，写 `/build` 其实在吃 `/`，`df` 会一直报"空闲 90 G"直到
  `pv.img` 无法继续增长，**然后突然全线写失败**
- **16 G 磁盘 swap**（不是 zram）
- **`mka -j3` + `SOONG_UI_JOB_LIMIT=3`** ← 这是真正的解。swap 用量从 8149 MB
  掉到 **228 MB**，说明降并行后工作集直接落进 16 GB 物理内存
- **输出写文件，不管道给 `tail`**。参考工程 run #17/#18 的形态：磁盘 61 G 空闲、
  内存 7.1 G、swap 2.9 G **全部健康**，却收到 exit 143，而且管道把每一行进度
  都吞了 —— 死时日志里什么都没有
- 用**参考工程的设备树**（本仓库那份缺 `aera_m2461.mk`、缺 `prebuilt/`，
  `BoardConfig.mk` 只有一半内容）；保留 `use_own_device_tree` 开关可选覆盖

**构建实况（成功 run）**：`logs/build.log` L0003 明确警告
`You are building on a machine with 15.6GB of RAM` / L0007
`The minimum required amount of free memory is around 16GB`。
**我们是在内存红线上跑通的，`-j3` 是安全点。**

---

## 3. 产物在哪、怎么取

### 3.1 内核（01 链，四变体）

`ci-artifacts` 分支，路径 `ci-artifacts/01-kernel[-<variant>]/<run_id>-success/`：

- `Image-{stock,sukisu,bakasu,finasu}`
- `System.map-*`、`Module.symvers-*`、`.config-*`、`SHA256SUMS-core-*`
- `meizu21-M2461-<variant>-<short_sha>-AnyKernel3.zip`（+ `.sha256`）
- `logs/config-assert-<variant>.txt`、`logs/config-summary-<variant>.txt`

免 token 直取：

```bash
curl -L -O https://raw.githubusercontent.com/FengFaQ/meizu21-kernel/ci-artifacts/ci-artifacts/01-kernel-sukisu/<run>-success/Image-sukisu
```

> **注意**：`ci-artifacts` 分支根下多套了一层 `ci-artifacts/` 目录，
> 真实路径是 `ci-artifacts/ci-artifacts/<wf>/<run>-<status>/`。少写一层会 404。

### 3.2 recovery（04 链）

`recovery.img` 是 **100 MiB**，超过 `ci-publish.sh` 的 50 MB 单文件上限，
所以走独立的 **`dist` 分支**（gzip 后 57 MB）：

```bash
curl -L -O https://raw.githubusercontent.com/FengFaQ/meizu21-kernel/dist/recovery.img.gz
gunzip recovery.img.gz
sha256sum -c <(echo "$(cat recovery.img.sha256)  recovery.img") 2>/dev/null || sha256sum recovery.img
fastboot flash recovery_a recovery.img
fastboot flash recovery_b recovery.img
```

`dist` 分支同时有 `config.txt`（记录 run_id / sha / 原始大小 / 构建时间）和
`recovery.img.sha256`。诊断日志（`build.log` 等）仍在
`ci-artifacts/04-recovery/<run>-success/logs/`。

**为什么是 gzip**：`ci-publish.sh` 有 50 MB 单文件硬上限，
`SKIPPED-LARGE-FILES.txt` 会记录被跳过的文件。这是有意设计，不是 bug。

---

## 4. 验证状态（哪些是"已验证"，哪些是"待观察"）

| 项 | 状态 | 证据 |
| --- | --- | --- |
| 01 链四变体全绿 | ✅ 已验证 | run `47949287356`（commit `29d8eb18`），5 个 job 全 success |
| 01 链新断言真实打印 | ✅ 已验证 | `OK KSU 内建归档 = out/drivers/kernelsu/built-in.a (4254 bytes)` + `OK System.map 中 KSU 实体符号 344 个` |
| 04 链跑通并出片 | ✅ 已验证 | run `47964822391`（commit `f84dc676`），24 step 全绿，构建 `01:30:51` |
| 04 链有独立复现 | ✅ 已验证 | 产物 `recovery.img.gz` 57437660 B vs 参考工程 run 27 的 57437706 B，**仅差 46 字节** |
| 磁盘/内存诊断结论 | ✅ 已验证 | `ci-live` 快照 `04-live/47612275804/snap-053507.txt`：`Mem: 15988 total / 14734 available`、`/dev/root 146G 138G 7.3G 96%` |
| **两条链连续两次都绿** | ⚠️ **待观察** | 目前各只有一次成功记录；见 `school/00-INDEX.md` 的"后续观察点" |

---

## 5. 千万不要做的事

1. **不要为了赶时间把 `-j3` 改回 `-j4`/`-j$(nproc)`。**
   runner 只有 15.6 GB RAM，成功那次 swap 峰值 228 MB、失败那代 8149 MB，
   差别就在并行度。

2. **不要在 04 链引入 `maximize-build-space` 一类的 loop 卷 action。**
   参考工程九次 ENOSPC 全部源于此。用原生 `/` 盘。

3. **不要用 `__kcfi_typeid_*` 弱符号判断 KSU 是否内建。**
   它们"源码编过但没链进 vmlinux"时也会出现。

4. **不要给 `actions/cache` 加 `path: android-src`。**
   AOSP 源码树 76 G+，GitHub 单条 cache 上限 10 GB —— 永远不可能命中，
   step 7「恢复源码树（缓存命中）」是死代码。

5. **不要把构建输出管道给 `tail`/`head`。**
   进程被杀时日志全丢，这是参考工程两次查不到死因的原因。

6. **不要给 `repo init` 加 `--partial-clone`。**
   会和 manifest 里的 `clone-depth="1"` 打架，物化工作树失败
   （`Cannot initialize work tree`）。

7. **不要用 `repo init -g <group>` 做裁剪。**
   没有 `groups` 属性的项目会被静默跳过 —— 而 AERA 的替换仓库正好都没有，
   结果连 `build/envsetup.sh` 都没了。裁剪只用 `remove-project`，
   且必须先 `repo list` 拿到真实清单（点名不存在的项目是硬错误）。

8. **不要连推 `main`。**
   04 链 `cancel-in-progress: true`，连续推送会取消前一次跑，拿不到产物。

---

## 6. 怎么继续排障（取证方法速查）

本次排障全程在**无 GitHub 凭据、直连被墙**的环境下完成，方法可复用：

- **读文件**：`https://gh-proxy.org/https://raw.githubusercontent.com/<owner>/<repo>/<ref>/<path>`
- **大文件（>1 MB）**：`/contents/` 接口返回空 content。必须
  `GET /git/trees/<ref>?recursive=1` 拿 `sha` → `GET /git/blobs/<sha>` 解 base64
- **job 日志**：`/actions/jobs/<job_id>/logs`（镜像上可用；raw 路径反而 403）
- **死前资源快照**：04 链有后台外推机制，写 `ci-live` 分支
  `04-live/<run_id>/snap-<HHMMSS>.txt`。**这是 run 被杀后唯一能拿到的证据** ——
  注意 `if: always()` 的汇总步骤救不了被硬杀的进程，那种情况下 `ci-artifacts`
  上连 `STATUS.txt` 都不会有
- **匿名 API 限流** 60 次/小时；镜像的 `api.github.com` 额度独立且更宽

`school/03-CI取证方法学.md` 有完整版；`school/05-教训清单.md` 有 30+ 条可复用教训
（A 断言类 / B 归因类 / C 资源类 / D 工具类 / E 流程类 / F 构建类）。

---

## 7. `school/` 与 `handover/` 的分工

- `school/` —— **技术记忆库**。根因分析、取证过程、教训清单、两个 `.patch` 文件。
  按主题组织，用于"下次遇到同类问题时查"。
- `handover/`（本目录）—— **交接说明**。按"你接手时需要知道什么"组织：
  改了哪些文件、为什么、现在什么状态、不要动什么。

两份内容有重叠是刻意的：`school/` 面向"复算与深挖"，`handover/` 面向"快速上手"。
