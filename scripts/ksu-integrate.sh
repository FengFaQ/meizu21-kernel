#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
#
# ksu-integrate.sh — 把上游 KernelSU 系实现以 in-tree 方式挂进内核树，并固化
#                   defconfig 与本变体专属改动（FinaSU 管理器证书注入）。
#
# 用法：
#   ksu-integrate.sh --variant <stock|sukisu|bakasu|finasu> \
#                    [--kernel-src <dir>] [--work <dir>] [--defconfig <file>] \
#                    [--commit <40位sha>] \
#                    [--cert-size <0xNNNN> --cert-hash <64位hex>] \
#                    [--dry-run]
#
# 为什么不用上游 kernel/setup.sh：
#   * SukiSU-Nova 的 setup.sh 克隆私有镜像 https://git.zako.shirkneko.top:20004/...（CI 不可达）
#   * BakaSU 的 setup.sh 走 curl | bash 自行克隆，ref 不可控
#   * FinaSU 的 setup.sh 默认 ref 是 dev，与仓库 default_branch master 不一致
# 因此本脚本自己 clone（pin 40 位 SHA）+ 手写三步挂载（symlink / Makefile / Kconfig）。
#
# ---------------------------------------------------------------------------
# 日志契约（跨任务接口，格式不得改动）：
#   本脚本在成功路径上打印恰好一行结构化自述：
#     KSU_INTEGRATE variant=<stock|sukisu|bakasu|finasu> repo=<owner/name|none> \
#                   commit=<40位sha|none> dir=<实际解析出的路径|->
#   * variant 全小写，只取上述四个值
#   * stock 也打印（variant=stock repo=none commit=none dir=-），不作格式例外
#   * commit 一律完整 40 位 SHA，分支名/短 SHA 直接拒绝
#   * dir 是 realpath 之后的绝对路径（不是写进链接的字面量）
# ---------------------------------------------------------------------------
# 平台约束：
#   非 Linux 环境下符号链接不会落盘（Windows 检出常见 core.symlinks=false，
#   120000 blob 会变成几十字节的普通文本文件），此时报错形如
#     drivers/kernelsu/Makefile: No such file or directory
#   极易被误判成「KSU 仓库没拉下来」，进而诱导人把 ln -sf 改坏成 cp -a。
#   所以：非 Linux 且非 --dry-run → 直接拒绝执行（在任何写动作之前）。
#   --dry-run 在任何平台都可以跑，它只打印计划、不碰文件。
set -euo pipefail

PROG=${0##*/}
SELF_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P)
REPO_ROOT=$(CDPATH= cd -- "$SELF_DIR/.." && pwd -P)

log()  { printf '[%s] %s\n' "$PROG" "$*"; }
warn() { printf '[%s][warn] %s\n' "$PROG" "$*" >&2; }
die()  { printf '[%s][error] %s\n' "$PROG" "$*" >&2; exit 1; }

# python 解释器：CI（ubuntu）用 python3；本机 dry-run 也常只有 python。
# 允许用 PYTHON 环境变量显式覆盖，避免 Windows 上 python3 落到 Store 别名。
PY=${PYTHON-}
if [ -z "$PY" ]; then
  if command -v python3 >/dev/null 2>&1 && python3 -c '' >/dev/null 2>&1; then
    PY=python3
  elif command -v python >/dev/null 2>&1 && python -c '' >/dev/null 2>&1; then
    PY=python
  else
    PY=python3
  fi
fi

usage() {
  sed -n '4,16p' "$0" | sed 's/^# \{0,1\}//'
}

# ---------------------------------------------------------------------------
# 变体表：每个变体的上游仓库、分支、默认 pin SHA、以及「必须成立的配置行」。
# 默认 SHA 只作「未传 --commit 时的兜底」；workflow 里另有显式 env 列出同一组
# SHA（升版本时应当能在一处看到、在一处改动）。
# ---------------------------------------------------------------------------
KSU_REPO_SUKISU=SukiSU-Nova/SukiSU-Nova
KSU_BRANCH_SUKISU=main
KSU_SHA_SUKISU=1439545f12bffe0263690ba862139b70ee5f20cf

KSU_REPO_BAKASU=Baka-SU/BakaSU
KSU_BRANCH_BAKASU=main
KSU_SHA_BAKASU=8b98ae9133db451b18069e162fd888742f7d2dd3

KSU_REPO_FINASU=LyraVoid/FinaSU
KSU_BRANCH_FINASU=master
KSU_SHA_FINASU=0383600a527a0b37c07d64de2bc0419172d5b576

VARIANT=
KERNEL_SRC=$REPO_ROOT/kernel/src
WORK=
DEFCONFIG=
COMMIT=
CERT_SIZE=${KSU_CERT_SIZE-}
CERT_HASH=${KSU_CERT_HASH-}
# 证书出身：本次用的管理器 APK 资产名（动态提取时是 Release 里的文件名，
# 显式传入时是 KSU_CERT_ASSET 或 'explicit'）。它只进 .build-info 与日志，
# asset id 只进日志 —— 包内留名字是为了几周后还能答「这份包信任的是哪个 APK」。
CERT_ASSET=${KSU_CERT_ASSET-}
DRY_RUN=0

while [ $# -gt 0 ]; do
  case "$1" in
    --variant)      VARIANT=${2:-}; shift 2 ;;
    --variant=*)    VARIANT=${1#*=}; shift ;;
    --kernel-src)   KERNEL_SRC=${2:-}; shift 2 ;;
    --kernel-src=*) KERNEL_SRC=${1#*=}; shift ;;
    --work)         WORK=${2:-}; shift 2 ;;
    --work=*)       WORK=${1#*=}; shift ;;
    --defconfig)    DEFCONFIG=${2:-}; shift 2 ;;
    --defconfig=*)  DEFCONFIG=${1#*=}; shift ;;
    --commit)       COMMIT=${2:-}; shift 2 ;;
    --commit=*)     COMMIT=${1#*=}; shift ;;
    --cert-size)    CERT_SIZE=${2:-}; shift 2 ;;
    --cert-size=*)  CERT_SIZE=${1#*=}; shift ;;
    --cert-hash)    CERT_HASH=${2:-}; shift 2 ;;
    --cert-hash=*)  CERT_HASH=${1#*=}; shift ;;
    --dry-run)      DRY_RUN=1; shift ;;
    -h|--help)      usage; exit 0 ;;
    *)              die "未知参数: $1（用 --help 看用法）" ;;
  esac
