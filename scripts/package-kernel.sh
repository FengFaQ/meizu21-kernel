#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
#
# package-kernel.sh — 把内核 Image 打成可刷写的 AnyKernel3 zip。
#
# 魅族 21（M2461）为 A/B 槽位设备，且 boot 分区**只承载内核 Image**：
# ramdisk 在 init_boot，dtb 在 vendor_boot（Flyme 12.6/12.7 的 boot.img 均为
# header v4 + RAMDISK_SZ=0，实测见 MEIZU21/out/reports/10-12.7真机可刷性论证.md）。
# 因此 Only-Image 替换是最小改动方案：保留原厂 boot 容器与 cmdline，
# 由 AnyKernel3 的 magiskboot 负责解包/重打包。
# 注意 AVB：magiskboot 只搬运原厂 vbmeta 字节，不重签；换内核后 boot 的 hash
# descriptor 摘要必然失配。详见 MEIZU21/out/reports/10-12.7真机可刷性论证.md §B。
#
# 用法：package-kernel.sh <Image> <out-dir> [zip-name]
#
# 环境变量：
#   VARIANT     stock|sukisu|bakasu|finasu（默认 stock）；决定 .build-info 与 zip 名
#   KSU_REPO    本变体集成的上游仓库（stock 时留空 → 写 none）
#   KSU_COMMIT  本变体集成的上游 40 位 SHA（stock 时留空 → 写 none）
#   KSU_CERT_ASSET   finasu 专用：证书出身的 APK 资产名（或 explicit）
#   KSU_CERT_SIZE2   finasu 专用：第二信任槽证书的 DER 字节数（0xNNNN）
#   AK3_REPO    默认 https://github.com/WildKernels/AnyKernel3
#   AK3_BRANCH  默认 gki-2.0（该仓库没有 master 分支，默认分支就是 gki-2.0）
#   AK3_LOCAL   （可选）本地已有的 AnyKernel3 目录，给出后不再联网克隆
#   GH_MIRRORS  镜像前缀（空格分隔），传给 .github/scripts/gh-retry.sh
set -euo pipefail

PROG=${0##*/}
SELF_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P)
REPO_ROOT=$(CDPATH= cd -- "$SELF_DIR/.." && pwd -P)

log() { printf '[%s] %s\n' "$PROG" "$*"; }
die() { printf '[%s][error] %s\n' "$PROG" "$*" >&2; exit 1; }

# python 解释器：CI(ubuntu) 上有 python3；Git-Bash/MSYS 下裸 python3 可能落到
# Microsoft Store 的应用别名（exit 9009），因此按可用性探测，可用 PYTHON 覆盖。
PY=${PYTHON-}
if [ -z "$PY" ]; then
  for cand in python3 python; do
    if command -v "$cand" >/dev/null 2>&1 && "$cand" -c '' >/dev/null 2>&1; then
      PY=$cand; break
    fi
  done
  [ -n "$PY" ] || die "找不到可用的 python 解释器（可用 PYTHON=/path/to/python 指定）"
fi

IMAGE=${1:?用法: $PROG <Image> <out-dir> [zip-name]}
OUTDIR=${2:?用法: $PROG <Image> <out-dir> [zip-name]}
ZIPNAME=${3:-meizu21-M2461-GKI-AnyKernel3.zip}

AK3_REPO=${AK3_REPO-https://github.com/WildKernels/AnyKernel3}
# 注意：该仓库没有 master 分支，默认分支是 gki-2.0（GKI 专用）。
AK3_BRANCH=${AK3_BRANCH-gki-2.0}
AK3_LOCAL=${AK3_LOCAL-}

# 变体：全小写，只接受四个取值。它同时出现在 artifact 名、内层 zip 名和
# .build-info 的 variant= 行，三处必须逐字一致（t19 会做交叉校验，不一致即 FAIL）。
VARIANT=$(printf '%s' "${VARIANT-stock}" | tr '[:upper:]' '[:lower:]')
case "$VARIANT" in
  stock|sukisu|bakasu|finasu) ;;
  *) die "非法的 VARIANT '$VARIANT'；只接受 stock|sukisu|bakasu|finasu" ;;
esac
KSU_REPO=${KSU_REPO-}
KSU_COMMIT=${KSU_COMMIT-}
# 证书出身（只有 finasu 有）：这两个值由 build-kernel.yml 从 ksu-integrate.sh 的
# 自述行回填。为什么必须进 .build-info：只记 sha256 的话，几周后没人能回答
# 「这份包信任的是哪个 APK」。asset id 只进日志 —— 它是一次 API 查询的内部编号，
# 不是资产的稳定身份（同一个文件重新上传会换 id），进包只会误导。
KSU_CERT_ASSET=${KSU_CERT_ASSET-}
KSU_CERT_SIZE2=${KSU_CERT_SIZE2-}
if [ "$VARIANT" = stock ]; then
  KSU_REPO=none
  KSU_COMMIT=none
  KSU_CERT_ASSET=none
  KSU_CERT_SIZE2=none
