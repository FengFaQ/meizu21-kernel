#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
#
# cold-build.sh — MZ21 486 模块一键冷构建入口（升级版）
#
# 串联完整冷构建链（每一步都可单独跳过）：
#   1. 从 kernel/*.bundle 检出 Linux 6.1.25 核心源码；
#      若 --out 位于 exFAT/vfat，则自动创建并挂载私有 ext4 镜像承载构建。
#   2. 核心全编：m2461_defconfig -> Image + 337 个树内 .ko + Module.symvers。
#   3. 用锁定的 dtc 编译 dt/m2461-flyme12.6-v2.dts，校验 899323 B / sha256。
#   4. 调用 build-external-149.py：pass1 -> retry -> special3 -> addons3，
#      编齐 149 个外部模块（143 base + 3 special + 3 addons）。
#   5. 导出 6 个核心件 + 486（337+149）.ko 汇总清单、SHA256SUMS、摘要 JSON。
#
# 零个人路径：所有输入由参数显式给出，脚本内不含任何主机绝对路径。
# 不签名、不刷机、不访问设备。
#
# 退出码：0 成功；2 用法；3 缺少输入；4 文件系统/隔离；5 构建失败；6 校验失败。
set -euo pipefail

PROG=${0##*/}
SELF_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P)
log()  { printf '[cold-build] %s\n' "$*"; }
warn() { printf '[cold-build][warn] %s\n' "$*" >&2; }
die()  { local rc=$1; shift; printf '[cold-build][error] %s\n' "$*" >&2; exit "$rc"; }
need() { [ -n "${1:-}" ] || die 2 "缺少参数: $2"; }

usage() {
  sed -n '2,40p' "$0" | sed 's/^# \{0,1\}//'
}

# ---------------------------------------------------------------- defaults
REPO_ROOT=""
BUNDLE=""
KERNEL_SRC=""
KERNEL_COMMIT=""
TOOLCHAIN=""
OUT=""
DEFCONFIG="m2461_defconfig"
DTS=""
DTB_NAME="m2461-flyme12.6-v2.dtb"
EXTERNAL_ROOT=""
EXT_MANIFEST=""
EXT_BUILDER=""
JOBS=12
EXT4_IMAGE=""
IMAGE_SIZE="32G"
TMPDIR_ARG=""
DRY_RUN=0
SKIP_KERNEL=0
SKIP_EXTERNAL=0
REFRESH_KERNEL_SRC=0
CHECK_DTB=1
EXPECT_DTB_BYTES=899323
EXPECT_DTB_SHA=f5dd706d325275f5f4181f03229f103746ea4d02b97b5cd54e7e9daaf4a7b8d1

while [ $# -gt 0 ]; do
  case "$1" in
    --repo-root) REPO_ROOT=${2:-}; shift 2 ;;
    --bundle) BUNDLE=${2:-}; shift 2 ;;
    --kernel-src) KERNEL_SRC=${2:-}; shift 2 ;;
    --kernel-commit) KERNEL_COMMIT=${2:-}; shift 2 ;;
    --toolchain) TOOLCHAIN=${2:-}; shift 2 ;;
    --out) OUT=${2:-}; shift 2 ;;
    --defconfig) DEFCONFIG=${2:-}; shift 2 ;;
    --dts) DTS=${2:-}; shift 2 ;;
    --dtb) DTB_NAME=${2:-}; shift 2 ;;
    --external-root) EXTERNAL_ROOT=${2:-}; shift 2 ;;
    --ext-manifest) EXT_MANIFEST=${2:-}; shift 2 ;;
    --ext-builder) EXT_BUILDER=${2:-}; shift 2 ;;
    --jobs|-j) JOBS=${2:-}; shift 2 ;;
    --ext4-image) EXT4_IMAGE=${2:-}; shift 2 ;;
    --image-size) IMAGE_SIZE=${2:-}; shift 2 ;;
    --tmpdir) TMPDIR_ARG=${2:-}; shift 2 ;;
    --refresh-kernel-src) REFRESH_KERNEL_SRC=1; shift ;;
    --skip-kernel) SKIP_KERNEL=1; shift ;;
    --skip-external) SKIP_EXTERNAL=1; shift ;;
    --no-dtb-check) CHECK_DTB=0; shift ;;
    --dry-run) DRY_RUN=1; shift ;;
    -h|--help) usage; exit 0 ;;
    *) die 2 "未知参数: $1（使用 --help）" ;;
  esac