done

[ -n "$VARIANT" ] || die "缺少 --variant（可选值：stock|sukisu|bakasu|finasu）"

# variant 归一化为全小写；只接受四个取值
VARIANT=$(printf '%s' "$VARIANT" | tr '[:upper:]' '[:lower:]')
case "$VARIANT" in
  stock|sukisu|bakasu|finasu) ;;
  *) die "非法的 --variant '$VARIANT'；只接受 stock|sukisu|bakasu|finasu" ;;
esac

# stock：不集成任何东西，但日志契约要求同样打印一行（格式不作例外）。
if [ "$VARIANT" = stock ]; then
  log "variant=stock：不注入任何 KSU 实现（纯原厂内核）"
  printf 'KSU_INTEGRATE variant=stock repo=none commit=none dir=-\n'
  exit 0
fi

# 证书参数必须成对：只给一半时静默转去动态提取，会让人以为「我指定了证书」，
# 实际用的是上游最新 APK 的值，与 .build-info 记下的出身对不上。
if { [ -n "$CERT_SIZE" ] || [ -n "$CERT_HASH" ]; } \
   && ! { [ -n "$CERT_SIZE" ] && [ -n "$CERT_HASH" ]; }; then
  die "证书参数必须成对给出（当前 CERT_SIZE='$CERT_SIZE' CERT_HASH='$CERT_HASH'）
  处置：同时给 --cert-size 与 --cert-hash；或两者都不给，让脚本从上游 Release 动态提取。"
fi
# 证书只对 finasu 有意义；给了却没用在 finasu 上，是调用方搞错了变体。
if [ "$VARIANT" != finasu ] && { [ -n "$CERT_SIZE" ] || [ -n "$CERT_HASH" ]; }; then
  die "变体 $VARIANT 不接受证书参数（证书注入只用于 finasu）
  处置：去掉 --cert-size/--cert-hash，或改用 --variant finasu。"
fi

# ---------------------------------------------------------------------------
# 变体 → 上游参数
# ---------------------------------------------------------------------------
case "$VARIANT" in
  sukisu) KSU_REPO=$KSU_REPO_SUKISU; KSU_BRANCH=$KSU_BRANCH_SUKISU; KSU_SHA_DEFAULT=$KSU_SHA_SUKISU ;;
  bakasu) KSU_REPO=$KSU_REPO_BAKASU; KSU_BRANCH=$KSU_BRANCH_BAKASU; KSU_SHA_DEFAULT=$KSU_SHA_BAKASU ;;
  finasu) KSU_REPO=$KSU_REPO_FINASU; KSU_BRANCH=$KSU_BRANCH_FINASU; KSU_SHA_DEFAULT=$KSU_SHA_FINASU ;;
esac

# commit 只接受完整 40 位十六进制 SHA；分支名/短 SHA/tag 一律拒绝
PIN_SHA=${COMMIT:-$KSU_SHA_DEFAULT}
case "$PIN_SHA" in
  *[!0-9a-fA-F]*|"") die "--commit 只接受完整 40 位十六进制 SHA，收到 '$PIN_SHA'（不接受分支名，见下方说明）
  例：FinaSU 的 kernel/setup.sh:6 默认 ref 是 dev，而仓库 default_branch 是 master；
      用分支名会让「编的是哪一版」变成不可知。" ;;
esac
[ "${#PIN_SHA}" -eq 40 ] || die "--commit 必须是 40 位 SHA，收到 ${#PIN_SHA} 位：'$PIN_SHA'（用 git rev-parse <ref> 解析后再传）"
PIN_SHA=$(printf '%s' "$PIN_SHA" | tr '[:upper:]' '[:lower:]')

# kernel-src 必须存在且是内核树（有 drivers/ 与 arch/arm64/configs/）
[ -d "$KERNEL_SRC" ] || die "--kernel-src 不存在或不是目录：$KERNEL_SRC"
KERNEL_SRC=$(CDPATH= cd -- "$KERNEL_SRC" && pwd -P)
[ -d "$KERNEL_SRC/drivers" ] || die "--kernel-src 下没有 drivers/：$KERNEL_SRC"
[ -d "$KERNEL_SRC/arch/arm64/configs" ] || die "--kernel-src 下没有 arch/arm64/configs/：$KERNEL_SRC（内核树根应是含 drivers/、arch/ 的那一层）"

[ -n "$DEFCONFIG" ] || DEFCONFIG=$KERNEL_SRC/arch/arm64/configs/m2461_defconfig
[ -f "$DEFCONFIG" ] || die "defconfig 不存在：$DEFCONFIG"
DEFCONFIG=$(CDPATH= cd -- "$(dirname -- "$DEFCONFIG")" && pwd -P)/$(basename -- "$DEFCONFIG")

[ -n "$WORK" ] || WORK=$REPO_ROOT/out/ksu-work
# 不在 dry-run 阶段创建目录（dry-run 不写文件）；此处只做路径规范化
WORK_ABS=$("$PY" - "$WORK" <<'PY'
import os, sys
print(os.path.abspath(os.path.normpath(sys.argv[1])))
PY
)

# 两个"内核"变量名很像但毫无关系，这里一次说清，后面不再重复：
#   KSU_KERNEL = 上游 KSU 仓库 clone 下来的 kernel/ 子目录（里面是 Kbuild/Kconfig）
#   KERNEL_SRC = 我们自己的内核源码树根（make -C 的那个目录）
KSU_DIR=$WORK_ABS/$VARIANT/KernelSU
KSU_KERNEL=$KSU_DIR/kernel
DRIVER_DIR=$KERNEL_SRC/drivers
LINK_PATH=$DRIVER_DIR/kernelsu
STAMP=$WORK_ABS/$VARIANT/.ksu-integrate.stamp