else
  [ -n "$KSU_REPO" ] || die "VARIANT=$VARIANT 时必须提供 KSU_REPO（或由 ksu-integrate.sh 输出回填）"
  [ -n "$KSU_COMMIT" ] || die "VARIANT=$VARIANT 时必须提供 KSU_COMMIT（40 位 SHA）"
  printf '%s' "$KSU_COMMIT" | grep -qE '^[0-9a-f]{40}$' \
    || die "KSU_COMMIT 必须是 40 位小写 hex，收到 '$KSU_COMMIT'"
  if [ "$VARIANT" = finasu ]; then
    # finasu 必须记下证书出身，否则出了「管理器显示未安装」只能靠翻 CI 日志。
    [ -n "$KSU_CERT_ASSET" ] || die "VARIANT=finasu 时必须提供 KSU_CERT_ASSET（证书出身 APK 名，或 explicit）"
    printf '%s' "$KSU_CERT_SIZE2" | grep -qE '^0x[0-9a-fA-F]{3,4}$' \
      || die "VARIANT=finasu 时 KSU_CERT_SIZE2 必须是 0xNNNN 形式的十六进制（收到 '$KSU_CERT_SIZE2'）"
  else
    # 非 finasu 的变体没有证书维度：若外面传进来了，说明回填链把 finasu 的值
    # 串到了别的变体，宁可停下也不要写进包。
    [ -z "$KSU_CERT_ASSET" ] && [ -z "$KSU_CERT_SIZE2" ] \
      || die "VARIANT=$VARIANT 不应有证书出身（收到 KSU_CERT_ASSET='$KSU_CERT_ASSET' KSU_CERT_SIZE2='$KSU_CERT_SIZE2'）"
    KSU_CERT_ASSET=none
    KSU_CERT_SIZE2=none
  fi
fi

[ -f "$IMAGE" ] || die "找不到内核镜像: $IMAGE"
command -v zip >/dev/null 2>&1 || die "缺少 zip（apt install zip）"
mkdir -p "$OUTDIR"
OUTDIR=$(CDPATH= cd -- "$OUTDIR" && pwd -P)

TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
AK3="$TMP/ak3"

if [ -n "$AK3_LOCAL" ]; then
  log "复用本地 AnyKernel3: $AK3_LOCAL"
  cp -a "$AK3_LOCAL" "$AK3"
else
  log "克隆 AnyKernel3 ($AK3_BRANCH)"
  if ! "$REPO_ROOT/.github/scripts/gh-retry.sh" git "$AK3" \
        "${AK3_REPO#https://github.com/}" -b "$AK3_BRANCH"; then
    die "AnyKernel3 克隆失败"
  fi