done

need "$TOOLCHAIN" "--toolchain"
need "$OUT" "--out"
case "$JOBS" in ''|*[!0-9]*) die 2 "--jobs 必须是正整数: $JOBS" ;; esac
[ "$JOBS" -ge 1 ] || die 2 "--jobs 必须 >= 1"

# 仓库根：显式给出，或从脚本位置推断（scripts/ 或 out/waveA-coldbuild/）
if [ -z "$REPO_ROOT" ]; then
  for cand in "$SELF_DIR/../.." "$SELF_DIR/.." "$SELF_DIR"; do
    if [ -d "$cand/kernel" ] && [ -d "$cand/external" ]; then REPO_ROOT=$cand; break; fi
  done
fi
[ -n "$REPO_ROOT" ] || die 3 "找不到仓库根（需含 kernel/ 与 external/），请用 --repo-root"
REPO_ROOT=$(cd "$REPO_ROOT" && pwd -P)

[ -d "$TOOLCHAIN" ] || die 3 "工具链目录不存在: $TOOLCHAIN"
TOOLCHAIN=$(cd "$TOOLCHAIN" && pwd -P)
[ -x "$TOOLCHAIN/bin/clang" ] || die 3 "工具链缺少 bin/clang: $TOOLCHAIN"
[ -x "$TOOLCHAIN/bin/ld.lld" ] || die 3 "工具链缺少 bin/ld.lld: $TOOLCHAIN"

EXTERNAL_ROOT=${EXTERNAL_ROOT:-$REPO_ROOT/external}
[ -d "$EXTERNAL_ROOT" ] || die 3 "外部模块根目录不存在: $EXTERNAL_ROOT"
EXTERNAL_ROOT=$(cd "$EXTERNAL_ROOT" && pwd -P)

if [ -z "$EXT_MANIFEST" ]; then
  for cand in "$REPO_ROOT/scripts/external-build-149.tsv" \
              "$SELF_DIR/external-build-149.tsv"; do
    [ -f "$cand" ] && { EXT_MANIFEST=$cand; break; }
  done
fi
[ -n "$EXT_MANIFEST" ] && [ -f "$EXT_MANIFEST" ] || die 3 "找不到 149 构建表（--ext-manifest）"
if [ -z "$EXT_BUILDER" ]; then
  for cand in "$REPO_ROOT/scripts/build-external-149.py" \
              "$SELF_DIR/build-external-149.py"; do
    [ -f "$cand" ] && { EXT_BUILDER=$cand; break; }
  done
fi
[ -n "$EXT_BUILDER" ] && [ -f "$EXT_BUILDER" ] || die 3 "找不到构建器（--ext-builder）"

if [ -z "$DTS" ]; then
  DTS=$REPO_ROOT/dt/m2461-flyme12.6-v2.dts
fi
[ "$SKIP_KERNEL" = 1 ] || [ -f "$DTS" ] || die 3 "设备树源不存在: $DTS"

if [ -z "$BUNDLE" ] && [ "$SKIP_KERNEL" = 0 ] && [ -z "$KERNEL_SRC" ]; then
  if [ -f "$REPO_ROOT/kernel/src/Makefile" ]; then
    KERNEL_SRC="$REPO_ROOT/kernel/src"
  else
    BUNDLE=$(find "$REPO_ROOT/kernel" -maxdepth 1 -type f -name '*.bundle' 2>/dev/null | sort | head -n 1)
    [ -n "$BUNDLE" ] || die 3 "kernel/ 下既没有 kernel/src/Makefile 也没有 .bundle，且未给 --kernel-src"
  fi
fi

mkdir -p "$OUT" || die 3 "无法创建输出目录: $OUT"
OUT=$(cd "$OUT" && pwd -P)
case "$OUT" in /|"$REPO_ROOT"|"$HOME") die 3 "拒绝不安全 --out: $OUT" ;; esac

# TMPDIR：显式传入；否则用 out 下的 tmp（再交给构建器判断是否需要 tmpfs）
if [ -n "$TMPDIR_ARG" ]; then
  mkdir -p "$TMPDIR_ARG"; TMPDIR_ARG=$(cd "$TMPDIR_ARG" && pwd -P)
else
  TMPDIR_ARG="$OUT/tmp"