# ---------------------------------------------------------------------------
# 符号守卫的两组表（必须在 dry-run 之前定义，dry-run 要把它们打印出来）
#
# 分成两组的理由：这两组查的**不是同一个对象**。
#   A 组查上游 KSU 仓库的 kernel/Kconfig —— 是「上游有没有声明这个符号」。
#   B 组查我们自己的内核树 —— 是「内核能不能提供这个符号」。
# 曾经它们被混成一个 SYMS 数组，统一拿去 $KSU_KERNEL/Kconfig 里 grep，
# 于是 KALLSYMS_ALL/KPROBES/EXT4_FS 三个内核符号在上游 KSU 里必然 0 命中，
# 三个 SU 变体在集成步 3~4 秒即死（run 47616870297，job 145978991098/1112/1115）。
# 混组不是因为数组写错，是因为「运行前提」四个字没写清「谁提供这个前提」：
# 它们确实是运行前提，但提供者是内核，不是 KSU。
# ---------------------------------------------------------------------------

# A 组：上游 KSU 的 Kconfig。注意 KSU_API_KCONFIG 指「上游仓库的 kernel/ 子目录」，
# 不是我们的内核树（内核树是 $KERNEL_SRC，两者毫无关系）。
KSU_API_KCONFIG=$KSU_KERNEL/Kconfig

# B 组：内核符号 → 提供它的 Kconfig，用精确路径而不是全树 grep
#（全树 75,288 个文件既慢，又可能命中帮助文本里的同名字样）。
# 三条路径均已用 `git show HEAD:<path> | grep -nE '^\s*config <SYM>\s*$'` 复核：
#   KALLSYMS_ALL  kernel/src/init/Kconfig:1756
#   KPROBES       kernel/src/arch/Kconfig:40      ← 不在 kernel/kprobes/ 下
#   EXT4_FS       kernel/src/fs/ext4/Kconfig:29
KERNEL_SYM_PATHS=(
  'KALLSYMS_ALL:init/Kconfig'
  'KPROBES:arch/Kconfig'
  'EXT4_FS:fs/ext4/Kconfig'
)

# A 组符号：通用 KSU + 变体专属（sukisu 该分支 Kconfig 无 KSU_SUSFS 条目）
SYMS_KSU=(KSU)
case "$VARIANT" in
  sukisu) : ;;
  bakasu) SYMS_KSU+=(KSU_TRACEPOINT_HOOK KSU_MANUAL_HOOK KSU_SUSFS) ;;
  finasu) SYMS_KSU+=(KSU_HOOK_TRACEPOINT KSU_HOOK_SUSFS_INLINE KSU_SUSFS) ;;
esac

# 自述行的证书后缀：只有 finasu 带这两段字段，其它变体返回空串。
# 为什么只给 finasu：证书注入是它的专属步骤，sukisu/bakasu 没有「信任哪个 APK」
# 这个问题；给它们也加字段只会让 .build-info 多两个恒为 none 的噪音行。
cert_suffix() {
  [ "$VARIANT" = finasu ] || return 0
  # 出身要能自己推导：dry-run 不调用 resolve_finasu_cert（那是写动作前的阶段），
  # 所以 CERT_ASSET 可能还没被赋值。此时「size 与 hash 都显式给了」只可能来自
  # 显式传入，答 explicit 比答 none 诚实——none 会让人以为没有证书。
  # 只给一半不算：那种输入会在真实执行时被忽略并转去动态提取（见入口处互斥校验）。
  local asset=${CERT_ASSET:-}
  if [ -z "$asset" ]; then
    if [ -n "$CERT_SIZE" ] && [ -n "$CERT_HASH" ]; then asset=explicit; else asset=none; fi
  fi
  printf ' cert_asset=%s cert_size2=%s' "$asset" "${CERT_SIZE:-none}"
}

