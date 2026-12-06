#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
#
# package-kernel.sh — 把内核 Image 打成可刷写的 AnyKernel3 zip。
#
# 魅族 21（M2461）为 A-only 设备，boot.img = 头 + Image + ramdisk + dtb(可能内嵌)。
# 因此 Only-Image 替换是最小改动方案：保留原厂 ramdisk、dtb 与 cmdline，
# 由 AnyKernel3 的 magiskboot 负责解包/重打包（AVB 由 magiskboot 处理）。
#
# 用法：package-kernel.sh <Image> <out-dir> [zip-name]
#
# 环境变量：
#   AK3_REPO    默认 https://github.com/WildKernels/AnyKernel3
#   AK3_BRANCH  默认 master
#   AK3_LOCAL   （可选）本地已有的 AnyKernel3 目录，给出后不再联网克隆
#   GH_MIRRORS  镜像前缀（空格分隔），传给 .github/scripts/gh-retry.sh
set -euo pipefail

PROG=${0##*/}
SELF_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P)
REPO_ROOT=$(CDPATH= cd -- "$SELF_DIR/.." && pwd -P)

log() { printf '[%s] %s\n' "$PROG" "$*"; }
die() { printf '[%s][error] %s\n' "$PROG" "$*" >&2; exit 1; }

IMAGE=${1:?用法: $PROG <Image> <out-dir> [zip-name]}
OUTDIR=${2:?用法: $PROG <Image> <out-dir> [zip-name]}
ZIPNAME=${3:-meizu21-M2461-GKI-AnyKernel3.zip}

AK3_REPO=${AK3_REPO-https://github.com/WildKernels/AnyKernel3}
# 注意：该仓库没有 master 分支，默认分支是 gki-2.0（GKI 专用）。
AK3_BRANCH=${AK3_BRANCH-gki-2.0}
AK3_LOCAL=${AK3_LOCAL-}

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

{
  echo "repo=${GITHUB_REPOSITORY:-local}"
  echo "commit=${GITHUB_SHA:-local}"
  echo "run=${GITHUB_SERVER_URL:-https://github.com}/${GITHUB_REPOSITORY:-local}/actions/runs/${GITHUB_RUN_ID:-0}"
  echo "date=$(date -u +%Y-%m-%dT%H:%M:%SZ)"
  echo "image_sha256=$(sha256sum "$IMAGE" | cut -d' ' -f1)"
  echo "image_bytes=$(stat -c %s "$IMAGE")"
} > "$AK3/.build-info"

log "打包 $OUTDIR/$ZIPNAME"
( cd "$AK3" && zip -r9 -q "$OUTDIR/$ZIPNAME" . -x '*.git*' )
( cd "$OUTDIR" && sha256sum "$ZIPNAME" > "$ZIPNAME.sha256" )
log "完成：$OUTDIR/$ZIPNAME"
cat "$OUTDIR/$ZIPNAME.sha256"