fi
mkdir -p "$TMPDIR_ARG"
export TMPDIR="$TMPDIR_ARG"
export LC_ALL=C TZ=UTC
export ARCH=arm64 LLVM=1 LLVM_IAS=1
export PATH="$TOOLCHAIN/bin:$PATH"
unset MAKEFLAGS MFLAGS 2>/dev/null || true

# ---------------------------------------------------------------- 文件系统/隔离
FS_TYPE=$(stat -f -c %T -- "$OUT" 2>/dev/null || echo unknown)
FS_MAGIC=$(stat -f -c %t -- "$OUT" 2>/dev/null | tr 'A-F' 'a-f' || echo "")
# statfs magic: exfat=2011bab0, vfat/fat=4d44, ntfs=5346544e, fuseblk=65735546
case "$FS_MAGIC" in 2011bab0|4d44|5346544e|65735546) FS_BLOCKED=1 ;; *) FS_BLOCKED=0 ;; esac
log "仓库根:   $REPO_ROOT"
log "工具链:   $TOOLCHAIN"
log "输出:     $OUT (type=$FS_TYPE magic=${FS_MAGIC:-none})"
log "并行度:   -j$JOBS"
log "外部模块: $EXTERNAL_ROOT (表 $EXT_MANIFEST)"
log "TMPDIR:   $TMPDIR"

MNT=""
IMAGE_MODE=0
cleanup() {
  local rc=$?
  if [ -n "$MNT" ] && mountpoint -q "$MNT" 2>/dev/null; then
    umount "$MNT" 2>/dev/null || warn "无法卸载 $MNT"
  fi
  if [ -n "$MNT" ]; then rmdir "$MNT" 2>/dev/null || true; fi
  exit "$rc"
}
trap cleanup EXIT INT TERM

UNSUPPORTED=0
case "$FS_TYPE" in exfat|msdos|vfat) UNSUPPORTED=1 ;; esac
[ "$FS_BLOCKED" = 1 ] && UNSUPPORTED=1
if [ "$FS_TYPE" = "fuseblk" ] || [ "$UNSUPPORTED" = 1 ]; then
  # Probe actual POSIX case-sensitivity & symlink support (distinguishes fuse2fs ext4 from exFAT/NTFS)
  if [ "$DRY_RUN" = 0 ] && mkdir -p "$OUT" 2>/dev/null; then
    _probe="$OUT/.fs-probe.$$"
    rm -rf "$_probe" && mkdir -p "$_probe"
    if ln -s target "$_probe/sym" 2>/dev/null && touch "$_probe/Aa" "$_probe/aa" 2>/dev/null \
       && [ "$(ls -1 "$_probe" | wc -l)" -eq 3 ]; then
      UNSUPPORTED=0
    fi
    rm -rf "$_probe"
  fi
fi
if [ "$UNSUPPORTED" = 1 ]; then
  IMAGE_MODE=1
  [ -n "$EXT4_IMAGE" ] || EXT4_IMAGE="$OUT/cold-build.ext4"
  if [ "$DRY_RUN" = 1 ]; then
    log "DRY-RUN: 目标为 $FS_TYPE，将创建并挂载私有 ext4: $EXT4_IMAGE ($IMAGE_SIZE)"
    WORK_ROOT="$OUT/.image-work"
  else
    [ "$(id -u)" -eq 0 ] || die 4 "私有 ext4 镜像需要 root：请用 sudo，或改用 ext4/xfs/btrfs 输出目录"
    command -v mkfs.ext4 >/dev/null 2>&1 || die 4 "缺少 mkfs.ext4（e2fsprogs）"
    if [ ! -f "$EXT4_IMAGE" ]; then
      log "创建 ext4 镜像: $EXT4_IMAGE ($IMAGE_SIZE)"
      truncate -s "$IMAGE_SIZE" "$EXT4_IMAGE" || die 4 "truncate 失败"
      mkfs.ext4 -F -q "$EXT4_IMAGE" || die 4 "mkfs.ext4 失败"
    fi
    MNT=$(mktemp -d "$TMPDIR/cold-build-mnt.XXXXXX") || die 4 "无法创建挂载点"
    mount -o loop "$EXT4_IMAGE" "$MNT" || die 4 "loop 挂载失败: $EXT4_IMAGE"
    WORK_ROOT="$MNT/build"
    mkdir -p "$WORK_ROOT"
    log "隔离构建目录: $WORK_ROOT (镜像 $EXT4_IMAGE)"
  fi