# 表格渲染：dry-run 用它打印「符号 | 检查对象 | 命中路径」。
# A 组的命中路径在 clone 之前不存在，故如实标注而不是假装查过。
print_symbol_tables() {
  local item sym rel path
  log "SYMS_A（查上游 KSU Kconfig，共 ${#SYMS_KSU[@]} 个）"
  for sym in "${SYMS_KSU[@]}"; do
    log "  A | $sym | $KSU_API_KCONFIG | (clone 后才校验，现为计划值)"
  done
  log "SYMS_B（查内核树，共 ${#KERNEL_SYM_PATHS[@]} 个）"
  for item in "${KERNEL_SYM_PATHS[@]}"; do
    sym=${item%%:*}
    rel=${item#*:}
    path=$KERNEL_SRC/$rel
    if [ -f "$path" ]; then
      log "  B | $sym | $KERNEL_SRC | $path（存在）"
    else
      log "  B | $sym | $KERNEL_SRC | $path（不存在！）"
    fi
  done
}

# dir= 的计划值：非 dry-run 时会用 realpath 覆盖成真实解析结果
PLANNED_DIR=$("$PY" - "$KSU_KERNEL" <<'PY'
import os, sys
print(os.path.abspath(os.path.normpath(sys.argv[1])))
PY
)

# ---------------------------------------------------------------------------
# 符号守卫（函数定义放在这里：dry-run 之后就要用到 B 组，A 组用到时才调）
# ---------------------------------------------------------------------------
# A 组守卫：上游 KSU Kconfig 必须**声明**这些符号。
# 失败含义 = 「上游改名/删了这个符号」，处置是人工核对本变体的配置行。
check_upstream_symbols() {
  local sym
  for sym in "$@"; do
    grep -qsE "^[[:space:]]*config[[:space:]]+${sym}[[:space:]]*$" "$KSU_API_KCONFIG" && continue
    die "上游 KSU 未声明 config $sym（$KSU_REPO@$PIN_SHA）
  检查对象：$KSU_API_KCONFIG  ← 上游仓库的 kernel/ 子目录，不是我们的内核树
  诊断：grep -nE '^[[:space:]]*config[[:space:]]+$sym' $KSU_API_KCONFIG → 无命中
  处置：上游改名/删除了该符号，需人工确认本变体的配置行。不要静默跳过。"
  done
}

# B 组守卫：内核树必须**能提供**这些符号（否则写进 defconfig 也是废行）。
# 失败含义 = 「内核侧没有这个符号 / 内核树布局变了」，与上游 KSU 无关。
# 为什么值得提前查：kconfig 遇到未定义符号会**静默丢弃、只告警**，
# 等产物自检 grep out/.config 报错时已经编译了十几分钟；这里几秒钟就能报。
check_kernel_symbols() {
  local item sym rel path
  for item in "${KERNEL_SYM_PATHS[@]}"; do
    sym=${item%%:*}
    rel=${item#*:}
    path=$KERNEL_SRC/$rel
    [ -f "$path" ] || die "内核树无法提供 config $sym —— 该 Kconfig 文件不存在：$path
  检查对象：$KERNEL_SRC（我们的内核树），与上游 KSU 无关
  处置：内核 Kconfig 布局变了；查清 config $sym 现在由哪个文件提供，更新脚本里的 KERNEL_SYM_PATHS。"
    grep -qsE "^[[:space:]]*config[[:space:]]+${sym}[[:space:]]*$" "$path" && continue
    die "内核树无法提供 config $sym —— 这行写进 defconfig 也不会生效
  检查对象：$path  ← 我们的内核树，与上游 KSU 无关
  诊断：grep -nE '^[[:space:]]*config[[:space:]]+$sym' $path → 无命中
  后果：kconfig 会静默丢弃该行、只告警；直到产物自检 grep out/.config 才发现，
        那时已编译十几分钟。所以在这里提前失败。"
  done
}

# ---------------------------------------------------------------------------
# dry-run 判定 → 平台闸门 → 写动作
# dry-run 必须能在任何平台跑（那是本机唯一的验证手段）；
# 一旦要真写文件，非 Linux 就直接死，且位置必须在任何写动作之前。
# ---------------------------------------------------------------------------
if [ "$DRY_RUN" = 1 ]; then
  log "== DRY-RUN：只打印计划，不做任何克隆/写入/链接 =="
  if [ "$(uname -s)" != Linux ]; then
    log "[platform] non-Linux but --dry-run, skipping write gate"
  else
    log "[platform] Linux，真实执行时会通过平台闸门"
  fi
  log "variant      : $VARIANT"
  log "upstream     : $KSU_REPO @ $PIN_SHA (branch $KSU_BRANCH)"
  log "kernel-src   : $KERNEL_SRC"
  log "work         : $WORK_ABS"
  log "defconfig    : $DEFCONFIG"
  print_symbol_tables
  log "would clone  : gh-retry git $KSU_DIR $KSU_REPO -b $KSU_BRANCH → git checkout --detach $PIN_SHA"
  log "would link   : ln -sfn <rel($KSU_KERNEL → $DRIVER_DIR)> $LINK_PATH"
  log "would append : obj-\$(CONFIG_KSU) += kernelsu/  →  $DRIVER_DIR/Makefile"
  log "would insert : source \"drivers/kernelsu/Kconfig\"  →  $DRIVER_DIR/Kconfig（endmenu 之前）"
  log "would write  : defconfig 托管块 → $DEFCONFIG"
  case "$VARIANT" in
    finasu)
      if [ -n "$CERT_SIZE" ] && [ -n "$CERT_HASH" ]; then
        log "would inject : Kbuild 第二信任槽 KSU_EXPECTED_SIZE2=$CERT_SIZE KSU_EXPECTED_HASH2=$CERT_HASH"
      else
        log "would inject : Kbuild 第二信任槽 —— 证书未给出，真实执行时会先尝试从 FinaSU 最新 Release 动态提取，失败即 exit 1"
      fi
      ;;
    *) log "would inject : （本变体无证书注入）" ;;
  esac
  log "dir (计划值) : $PLANNED_DIR"
  printf 'KSU_INTEGRATE variant=%s repo=%s commit=%s dir=%s%s\n' \
    "$VARIANT" "$KSU_REPO" "$PIN_SHA" "$PLANNED_DIR" "$(cert_suffix)"
  exit 0
fi

# 平台闸门：位置在 dry-run 判定之后、任何写动作之前
if [ "$(uname -s)" != Linux ]; then
  die "非 Linux 环境符号链接不落盘，集成结果不可信；请用 --dry-run 或交 CI
  （本机 core.symlinks=false 时 ln -sfn 会落成几十字节的普通文本文件，
    随后构建报 drivers/kernelsu/Makefile: No such file or directory——
    那个报错长得像「KSU 仓库没拉下来」，实际是符号链接没落盘。
    正确做法是交给 Linux CI，不要把 ln -sfn 改成 cp -a。）"
fi

command -v "$PY" >/dev/null 2>&1 || die "缺少 python 解释器（$PY）：本脚本用纯 stdlib 做文本手术，CI 上 apt 已装 python3。可用 PYTHON=<path> 指定。"
command -v git >/dev/null 2>&1 || die "缺少 git"

# ---------------------------------------------------------------------------
# 0) 内核侧符号守卫（B 组）—— 位置在 clone 与三步挂载之前
# ---------------------------------------------------------------------------
# B 组只读 $KERNEL_SRC，不依赖上游 clone，所以没有理由排在 clone 之后。
# 代价在 run 47616870297 里看得很清楚：06:16:07.390 建符号链接 → .393 追加
# Makefile → .495 插入 Kconfig source → .498 才 die。一个「内核侧不可能满足」
# 的错误，先污染了工作树三处才报出来，而工作树一旦脏了，下一次重跑就要靠
# 幂等逻辑去收拾。前移之后同一个错误在几秒内、且在任何写动作之前失败。
#
# 注意：A 组不能前移 —— 它查的是上游 kernel/Kconfig，clone 之前那个文件不存在。
# dry-run 里两者都只打印「计划值」，不假装查过（见 print_symbol_tables）。
check_kernel_symbols