fi
rm -rf "$AK3/.git" "$AK3/.github"
rm -f "$AK3"/Image* "$AK3"/*.zip 2>/dev/null || true

# ---- anykernel.sh -----------------------------------------------------------
# 设备检查：魅族 21 在不同系统版本上 ro.product.device / ro.product.name
# 可能报告 m2461、meizu21 或机型代号 P7N，全部放行。
# 注意 properties() 的整段是**单引号字符串**，里面不能写 `#` 注释行（会被当成属性文本），
# 所以 anykernel.sh 各属性的理由写在这里：
#
#   do.check_boot_version=0  ← 显式声明「不做 Image/设备版本校验」。
#     ak3-core.sh:1008 do_check_boot_version() 的判据是
#     `[ "$(file_getprop anykernel.sh do.check_boot_version)" != 1 ]`。
#     此前 anykernel.sh 里根本没有这个字段 ⇒ 取空串 ≠ 1 ⇒ 恰好走 SKIPPED。
#     **那是「偶然成立」，不是「设计成立」**：谁把它补成 =1（"校验一下更稳妥"），
#     就会立刻踩雷 —— extract_kernel_version() 的正则是
#     `Linux version [0-9]+\.[0-9]+\.[0-9]+-android[0-9]+`（ak3-core.sh:965/972），
#     **对我们自编的 Image 零命中**（缺 -android14-11 后缀，见 MD/09 R4、本报告 §C.3），
#     只有原厂 Image 命中 6.1.25-android14。启用后会在 :1023
#     abort "Unable to read version from Image"，**四个变体全部刷不进去**，
#     且报错文案指向「读不到版本」，完全指不到真正原因（我们关了 android 后缀）。
#     写成 =0 之后：意图可见、字段存在（不依赖缺失）、行为不变（仍 SKIPPED）。
cat > "$AK3/anykernel.sh" <<'AKEOF'
# AnyKernel3 Ramdisk Mod Script — Meizu 21 (M2461 / SM8650 / GKI 6.1.25)
# SPDX-License-Identifier: GPL-2.0-only
#
# 只替换 boot 分区中的内核 Image，保留原厂 ramdisk / dtb / cmdline。

properties() { '
kernel.string=meizu21-kernel (M2461 GKI 6.1.25)
do.devicecheck=1
do.modules=0
do.systemless=1
do.cleanup=1
do.cleanuponabort=0
do.check_boot_version=0
device.name1=m2461
device.name2=meizu21
device.name3=P7N
device.name4=meizu_21
device.name5=
supported.versions=
supported.patchlevels=
supported.vendorpatchlevels=
'; }

# 魅族 21 为 A/B 槽位设备（docs/VERIFICATION-486-SUMMARY.md 实测刷入 boot_a）。
# boot 分区带 slot 后缀（boot_a/boot_b），无无后缀的 boot 分区。
# 因此 BLOCK=boot + IS_SLOT_DEVICE=1：由核心脚本从 ro.boot.slot_suffix
# 探测当前槽位并自动补 _a/_b，避免 A-only 下找无后缀 boot 而找不到。
# 魅族 21 的 boot 分区**只承载内核 Image**：ramdisk 在 init_boot，dtb 在
# vendor_boot（Flyme 12.6/12.7 的 boot.img 均为 header v4 + RAMDISK_SZ=0）。
# 旧注释曾误写「含 ramdisk + dtb，非 init_boot 分离」，已被 12.7 实测证伪。
BLOCK=boot
IS_SLOT_DEVICE=1
RAMDISK_COMPRESSION=auto
PATCH_VBMETA_FLAG=auto

. tools/ak3-core.sh

# A/B 设备：真机实测 boot_a = header v4 + 33892864 字节 raw Image，
# RAMDISK_SZ=0（ramdisk 在 init_boot/vendor_boot，boot 只装内核）。
# 因此不做 ramdisk 检查，直接 split_boot + flash_boot 替换内核并按
# 原布局（无 ramdisk）写回 boot_a。
split_boot
flash_boot
AKEOF

cp -f "$IMAGE" "$AK3/Image"

# kernel.string 里带上变体名，刷机时在 TWRP/AnyKernel3 日志里能直接看出刷的是哪一版。
# 用 python 定点替换而不是改 heredoc 引号（heredoc 必须保持 'AKEOF' 不展开，
# 否则 $(...) 之类会被提前求值）。
"$PY" - "$AK3/anykernel.sh" "$VARIANT" <<'PY'
import sys
path, variant = sys.argv[1], sys.argv[2]
old = "kernel.string=meizu21-kernel (M2461 GKI 6.1.25)"
new = "kernel.string=meizu21-kernel (M2461 GKI 6.1.25) [%s]" % variant
text = open(path, encoding="utf-8").read()
if old not in text:
    sys.stderr.write("anykernel.sh 里找不到 kernel.string 锚点：%s\n" % old)
    sys.exit(1)
open(path, "w", encoding="utf-8").write(text.replace(old, new, 1))
PY

{
  echo "repo=${GITHUB_REPOSITORY:-local}"
  echo "commit=${GITHUB_SHA:-local}"
  echo "run=${GITHUB_SERVER_URL:-https://github.com}/${GITHUB_REPOSITORY:-local}/actions/runs/${GITHUB_RUN_ID:-0}"
  echo "date=$(date -u +%Y-%m-%dT%H:%M:%SZ)"
  echo "variant=${VARIANT}"
  echo "ksu_repo=${KSU_REPO}"
  echo "ksu_commit=${KSU_COMMIT}"
  # finasu 的证书出身。其它变体恒为 none（上面已经强制过）。
  echo "ksu_cert_asset=${KSU_CERT_ASSET}"
  echo "ksu_cert_size2=${KSU_CERT_SIZE2}"
  echo "image_sha256=$(sha256sum "$IMAGE" | cut -d' ' -f1)"
  echo "image_bytes=$(stat -c %s "$IMAGE")"
} > "$AK3/.build-info"

log "打包 $OUTDIR/$ZIPNAME"
( cd "$AK3" && zip -r9 -q "$OUTDIR/$ZIPNAME" . -x '*.git*' )
( cd "$OUTDIR" && sha256sum "$ZIPNAME" > "$ZIPNAME.sha256" )
log "完成：$OUTDIR/$ZIPNAME"
cat "$OUTDIR/$ZIPNAME.sha256"