else
  WORK_ROOT="$OUT/.work"
  [ "$DRY_RUN" = 1 ] || mkdir -p "$WORK_ROOT"
fi

CORE_DIR="$OUT/core"
ART_DIR="$OUT/external-artifacts"
[ "$DRY_RUN" = 1 ] || mkdir -p "$CORE_DIR" "$ART_DIR" "$WORK_ROOT"

# ---------------------------------------------------------------- 1. 核心源码
if [ "$SKIP_KERNEL" = 1 ]; then
  KSRC=${KERNEL_SRC:-}
  [ -n "$KSRC" ] || die 3 "--skip-kernel 需要 --kernel-src"
else
  if [ -n "$KERNEL_SRC" ]; then
    KSRC=$KERNEL_SRC
    [ -d "$KSRC" ] || die 3 "内核源码目录不存在: $KSRC"
    [ -f "$KSRC/Makefile" ] || die 3 "不是内核源码树: $KSRC"
    KSRC=$(cd "$KSRC" && pwd -P)
    log "复用内核源码: $KSRC"
  else
    BUNDLE=$(cd "$(dirname "$BUNDLE")" && pwd -P)/$(basename "$BUNDLE")
    KSRC="$WORK_ROOT/kernel-src"
    log "从 bundle 检出核心: $BUNDLE -> $KSRC"
    if [ "$DRY_RUN" = 1 ]; then
      log "DRY-RUN: git clone --quiet $BUNDLE $KSRC ${KERNEL_COMMIT:+&& git -C $KSRC checkout $KERNEL_COMMIT}"
    else
      if [ "$REFRESH_KERNEL_SRC" = 1 ] && [ -d "$KSRC" ]; then rm -rf "$KSRC"; fi
      if [ ! -d "$KSRC/.git" ]; then
        git clone --quiet "$BUNDLE" "$KSRC" || die 5 "git clone bundle 失败"
      fi
      if [ -n "$KERNEL_COMMIT" ]; then
        git -C "$KSRC" cat-file -e "$KERNEL_COMMIT^{commit}" 2>/dev/null \
          || die 3 "bundle 中不存在提交: $KERNEL_COMMIT"
        git -C "$KSRC" checkout --quiet "$KERNEL_COMMIT" || die 5 "checkout 失败"
      fi
    fi
  fi
fi

KOUT="$WORK_ROOT/kernel-out"
MAKE=(make -C "$KSRC" O="$KOUT" ARCH=arm64 LLVM=1 LLVM_IAS=1 -j"$JOBS")

# ---------------------------------------------------------------- 2. 核心全编
if [ "$SKIP_KERNEL" = 1 ]; then
  log "跳过核心构建（--skip-kernel）"
else
  log "core: defconfig=$DEFCONFIG -> Image + modules"
  if [ "$DRY_RUN" = 1 ]; then
    log "DRY-RUN: ${MAKE[*]} $DEFCONFIG"
    log "DRY-RUN: ${MAKE[*]} Image modules"
  else
    "${MAKE[@]}" "$DEFCONFIG" >"$OUT/kernel-build.log" 2>&1 \
      || { warn "defconfig 失败，见 $OUT/kernel-build.log"; exit 5; }
    "${MAKE[@]}" Image modules >>"$OUT/kernel-build.log" 2>&1 \
      || { warn "核心构建失败，见 $OUT/kernel-build.log"; tail -20 "$OUT/kernel-build.log" >&2; exit 5; }
    for f in vmlinux arch/arm64/boot/Image System.map Module.symvers .config; do
      [ -f "$KOUT/$f" ] || die 6 "核心产物缺失: $KOUT/$f"
    done
    log "核心构建完成"
  fi
fi

# ---------------------------------------------------------------- 3. DTB
DTC=""
[ -x "$KOUT/scripts/dtc/dtc" ] && DTC="$KOUT/scripts/dtc/dtc"
[ -n "$DTC" ] || { [ -x "$TOOLCHAIN/bin/dtc" ] && DTC="$TOOLCHAIN/bin/dtc"; }
[ -n "$DTC" ] || DTC=$(command -v dtc 2>/dev/null || true)
DTB_OUT="$WORK_ROOT/$DTB_NAME"
if [ "$DRY_RUN" = 1 ]; then
  log "DRY-RUN: ${DTC:-dtc} -I dts -O dtb -o $DTB_OUT $DTS"