# ---------------------------------------------------------------------------
# 幂等：stamp 命中且挂载点全部正确 → 直接复用，不重复 clone/追加
# ---------------------------------------------------------------------------
integration_is_current() {
  [ -f "$STAMP" ] || return 1
  local s_variant s_commit
  s_variant=$(sed -n 's/^variant=//p' "$STAMP" | head -n1)
  s_commit=$(sed -n 's/^commit=//p' "$STAMP" | head -n1)
  [ "$s_variant" = "$VARIANT" ] || return 1
  [ "$s_commit" = "$PIN_SHA" ] || return 1
  [ -f "$KSU_KERNEL/Kbuild" ] || return 1
  [ -e "$LINK_PATH" ] || return 1
  grep -q 'obj-\$(CONFIG_KSU) += kernelsu/' "$DRIVER_DIR/Makefile" || return 1
  grep -q 'source "drivers/kernelsu/Kconfig"' "$DRIVER_DIR/Kconfig" || return 1
  return 0
}

# ---------------------------------------------------------------------------
# 符号链接三态判定（本机 core.symlinks=false 时 120000 blob 落成文本文件）
#   1) islink() 真        → 真链接，realpath 比对
#   2) 单行文本 ≤4096 B   → text-link，normpath(dirname + 内容) 比对
#                         （内容必须不是「已存在的路径」，否则是别的文件而非链接占位）
#   3) 都不是             → 报错，并点明 core.symlinks=false
# 注意：CI 上走第 1 分支；第 2/3 分支只服务「幂等重跑」和「目标已存在」的现场诊断。
# ---------------------------------------------------------------------------
LINK_STATE=$(
"$PY" - "$LINK_PATH" "$KSU_KERNEL" <<'PY'
import os, sys

path, expected = sys.argv[1], os.path.abspath(sys.argv[2])

def emit(kind, resolved, note=""):
    print("\x1f".join([kind, resolved or "-", note]))
    sys.exit(0)

if not os.path.lexists(path):
    emit("absent", "", "挂载点不存在，将新建")
if os.path.islink(path):
    emit("link", os.path.realpath(path), "真符号链接")
if os.path.isfile(path):
    size = os.path.getsize(path)
    with open(path, "rb") as fh:
        raw = fh.read()
    lines = raw.splitlines()
    if 0 < size <= 4096 and len(lines) == 1:
        text = lines[0].decode("utf-8", "replace").strip()
        if text and not os.path.exists(text):
            cand = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(path)), text))
            emit("textlink", cand, "text-link（core.symlinks=false 检出）")
        emit("unknown", "", "单行文本，但内容是可解析的现存路径，判不出是链接占位")
    emit("unknown", "", "普通文件且不是单行短文本（%d B, %d 行）" % (size, len(lines)))
emit("unknown", "", "既不是链接也不是普通文件")
PY
)
LINK_KIND=$(printf '%s' "$LINK_STATE" | cut -d$'\x1f' -f1)
LINK_RESOLVED=$(printf '%s' "$LINK_STATE" | cut -d$'\x1f' -f2)
LINK_NOTE=$(printf '%s' "$LINK_STATE" | cut -d$'\x1f' -f3)

link_is_ok() {
  [ "$LINK_KIND" = link ] || [ "$LINK_KIND" = textlink ] || return 1
  [ "$LINK_RESOLVED" = "$(realpath -m -- "$KSU_KERNEL")" ]
}

if integration_is_current && link_is_ok; then
  log "已集成且与 stamp 一致（variant=$VARIANT commit=$PIN_SHA），跳过写动作"
  RESOLVED_DIR=$(realpath -- "$KSU_KERNEL")
  # 复用路径也要把证书出身念出来，否则第二次跑同一个变体时自述行会掉字段，
  # 下游 .build-info 就会写成 none —— 那正是回填链断点的形状。
  if [ "$VARIANT" = finasu ]; then
    CERT_ASSET=${CERT_ASSET:-$(sed -n 's/^cert_asset=//p' "$STAMP" | head -n1)}
    CERT_SIZE=${CERT_SIZE:-$(sed -n 's/^cert_size=//p' "$STAMP" | head -n1)}
    CERT_ASSET=${CERT_ASSET:-none}
  fi
  printf 'KSU_INTEGRATE variant=%s repo=%s commit=%s dir=%s%s\n' \
    "$VARIANT" "$KSU_REPO" "$PIN_SHA" "$RESOLVED_DIR" "$(cert_suffix)"
  exit 0
fi

# ---------------------------------------------------------------------------
# 1) clone / 检出 pin SHA
# ---------------------------------------------------------------------------
mkdir -p "$WORK_ABS/$VARIANT"

clone_at_sha() {
  local dest=$1 repo=$2 branch=$3 sha=$4
  if [ -d "$dest/.git" ]; then
    local have
    have=$(git -C "$dest" rev-parse HEAD 2>/dev/null || true)
    if [ "$have" = "$sha" ]; then
      log "复用已克隆的 $repo @ $sha"
      return 0
    fi
    log "已存在的克隆指向 $have，重新检出到 $sha"
    if git -C "$dest" cat-file -e "$sha^{commit}" 2>/dev/null; then
      git -C "$dest" checkout --quiet --detach "$sha"
    elif git -C "$dest" fetch --quiet --depth 1 origin "$sha"; then
      git -C "$dest" checkout --quiet --detach "$sha"
    else
      die "无法在已有克隆中检出 $sha（仓库：$repo）
  诊断：git -C $dest rev-parse HEAD → $have
        git -C $dest fetch --depth 1 origin $sha 失败
  处置：删掉 $dest 重跑，或检查网络/镜像（GH_MIRRORS）。"
    fi
  else
    rm -rf "$dest"
    log "克隆 $repo（branch $branch）→ $dest"
    if ! GIT_DEPTH=full "$REPO_ROOT/.github/scripts/gh-retry.sh" git "$dest" "$repo" -b "$branch"; then
      die "克隆 $repo 失败（原生 + GH_MIRRORS 全部失败）
  诊断：仓库 $repo，分支 $branch
  处置：检查 GH_MIRRORS 或网络；不要改成分支名 pin。"
    fi
    if ! git -C "$dest" checkout --quiet --detach "$sha"; then
      if ! git -C "$dest" fetch --quiet --depth 1 origin "$sha"; then
        die "$repo 中检不出 $sha
  诊断：git -C $dest rev-parse HEAD → $(git -C "$dest" rev-parse HEAD 2>/dev/null || echo '<空>')
        git -C $dest fetch --depth 1 origin $sha 失败
  处置：该 SHA 可能不在 $branch 上（或已被 force-push 掉）；核对 pin 值。"
      fi
      git -C "$dest" checkout --quiet --detach "$sha"
    fi
  fi
  local got
  got=$(git -C "$dest" rev-parse HEAD)
  [ "$got" = "$sha" ] || die "检出校验失败：期望 $sha，实际 $got（$repo）"
  log "已 pin 到 $repo@$sha"
}

clone_at_sha "$KSU_DIR" "$KSU_REPO" "$KSU_BRANCH" "$PIN_SHA"

[ -f "$KSU_KERNEL/Kbuild" ] || die "上游目录结构不符：缺 $KSU_KERNEL/Kbuild
  诊断：$KSU_DIR 内容 → $(ls -A "$KSU_DIR" 2>/dev/null | tr '\n' ' ')
  期望：KernelSU 仓库根下有 kernel/Kbuild、kernel/Kconfig。"
[ -f "$KSU_KERNEL/Kconfig" ] || die "上游目录结构不符：缺 $KSU_KERNEL/Kconfig（$KSU_REPO@$PIN_SHA）"

# ---------------------------------------------------------------------------
# 2) 三步挂载（symlink / Makefile / Kconfig），每步幂等
# ---------------------------------------------------------------------------
REL_TARGET=$("$PY" - "$DRIVER_DIR" "$KSU_KERNEL" <<'PY'
import os, sys
print(os.path.relpath(os.path.abspath(sys.argv[2]), os.path.abspath(sys.argv[1])))
PY
)

if link_is_ok; then
  log "挂载点已正确（$LINK_KIND），跳过 symlink"
else
  case "$LINK_KIND" in
    absent) log "新建符号链接 $LINK_PATH → $REL_TARGET" ;;
    link)   log "符号链接指向 $(printf '%s' "$LINK_RESOLVED")，改为 → $REL_TARGET" ;;
    textlink) log "挂载点是 text-link（$LINK_NOTE），按 text-link 解析比对不符，重建为真链接" ;;
    *) die "挂载点 $LINK_PATH 状态无法判定：$LINK_NOTE
  诊断：本机可能 core.symlinks=false（git config --get core.symlinks）
  处置：删掉该路径后重跑，或交 Linux CI 执行。" ;;
  esac
  rm -f "$LINK_PATH"
  ln -sfn "$REL_TARGET" "$LINK_PATH"
fi

[ -d "$LINK_PATH" ] || die "符号链接未落成目录：$LINK_PATH
  诊断：uname -s = $(uname -s)；core.symlinks = $(git -C "$KERNEL_SRC" config --get core.symlinks 2>/dev/null || echo '<未设置>')
  这是非 Linux/关闭 symlinks 环境的典型症状，不要在脚本外改用 cp -a。"

if grep -q 'obj-\$(CONFIG_KSU) += kernelsu/' "$DRIVER_DIR/Makefile"; then
  log "$DRIVER_DIR/Makefile 已含 kernelsu 条目，跳过追加"
else
  printf 'obj-$(CONFIG_KSU) += kernelsu/\n' >> "$DRIVER_DIR/Makefile"
  log "已向 $DRIVER_DIR/Makefile 追加：obj-\$(CONFIG_KSU) += kernelsu/"
fi

if grep -q 'source "drivers/kernelsu/Kconfig"' "$DRIVER_DIR/Kconfig"; then
  log "$DRIVER_DIR/Kconfig 已含 kernelsu source，跳过插入"
else
  grep -q '^endmenu$' "$DRIVER_DIR/Kconfig" || die "$DRIVER_DIR/Kconfig 中没有 ^endmenu$ 锚点，无法安全插入 source 行
  诊断：grep -c '^endmenu$' $DRIVER_DIR/Kconfig → $(grep -c '^endmenu$' "$DRIVER_DIR/Kconfig" || true)
  处置：上游 drivers/Kconfig 结构变了，需要人工确认插入位置。"
  "$PY" - "$DRIVER_DIR/Kconfig" <<'PY'
import sys
p = sys.argv[1]
src = open(p, encoding="utf-8").read().splitlines(True)
out, done = [], False
for line in src:
    if not done and line.rstrip("\n") == "endmenu":
        out.append('source "drivers/kernelsu/Kconfig"\n')
        done = True
    out.append(line)
open(p, "w", encoding="utf-8").writelines(out)
PY
  log "已在 $DRIVER_DIR/Kconfig 的 endmenu 之前插入 source \"drivers/kernelsu/Kconfig\""
fi

# ---------------------------------------------------------------------------
# 3) defconfig 托管块（幂等：先删旧块再写新块）
# ---------------------------------------------------------------------------
variant_config_lines() {
  # 通用：KSU 必须内建（=y 不是 =m）；KALLSYMS_ALL/KPROBES/EXT4_FS 是**内核侧**
  # 运行前提，由内核 Kconfig 提供（不是上游 KSU 声明），本脚本只写入不校验其来源。
  printf '%s\n' \
    'CONFIG_KSU=y' \
    'CONFIG_KALLSYMS_ALL=y' \
    'CONFIG_KPROBES=y' \
    'CONFIG_EXT4_FS=y'
  case "$VARIANT" in
    sukisu)
      # 该分支 Kconfig 无 KSU_SUSFS 条目 ⇒ 不写（写不存在的符号会让旧defconfig 校验告警）
      :
      ;;
    bakasu)
      printf '%s\n' \
        'CONFIG_KSU_TRACEPOINT_HOOK=y' \
        '# CONFIG_KSU_MANUAL_HOOK is not set' \
        '# CONFIG_KSU_SUSFS is not set'
      ;;
    finasu)
      printf '%s\n' \
        'CONFIG_KSU_HOOK_TRACEPOINT=y' \
        '# CONFIG_KSU_HOOK_SUSFS_INLINE is not set' \
        '# CONFIG_KSU_SUSFS is not set'
      ;;
  esac
}