else
  [ -n "$DTC" ] || die 3 "找不到 dtc（工具链 bin/ 或 PATH）"
  "$DTC" -I dts -O dtb -o "$DTB_OUT" "$DTS" || die 5 "DTB 编译失败"
  if [ "$CHECK_DTB" = 1 ]; then
    b=$(stat -c %s "$DTB_OUT")
    s=$(sha256sum "$DTB_OUT" | cut -d' ' -f1)
    [ "$b" = "$EXPECT_DTB_BYTES" ] || die 6 "DTB 字节数 $b != $EXPECT_DTB_BYTES"
    [ "$s" = "$EXPECT_DTB_SHA" ] || die 6 "DTB sha256 $s != $EXPECT_DTB_SHA"
    log "DTB=OK bytes=$b sha=${s:0:16}..."
  fi
fi

# ---------------------------------------------------------------- 4. 外部 149
EXT_OUT="$WORK_ROOT/ext"
if [ "$SKIP_EXTERNAL" = 1 ]; then
  log "跳过外部 149 模块（--skip-external）"
else
  EXT_ARGS=(--ext-root "$EXTERNAL_ROOT" --ext-work "$WORK_ROOT/ext-work"
            --kernel-src "$KSRC" --kernel-out "$KOUT"
            --manifest "$EXT_MANIFEST" --out "$EXT_OUT"
            --toolchain-bin "$TOOLCHAIN/bin" --jobs "$JOBS" --tmpdir "$TMPDIR")
  [ "$DRY_RUN" = 1 ] && EXT_ARGS+=(--dry-run)
  log "external 149: pass1 -> retry -> special3 -> addons3"
  python3 -I -B "$EXT_BUILDER" "${EXT_ARGS[@]}" \
    || { warn "外部 149 模块构建失败，见 $EXT_OUT/BUILD-RESULTS-149.tsv"; exit 5; }
fi

# ---------------------------------------------------------------- 5. 清单导出
export OUT CORE_DIR ART_DIR WORK_ROOT KOUT EXT_OUT DTB_OUT DTB_NAME REPO_ROOT
export DRY_RUN SKIP_KERNEL SKIP_EXTERNAL

copy_core() {
  local rel=$1 dst=$2
  [ -f "$rel" ] || return 0
  if [ "$DRY_RUN" = 1 ]; then log "DRY-RUN: cp -f $rel $dst"; else cp -f "$rel" "$dst"; fi
}

if [ "$DRY_RUN" = 0 ]; then
  copy_core "$KOUT/vmlinux" "$CORE_DIR/vmlinux"
  copy_core "$KOUT/arch/arm64/boot/Image" "$CORE_DIR/Image"
  copy_core "$KOUT/System.map" "$CORE_DIR/System.map"
  copy_core "$KOUT/Module.symvers" "$CORE_DIR/Module.symvers"
  copy_core "$KOUT/.config" "$CORE_DIR/config"
  copy_core "$DTB_OUT" "$CORE_DIR/$DTB_NAME"
  if [ -d "$EXT_OUT/artifacts" ]; then
    find "$EXT_OUT/artifacts" -maxdepth 1 -type f -name '*.ko' \
      -exec cp -f {} "$ART_DIR/" \; 2>/dev/null || true
  fi
fi

python3 -I -B - "$OUT" "$KOUT" "$EXT_OUT" "$CORE_DIR" "$ART_DIR" "$WORK_ROOT" \
  "$DTB_OUT" "$DTB_NAME" "$DRY_RUN" "$SKIP_KERNEL" "$SKIP_EXTERNAL" <<'PY'
import hashlib, json, os, sys

(out, kout, ext_out, core_dir, art_dir, work_root, dtb, dtb_name,
 dry, skip_k, skip_e) = sys.argv[1:12]
dry = dry == "1"
skip_k = skip_k == "1"
skip_e = skip_e == "1"