# A 组守卫：clone 之后才校验（上游 Kconfig 此刻才存在）。
# B 组守卫已在上面提前调用 —— 它只依赖内核树，不需要等 clone。
check_upstream_symbols "${SYMS_KSU[@]}"

BLOCK_TEXT=$(variant_config_lines)
"$PY" - "$DEFCONFIG" "$VARIANT" "$PIN_SHA" "$BLOCK_TEXT" <<'PY'
import sys

path, variant, sha, block = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4]
begin = "# >>> ksu-integrate:%s >>>" % variant
end = "# <<< ksu-integrate:%s <<<" % variant

with open(path, encoding="utf-8") as fh:
    lines = fh.read().splitlines(True)

kept, skip = [], False
for line in lines:
    stripped = line.rstrip("\n")
    if stripped.startswith("# >>> ksu-integrate:"):
        skip = True
        continue
    if stripped.startswith("# <<< ksu-integrate:"):
        skip = False
        continue
    if not skip:
        kept.append(line)

if kept and not kept[-1].endswith("\n"):
    kept[-1] += "\n"

# 幂等关键：托管块前面那一行空行不在标记区间内，若不清掉，每次重跑都会多一行空行。
# 只剥 EOF 处的空白行——块内的空行不在 kept 尾部（块是本次重新生成的）。
while kept and not kept[-1].strip():
    kept.pop()

out = list(kept)
out.append("\n" + begin + "\n")
out.append("# 由 scripts/ksu-integrate.sh 生成：variant=%s upstream=%s\n" % (variant, sha))
for line in block.strip("\n").splitlines():
    out.append(line + "\n")
out.append(end + "\n")

with open(path, "w", encoding="utf-8") as fh:
    fh.writelines(out)
print("defconfig 托管块已写入：%s" % path)
PY

log "已写入 defconfig 托管块（variant=$VARIANT）→ $DEFCONFIG"

# ---------------------------------------------------------------------------
# 4) 变体专属：FinaSU 管理器签名证书注入第二信任槽
# ---------------------------------------------------------------------------
resolve_finasu_cert() {
  # 三级来源：参数/环境 → 环境 → CI 动态取
  if [ -n "$CERT_SIZE" ] && [ -n "$CERT_HASH" ]; then
    log "证书来源：命令行/环境显式给定"
    CERT_ASSET=${CERT_ASSET:-explicit}
    return 0
  fi

  log "证书未给定，尝试从 FinaSU 最新 Release APK 动态提取"
  command -v curl >/dev/null 2>&1 || die "缺少 curl，无法动态提取 FinaSU 管理器证书"

  local tmpd json rc=0
  tmpd=$(mktemp -d)
  json=$tmpd/release.json
  local i
  for i in 1 2 3; do
    if curl -s --fail --max-time 30 \
        ${GITHUB_TOKEN:+-H "Authorization: Bearer $GITHUB_TOKEN"} \
        -o "$json" "https://api.github.com/repos/$KSU_REPO/releases/latest"; then
      break
    fi
    warn "获取 $KSU_REPO Release 信息失败，重试 ($i/3)"
    sleep 5
    rc=1
  done
  [ "$rc" = 0 ] || die "无法获取 $KSU_REPO 的 latest Release（3 次尝试均失败）"

  # 资产选择必须锁定到确定的文件命名规则，不接受「第一个 apk」这种模糊规则
  local asset
  if ! asset=$("$PY" - "$json" <<'PY'
import json, re, sys

with open(sys.argv[1], encoding="utf-8") as fh:
    data = json.load(fh)
pat = re.compile(r"^FinaSU_v[0-9][0-9A-Za-z.\-]*_[0-9]+-release\.apk$")
hits = [a for a in data.get("assets", []) if pat.match(a.get("name", ""))]
if len(hits) != 1:
    names = [a.get("name") for a in data.get("assets", [])]
    print("期望恰好 1 个匹配 FinaSU_v*_<n>-release.apk 的资产，实际 %d 个；全部资产：%s"
          % (len(hits), names), file=sys.stderr)
    sys.exit(1)
a = hits[0]
print("%s\t%s\t%s\t%s" % (a["name"], a["size"], a["id"], a["browser_download_url"]))
PY
  ); then
    die "FinaSU Release 资产选择失败（见上方 stderr）
  处置：上游可能改了 APK 命名规则；请人工确认后用 --cert-size/--cert-hash 显式传入。"
  fi

  local apk_name apk_size apk_id apk_url apk_path
  apk_name=$(printf '%s' "$asset" | cut -f1)
  apk_size=$(printf '%s' "$asset" | cut -f2)
  apk_id=$(printf '%s' "$asset" | cut -f3)
  apk_url=$(printf '%s' "$asset" | cut -f4)
  apk_path=$tmpd/manager.apk

  log "选定资产：$apk_name（$apk_size B，asset id $apk_id）"
  if ! GIT_DEPTH=1 "$REPO_ROOT/.github/scripts/gh-retry.sh" file "$apk_url" "$apk_path"; then
    die "下载 FinaSU 管理器 APK 失败：$apk_url"
  fi
  local got_size
  got_size=$(stat -c %s "$apk_path")
  [ "$got_size" = "$apk_size" ] || die "APK 字节数不符：期望 $apk_size，实际 $got_size（$apk_name）"

  local extractor=$REPO_ROOT/scripts/finasu_compat/extract_manager_cert.py
  [ -f "$extractor" ] || die "缺少证书提取器：$extractor"

  local info
  if ! info=$("$PY" "$extractor" "$apk_path" | head -n1); then
    die "从 APK 提取 DER 证书失败：$apk_name"
  fi
  CERT_SIZE=$(printf '%s' "$info" | awk '{print $1}')
  CERT_HASH=$(printf '%s' "$info" | awk '{print $2}')
  [ -n "$CERT_SIZE" ] && [ -n "$CERT_HASH" ] || die "证书提取结果为空（APK：$apk_name）"
  log "证书提取成功：APK=$apk_name bytes=$apk_size size=$CERT_SIZE sha256=$CERT_HASH"
  CERT_ASSET=$apk_name
  printf 'KSU_CERT_ASSET=%s bytes=%s id=%s size=%s sha256=%s\n' \
    "$apk_name" "$apk_size" "$apk_id" "$CERT_SIZE" "$CERT_HASH"
}

if [ "$VARIANT" = finasu ]; then
  resolve_finasu_cert

  case "$CERT_SIZE" in
    0x[0-9a-fA-F][0-9a-fA-F][0-9a-fA-F][0-9a-fA-F]|0x[0-9a-fA-F][0-9a-fA-F][0-9a-fA-F]) ;;
    *) die "--cert-size 必须是 0xNNNN 形式的十六进制字节数（含 0x 前缀、4~5 位），收到 '$CERT_SIZE'" ;;
  esac
  printf '%s' "$CERT_HASH" | grep -qE '^[0-9a-f]{64}$' || die "--cert-hash 必须是 64 位小写 hex，收到 '$CERT_HASH'"

  KBUILD=$KSU_KERNEL/Kbuild
  [ -f "$KBUILD" ] || die "缺 $KBUILD"

  "$PY" - "$KBUILD" "$CERT_SIZE" "$CERT_HASH" <<'PY'
import re, sys

path, size, digest = sys.argv[1], sys.argv[2], sys.argv[3]
anchor = re.compile(r"^ccflags-y \+= -DEXPECTED_HASH=")
begin = "# >>> ksu-integrate:finasu-cert >>>"
end = "# <<< ksu-integrate:finasu-cert <<<"

with open(path, encoding="utf-8") as fh:
    lines = fh.read().splitlines(True)

kept, skip = [], False
for line in lines:
    s = line.rstrip("\n")
    if s.startswith("# >>> ksu-integrate:finasu-cert"):
        skip = True
        continue
    if s.startswith("# <<< ksu-integrate:finasu-cert"):
        skip = False
        continue
    if not skip:
        kept.append(line)

idx = None
for i, line in enumerate(kept):
    if anchor.match(line):
        idx = i
        break

if idx is None:
    sys.stderr.write(
        "锚点未命中：找不到以 'ccflags-y += -DEXPECTED_HASH=' 开头的行\n"
        "  文件：%s\n"
        "  期望：FinaSU 上游 Kbuild 用该行把管理器签名哈希注入 ccflags\n"
        "  处置：上游 Kbuild 结构可能已变化，需人工确认注入位置后再重跑\n" % path)
    sys.exit(2)

block = [
    begin + "\n",
    "# injected by scripts/ksu-integrate.sh: trust the official FinaSU manager\n",
    "# via the second trusted signature slot (otherwise the manager shows 未安装)\n",
    "KSU_EXPECTED_SIZE2 := %s\n" % size,
    "KSU_EXPECTED_HASH2 := %s\n" % digest,
    "KSU_SECOND_SIGNATURE_RELEASE := 1\n",
    end + "\n",
]
kept[idx + 1:idx + 1] = block

with open(path, "w", encoding="utf-8") as fh:
    fh.writelines(kept)
print("已注入证书到 %s" % path)
PY

  grep -q '^KSU_EXPECTED_SIZE2 := ' "$KBUILD" \
    || die "证书注入后校验失败：缺 KSU_EXPECTED_SIZE2 行（$KBUILD）"
  grep -q '^KSU_EXPECTED_HASH2 := ' "$KBUILD" \
    || die "证书注入后校验失败：缺 KSU_EXPECTED_HASH2 行（$KBUILD）"
  grep -q '^KSU_SECOND_SIGNATURE_RELEASE := 1' "$KBUILD" \
    || die "证书注入后校验失败：缺 KSU_SECOND_SIGNATURE_RELEASE := 1（$KBUILD）"
  # 三行必须在同一次注入里同时存在，缺一即不可交付
  log "已注入 FinaSU 第二信任槽：size=$CERT_SIZE sha256=$CERT_HASH"
else
  log "本变体无证书注入（$VARIANT）"
fi

# ---------------------------------------------------------------------------
# 5) 收尾自检 + stamp
# ---------------------------------------------------------------------------
[ -e "$LINK_PATH" ] || die "挂载点丢失：$LINK_PATH"
[ -f "$LINK_PATH/Kbuild" ] || die "$LINK_PATH/Kbuild 不可达（符号链接可能指错）
  诊断：readlink -f $LINK_PATH → $(readlink -f "$LINK_PATH" 2>/dev/null || echo '<空>')
  期望：$(realpath -m -- "$KSU_KERNEL")"
grep -q 'obj-\$(CONFIG_KSU) += kernelsu/' "$DRIVER_DIR/Makefile" \
  || die "$DRIVER_DIR/Makefile 缺 kernelsu 条目"
grep -q 'source "drivers/kernelsu/Kconfig"' "$DRIVER_DIR/Kconfig" \
  || die "$DRIVER_DIR/Kconfig 缺 kernelsu source 行"
grep -q '^CONFIG_KSU=y$' "$DEFCONFIG" || die "$DEFCONFIG 缺 CONFIG_KSU=y"

RESOLVED_DIR=$(realpath -- "$KSU_KERNEL")

{
  printf 'variant=%s\n' "$VARIANT"
  printf 'repo=%s\n' "$KSU_REPO"
  printf 'commit=%s\n' "$PIN_SHA"
  printf 'dir=%s\n' "$RESOLVED_DIR"
  printf 'kernel_src=%s\n' "$KERNEL_SRC"
  printf 'defconfig=%s\n' "$DEFCONFIG"
  if [ "$VARIANT" = finasu ]; then
    printf 'cert_asset=%s\n' "${CERT_ASSET:-none}"
    printf 'cert_size=%s\ncert_sha256=%s\n' "$CERT_SIZE" "$CERT_HASH"
  fi
  printf 'date=%s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)"
} > "$STAMP"

log "集成完成：$VARIANT @ $PIN_SHA → $RESOLVED_DIR"

printf 'KSU_INTEGRATE variant=%s repo=%s commit=%s dir=%s%s\n' \
  "$VARIANT" "$KSU_REPO" "$PIN_SHA" "$RESOLVED_DIR" "$(cert_suffix)"