def sha(p):
    h = hashlib.sha256()
    with open(p, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


def rows_of(path):
    if not os.path.isfile(path):
        return []
    with open(path, encoding="utf-8", newline="") as f:
        rd = [ln.rstrip("\n").split("\t") for ln in f if ln.strip()]
    return rd


CORE = [
    ("vmlinux", os.path.join(core_dir, "vmlinux")),
    ("arch/arm64/boot/Image", os.path.join(core_dir, "Image")),
    ("System.map", os.path.join(core_dir, "System.map")),
    ("Module.symvers", os.path.join(core_dir, "Module.symvers")),
    (".config", os.path.join(core_dir, "config")),
    (dtb_name, os.path.join(core_dir, dtb_name)),
]

core_rows = []
for name, p in CORE:
    if dry:
        core_rows.append((name, "", "", "DRYRUN"))
    elif os.path.isfile(p):
        core_rows.append((name, p, sha(p), str(os.path.getsize(p))))
    else:
        core_rows.append((name, "", "", "MISSING"))

with open(os.path.join(out, "core-6.tsv"), "w", encoding="utf-8", newline="") as f:
    f.write("artifact\tpath\tsha256\tbytes\n")
    for r in core_rows:
        if len(r) == 4:
            f.write("%s\t%s\t%s\t%s\n" % r)
        else:
            f.write("%s\t%s\t%s\t%s\n" % (r[0], r[1], r[2], r[3]))

# 337 in-tree + 149 external
intree = []
if not dry and not skip_k and os.path.isdir(kout):
    for dp, _dn, fn in os.walk(kout):
        if dp.startswith(ext_out):
            continue
        for n in fn:
            if n.endswith(".ko"):
                intree.append(os.path.join(dp, n))
intree.sort()

ext = []
results = os.path.join(ext_out, "BUILD-RESULTS-149.tsv")
for r in rows_of(results)[1:]:
    if len(r) >= 10 and r[3] == "PASS":
        ext.append((r[1], r[8], r[9], r[10] if len(r) > 10 else ""))

manifest_rows = []
for scope, items in (("intree", intree), ("external", ext)):
    if scope == "external":
        for name, path, sh, by in items:
            if dry:
                manifest_rows.append((scope, name, path, "", ""))
            else:
                manifest_rows.append((scope, name, path, sh, by))
    else:
        for p in items:
            manifest_rows.append((scope, os.path.basename(p)[:-3], p, sha(p),
                                  str(os.path.getsize(p))))

with open(os.path.join(out, "486-modules.tsv"), "w", encoding="utf-8", newline="") as f:
    f.write("scope\tmodule\tko_path\tsha256\tbytes\n")
    for r in manifest_rows:
        f.write("%s\t%s\t%s\t%s\t%s\n" % r)

n_intree = sum(1 for r in manifest_rows if r[0] == "intree")
n_ext = sum(1 for r in manifest_rows if r[0] == "external")
summary = {
    "schema": "mz21-cold-build/2",
    "core_artifacts": {name: {"path": p, "sha256": s, "bytes": b}
                       for name, p, s, b in core_rows},
    "modules": {"intree": n_intree, "external": n_ext,
                "total": n_intree + n_ext},
    "dry_run": dry,
    "skipped_kernel": skip_k,
    "skipped_external": skip_e,
    "external_results": os.path.join(ext_out, "BUILD-RESULTS-149.tsv"),
    "external_manifest": os.path.join(os.path.dirname(results), "..", "external-build-149.tsv"),
}
with open(os.path.join(out, "build-summary.json"), "w", encoding="utf-8") as f:
    json.dump(summary, f, ensure_ascii=False, indent=2, sort_keys=True)
    f.write("\n")

with open(os.path.join(out, "SHA256SUMS"), "w", encoding="utf-8") as f:
    for name, p, s, b in core_rows:
        if s and p:
            f.write("%s  core/%s\n" % (s, os.path.basename(p)))
    for scope, name, path, s, b in manifest_rows:
        if s and path and not dry:
            f.write("%s  %s\n" % (s, path))

print("COLD_BUILD_INVENTORY core=%d intree=%d external=%d total=%d dry_run=%s"
      % (len(core_rows), n_intree, n_ext, n_intree + n_ext, dry))
if not dry and not skip_k and not skip_e:
    if n_intree != 337 or n_ext != 149 or n_intree + n_ext != 486:
        print("COLD_BUILD_COUNT_MISMATCH expected 337/149/486", file=sys.stderr)
        sys.exit(6)
PY

log "核心件: $CORE_DIR (6 项)"
log "486 清单: $OUT/486-modules.tsv"
log "摘要:     $OUT/build-summary.json"
log "完成"
exit 0
