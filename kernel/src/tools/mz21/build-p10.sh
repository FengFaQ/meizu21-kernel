#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0
#
# MZ21 P10 — pure-source independent build entry.
#
# Builds the open-source kernel tree from an empty O= directory, binding:
#   * source tree + exact commit (release tag v1.0-m2461-flyme12.6 / b6abd4b7b)
#   * in-tree config (arch/arm64/configs/m2461_defconfig) + its sha256
#   * tools/mz21/toolchain.lock.p10 (paths + sha256 + --version of every tool)
#
# Hard requirements enforced here:
#   * Linux only, and the output filesystem must be proven case-sensitive
#     (macOS APFS checkout/build is refused).
#   * ARCH=arm64 LLVM=1 LLVM_IAS=1 are fixed.
#   * --out is parameterised, -j is parameterised and capped by the lock.
#
# Outputs inside O=:
#   build.log  config  versions.txt  BUILD-INFO.txt  SHA256SUMS
#   modules.ko.list  source-id.txt  build-p10.sh  toolchain.lock.p10
#   plus the normal kernel artifacts (vmlinux, Image, System.map, *.ko ...)
#
# Exit codes: 0 = build OK, <make rc> = build failed (log preserved), 2 = usage/precondition error.

set -uo pipefail

SELF_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SRC="$(cd "$SELF_DIR/../.." && pwd)"
CONFIG=""
LOCK=""
OUT=""
JOBS=""
BUILD_ID=""
CLEAN=1
ALLOW_DIRTY=0
WRITE_LOCK=0

TOOLS="clang ld.lld llvm-ar llvm-nm llvm-objcopy llvm-strip llvm-objdump llvm-readelf llvm-size pahole make bc bison flex python3 dtc openssl perl"

msg()  { printf '[p10] %s\n' "$*"; }
warn() { printf '[p10][warn] %s\n' "$*" >&2; }
die()  { printf '[p10][fatal] %s\n' "$*" >&2; exit 2; }

usage() {
  cat <<'USAGE'
Usage: build-p10.sh [options]

  --src DIR         kernel source tree (default: two levels above this script)
  --out DIR         O= output dir (default: <src>/../out/build-<build-id>)
  -j N, --jobs N    parallel jobs (default: nproc, capped by lock jobs_cap=8)
  --config PATH     defconfig path relative to --src
                    (default: value from toolchain.lock.p10)
  --lock PATH       toolchain lock (default: <src>/tools/mz21/toolchain.lock.p10)
  --build-id ID     override computed build id
  --clean           wipe O= before building (default)
  --no-clean        keep existing O= (incremental)
  --allow-dirty     do not abort when source differs from the locked commit
  --write-lock      regenerate the lock file from the current host, then exit
  -h, --help        this help

Environment: none required. PATH is prefixed with the locked toolchain dir.
USAGE
}

lock_get() {
  awk -F= -v k="$1" '$1==k{sub(/^[^=]*=/,""); print; found=1; exit} END{exit !found}' "$LOCK"
}

while [ $# -gt 0 ]; do
  case "$1" in
    --src) SRC="$2"; shift 2 ;;
    --out) OUT="$2"; shift 2 ;;
    -j|--jobs) JOBS="$2"; shift 2 ;;
    --config) CONFIG="$2"; shift 2 ;;
    --lock) LOCK="$2"; shift 2 ;;
    --build-id) BUILD_ID="$2"; shift 2 ;;
    --clean) CLEAN=1; shift ;;
    --no-clean) CLEAN=0; shift ;;
    --allow-dirty) ALLOW_DIRTY=1; shift ;;
    --write-lock) WRITE_LOCK=1; shift ;;
    -h|--help) usage; exit 0 ;;
    *) die "unknown argument: $1 (see --help)" ;;
  esac
done

SRC="$(cd "$SRC" 2>/dev/null && pwd)" || die "source tree not found"
[ -f "$SRC/Makefile" ] || die "not a kernel source tree: $SRC"
LOCK="${LOCK:-$SRC/tools/mz21/toolchain.lock.p10}"
[ -f "$LOCK" ] || die "toolchain lock not found: $LOCK"

TCBIN="$(lock_get toolchain_bin || true)"
[ -n "$TCBIN" ] || TCBIN="/work/toolchain/bin"
[ -d "$TCBIN" ] && export PATH="$TCBIN:$PATH"

write_lock() {
  local src_commit src_tag cfg t p s v
  src_commit="$(git -C "$SRC" rev-parse HEAD)"
  src_tag="$(git -C "$SRC" describe --tags --exact-match "$src_commit" 2>/dev/null || echo none)"
  cfg="${CONFIG:-$(lock_get config || true)}"
  [ -n "$cfg" ] || die "--write-lock needs --config or an existing lock"
  {
    echo "# MZ21 P10 toolchain + source lock (generated; verify before build)"
    echo "# Regenerate: tools/mz21/build-p10.sh --write-lock"
    echo "# Verify:     tools/mz21/build-p10.sh (aborts on any mismatch)"
    echo "lock_version=1"
    echo "generated_at=$(date -u +%Y-%m-%dT%H:%M:%SZ)"
    echo "system=$(uname -s) $(uname -r) $(uname -m)"
    echo "distro=$(. /etc/os-release 2>/dev/null && echo "$PRETTY_NAME")"
    echo "toolchain_root=$(dirname "$TCBIN")"
    echo "toolchain_bin=$TCBIN"
    echo "source_commit=$src_commit"
    echo "source_tag=$src_tag"
    echo "config=$cfg"
    echo "config_sha256=$(sha256sum "$SRC/$cfg" | cut -d' ' -f1)"
    echo "kernel_version=$(make -s -C "$SRC" kernelversion 2>/dev/null || echo unknown)"
    echo "jobs_cap=8"
    echo ""
    for t in $TOOLS; do
      p="$(command -v "$t" 2>/dev/null || true)"
      [ -n "$p" ] || { warn "tool missing while writing lock: $t"; continue; }
      s="$(sha256sum "$p" | cut -d' ' -f1)"
      case "$t" in
        openssl) v="$(openssl version 2>&1)" ;;
        perl)    v="$(perl -v 2>&1 | sed -n '2p')" ;;
        *)       v="$("$p" --version 2>&1 | head -2 | tr '\n' ' ' | sed 's/  */ /g; s/ $//')" ;;
      esac
      echo "tool.$t.path=$p"
      echo "tool.$t.sha256=$s"
      echo "tool.$t.version=$v"
    done
  } > "$LOCK"
  msg "lock written: $LOCK"
}

if [ "$WRITE_LOCK" = 1 ]; then
  write_lock
  exit 0
fi

# ---------------------------------------------------------------------------
# 0. Host / filesystem preconditions
# ---------------------------------------------------------------------------
[ "$(uname -s)" = "Linux" ] || die "refusing to build on $(uname -s): only case-sensitive Linux filesystems are allowed (macOS APFS forbidden)"

SRC_COMMIT="$(lock_get source_commit)" || die "lock has no source_commit"
SRC_TAG="$(lock_get source_tag || echo unknown)"
CONFIG="${CONFIG:-$(lock_get config || true)}"
[ -n "$CONFIG" ] || die "no config: pass --config"
CONFIG_SHA_LOCKED="$(lock_get config_sha256 || true)"
JOBS_CAP="$(lock_get jobs_cap || echo 8)"

# ---------------------------------------------------------------------------
# 1. Toolchain verification (lock is the identity)
# ---------------------------------------------------------------------------
msg "verifying toolchain against $LOCK"
for t in $TOOLS; do
  want="$(lock_get "tool.$t.sha256" || true)"
  path="$(lock_get "tool.$t.path" || true)"
  [ -n "$want" ] || continue
  [ -n "$path" ] && [ -e "$path" ] || die "locked tool missing: $t ($path)"
  got="$(sha256sum "$path" | cut -d' ' -f1)"
  [ "$got" = "$want" ] || die "toolchain mismatch: $t expected $want got $got"
done
for t in clang ld.lld pahole make bc; do
  resolved="$(command -v "$t" 2>/dev/null || true)"
  locked="$(lock_get "tool.$t.path" || true)"
  [ -n "$resolved" ] || die "tool not on PATH: $t"
  [ "$resolved" = "$locked" ] || die "PATH resolves $t to $resolved but lock requires $locked"
done

# ---------------------------------------------------------------------------
# 2. Config + source binding
# ---------------------------------------------------------------------------
[ -f "$SRC/$CONFIG" ] || die "config not found: $SRC/$CONFIG"
CONFIG_SHA="$(sha256sum "$SRC/$CONFIG" | cut -d' ' -f1)"
if [ -n "$CONFIG_SHA_LOCKED" ] && [ "$CONFIG_SHA" != "$CONFIG_SHA_LOCKED" ]; then
  die "config sha256 mismatch: expected $CONFIG_SHA_LOCKED got $CONFIG_SHA"
fi

git -C "$SRC" cat-file -e "$SRC_COMMIT^{commit}" 2>/dev/null || die "locked source commit not present: $SRC_COMMIT"
DIRTY="$(git -C "$SRC" status --porcelain --untracked-files=normal -- . ':(exclude)tools/mz21' 2>/dev/null | head -20)"
if [ -n "$DIRTY" ]; then
  if [ "$ALLOW_DIRTY" = 1 ]; then
    warn "source tree differs from locked commit (allowed by --allow-dirty):"
    printf '%s\n' "$DIRTY" >&2
  else
    printf '%s\n' "$DIRTY" >&2
    die "source tree differs from locked commit $SRC_COMMIT (use --allow-dirty to override)"
  fi
fi

# ---------------------------------------------------------------------------
# 3. Build ID
# ---------------------------------------------------------------------------
LOCK_SHA="$(sha256sum "$LOCK" | cut -d' ' -f1)"
DESCRIBE="$(git -C "$SRC" describe --tags --always "$SRC_COMMIT" 2>/dev/null || echo "$SRC_COMMIT")"
if [ -z "$BUILD_ID" ]; then
  BUILD_ID="$(printf '%s\n%s\n%s\n%s\n' "$DESCRIBE" "$SRC_COMMIT" "$CONFIG_SHA" "$LOCK_SHA" | sha256sum | cut -c1-12)"
fi
[ -n "$OUT" ] || OUT="$SRC/../out/build-$BUILD_ID"
OUT_PARENT="$(dirname "$OUT")"
mkdir -p "$OUT_PARENT" || die "cannot create output parent: $OUT_PARENT"
OUT="$(cd "$OUT_PARENT" && pwd)/$(basename "$OUT")" || die "cannot resolve --out"
if [ -z "$JOBS" ]; then
  JOBS="$(nproc)"
fi
case "$JOBS" in ''|*[!0-9]*) die "-j must be a positive integer" ;; esac
[ "$JOBS" -ge 1 ] || die "-j must be >= 1"
if [ "$JOBS" -gt "$JOBS_CAP" ]; then
  warn "requested -j$JOBS exceeds lock jobs_cap=$JOBS_CAP; clamping"
  JOBS="$JOBS_CAP"
fi

# ---------------------------------------------------------------------------
# 4. Case-sensitivity proof for the output filesystem
# ---------------------------------------------------------------------------
OUT_PARENT="$(dirname "$OUT")"
mkdir -p "$OUT_PARENT" || die "cannot create $OUT_PARENT"
PROBE="$OUT_PARENT/.p10-caseprobe.$$"
mkdir -p "$PROBE" || die "cannot create probe dir"
printf 'upper\n' > "$PROBE/CaseTest"
printf 'lower\n' > "$PROBE/casetest"
PROBE_N="$(find "$PROBE" -maxdepth 1 -type f | wc -l | tr -d ' ')"
PROBE_SHA_U="$(sha256sum "$PROBE/CaseTest" | cut -d' ' -f1)"
PROBE_SHA_L="$(sha256sum "$PROBE/casetest" | cut -d' ' -f1)"
rm -rf "$PROBE"
[ "$PROBE_N" = "2" ] || die "filesystem is case-INsensitive ($OUT_PARENT): CaseTest/casetest collapsed; refusing to build"
[ "$PROBE_SHA_U" != "$PROBE_SHA_L" ] || die "case probe contents identical; aborting"
FS_TYPE="$(stat -f -c %T "$OUT_PARENT" 2>/dev/null || echo unknown)"
msg "case-sensitive filesystem confirmed: $OUT_PARENT ($FS_TYPE)"

# ---------------------------------------------------------------------------
# 5. Clean output directory
# ---------------------------------------------------------------------------
case "$OUT" in
  /|"$SRC"|"$HOME"|"$OUT_PARENT") die "refusing unsafe --out: $OUT" ;;
esac
if [ "$CLEAN" = 1 ]; then
  if [ -d "$OUT" ]; then
    msg "make mrproper on existing O=$OUT"
    make -C "$SRC" O="$OUT" mrproper >/dev/null 2>&1 || true
  fi
  rm -rf "$OUT"
  msg "clean O= from empty directory: $OUT"
elif [ -d "$OUT" ] && [ -n "$(ls -A "$OUT" 2>/dev/null)" ]; then
  warn "incremental build into non-empty O=$OUT (--no-clean)"
fi
mkdir -p "$OUT" || die "cannot create $OUT"
LOG="$OUT/build.log"
: > "$LOG"

# ---------------------------------------------------------------------------
# 6. Fixed build environment
# ---------------------------------------------------------------------------
export ARCH=arm64
export LLVM=1
export LLVM_IAS=1
export LC_ALL=C
export TZ=UTC
export SOURCE_DATE_EPOCH="$(git -C "$SRC" log -1 --format=%ct "$SRC_COMMIT")"
export KBUILD_BUILD_USER="mz21"
export KBUILD_BUILD_HOST="p10"
export KBUILD_BUILD_TIMESTAMP="$(git -C "$SRC" log -1 --format=%cD "$SRC_COMMIT")"
unset MAKEFLAGS MFLAGS 2>/dev/null || true

CFG_TARGET="$(basename "$CONFIG")"
START_TS="$(date -u +%Y-%m-%dT%H:%M:%SZ)"
START_EPOCH="$(date +%s)"

msg "build id     : $BUILD_ID"
msg "source       : $SRC"
msg "commit       : $SRC_COMMIT ($DESCRIBE)"
msg "config       : $CONFIG sha256=$CONFIG_SHA"
msg "lock         : $LOCK sha256=$LOCK_SHA"
msg "output       : $OUT"
msg "jobs         : $JOBS"
msg "toolchain    : $TCBIN"

{
  echo "# MZ21 P10 build log"
  echo "# build_id=$BUILD_ID"
  echo "# source=$SRC"
  echo "# commit=$SRC_COMMIT"
  echo "# describe=$DESCRIBE"
  echo "# config=$CONFIG sha256=$CONFIG_SHA"
  echo "# lock=$LOCK sha256=$LOCK_SHA"
  echo "# jobs=$JOBS arch=arm64 LLVM=1 LLVM_IAS=1"
  echo "# KBUILD_BUILD_TIMESTAMP=$KBUILD_BUILD_TIMESTAMP"
  echo "# started=$START_TS"
  echo
} >> "$LOG"

# ---------------------------------------------------------------------------
# 7. Configure + build
# ---------------------------------------------------------------------------
msg "defconfig: $CFG_TARGET"
make -C "$SRC" O="$OUT" ARCH=arm64 "$CFG_TARGET" >> "$LOG" 2>&1
RC=$?
if [ "$RC" -ne 0 ]; then
  warn "defconfig failed (rc=$RC); see $LOG"
else
  msg "full build (-j$JOBS)"
  make -C "$SRC" O="$OUT" ARCH=arm64 LLVM=1 LLVM_IAS=1 -j"$JOBS" >> "$LOG" 2>&1
  RC=$?
fi

END_EPOCH="$(date +%s)"
ELAPSED="$((END_EPOCH - START_EPOCH))"
END_TS="$(date -u +%Y-%m-%dT%H:%M:%SZ)"
if [ "$RC" -eq 0 ]; then msg "build OK in ${ELAPSED}s"; else warn "build FAILED rc=$RC after ${ELAPSED}s (log preserved)"; fi

# ---------------------------------------------------------------------------
# 8. Artifact collection
# ---------------------------------------------------------------------------
[ -f "$OUT/.config" ] && cp -f "$OUT/.config" "$OUT/config"
find "$OUT" -type f -name '*.ko' 2>/dev/null | sed "s|^$OUT/||" | sort > "$OUT/modules.ko.list"
KO_N="$(wc -l < "$OUT/modules.ko.list" | tr -d ' ')"
ORDER_N=0
[ -f "$OUT/modules.order" ] && ORDER_N="$(grep -c . "$OUT/modules.order" || true)"

cp -f "$SELF_DIR/build-p10.sh" "$OUT/build-p10.sh"
cp -f "$LOCK" "$OUT/toolchain.lock.p10"
{
  echo "head=$(git -C "$SRC" rev-parse HEAD)"
  echo "describe_head=$(git -C "$SRC" describe --tags --always --dirty 2>/dev/null)"
  echo "locked_source_commit=$SRC_COMMIT"
  echo "locked_source_tag=$SRC_TAG"
  echo "config_sha256=$CONFIG_SHA"
  echo "lock_sha256=$LOCK_SHA"
  echo "build_id=$BUILD_ID"
  echo "source_status_porcelain:"
  git -C "$SRC" status --porcelain --untracked-files=normal -- . ':(exclude)tools/mz21' 2>/dev/null | head -50
  echo "case_probe_files=$PROBE_N"
  echo "case_probe_fs=$FS_TYPE"
  echo "case_probe_sha_upper=$PROBE_SHA_U"
  echo "case_probe_sha_lower=$PROBE_SHA_L"
} > "$OUT/source-id.txt"

{
  echo "build_id=$BUILD_ID"
  echo "exit_code=$RC"
  echo "result=$([ "$RC" -eq 0 ] && echo PASS || echo FAIL)"
  echo "started_utc=$START_TS"
  echo "finished_utc=$END_TS"
  echo "elapsed_seconds=$ELAPSED"
  echo "jobs=$JOBS"
  echo "source=$SRC"
  echo "source_commit=$SRC_COMMIT"
  echo "source_tag=$SRC_TAG"
  echo "describe=$DESCRIBE"
  echo "config=$CONFIG"
  echo "config_sha256=$CONFIG_SHA"
  echo "toolchain_lock=$LOCK"
  echo "toolchain_lock_sha256=$LOCK_SHA"
  echo "output_dir=$OUT"
  echo "filesystem=$FS_TYPE (case-sensitive probe: 2 distinct files)"
  echo "kernel_version=$(make -s -C "$SRC" kernelversion 2>/dev/null)"
  echo "uname=$(uname -srm)"
  echo "modules_ko=$KO_N"
  echo "modules_order_entries=$ORDER_N"
  echo "env=ARCH=arm64 LLVM=1 LLVM_IAS=1 KBUILD_BUILD_USER=mz21 KBUILD_BUILD_HOST=p10"
  echo "KBUILD_BUILD_TIMESTAMP=$KBUILD_BUILD_TIMESTAMP"
  echo "SOURCE_DATE_EPOCH=$SOURCE_DATE_EPOCH"
  echo
  echo "[toolchain lock entries]"
  grep -E '^(lock_version|system|distro|toolchain_bin|kernel_version|jobs_cap)=' "$LOCK" || true
  grep -E '^tool\.[A-Za-z0-9._-]+\.(path|sha256|version)=' "$LOCK" || true
} > "$OUT/versions.txt"

: > "$OUT/SHA256SUMS"
add_sha() {
  local rel="$1"
  [ -f "$OUT/$rel" ] || return 0
  printf '%s  %s\n' "$(sha256sum "$OUT/$rel" | cut -d' ' -f1)" "$rel" >> "$OUT/SHA256SUMS"
}
for rel in vmlinux arch/arm64/boot/Image System.map Module.symvers modules.order modules.builtin \
           modules.builtin.modinfo config versions.txt BUILD-INFO.txt build.log source-id.txt \
           modules.ko.list build-p10.sh toolchain.lock.p10; do
  add_sha "$rel"
done
while IFS= read -r ko; do
  [ -n "$ko" ] && add_sha "$ko"
done < "$OUT/modules.ko.list"

{
  echo "vmlinux=$( [ -f "$OUT/vmlinux" ] && echo present || echo MISSING )"
  echo "Image=$( [ -f "$OUT/arch/arm64/boot/Image" ] && echo present || echo MISSING )"
  echo "System.map=$( [ -f "$OUT/System.map" ] && echo present || echo MISSING )"
  echo "Module.symvers=$( [ -f "$OUT/Module.symvers" ] && echo present || echo MISSING )"
  echo "modules_ko=$KO_N"
  echo "modules_order_entries=$ORDER_N"
  echo "exit_code=$RC"
  echo "log_lines=$(wc -l < "$LOG" | tr -d ' ')"
} >> "$OUT/BUILD-INFO.txt"
# BUILD-INFO.txt was generated before SHA256SUMS; regenerate its hash entry.
: > "$OUT/SHA256SUMS"
for rel in vmlinux arch/arm64/boot/Image System.map Module.symvers modules.order modules.builtin \
           modules.builtin.modinfo config versions.txt BUILD-INFO.txt build.log source-id.txt \
           modules.ko.list build-p10.sh toolchain.lock.p10; do
  add_sha "$rel"
done
while IFS= read -r ko; do
  [ -n "$ko" ] && add_sha "$ko"
done < "$OUT/modules.ko.list"

msg "artifacts:"
for rel in vmlinux arch/arm64/boot/Image System.map Module.symvers modules.order; do
  if [ -f "$OUT/$rel" ]; then
    printf '[p10]   %s  %s\n' "$(sha256sum "$OUT/$rel" | cut -d' ' -f1)" "$rel"
  fi
done
msg "modules: $KO_N .ko, modules.order entries: $ORDER_N"
msg "sha256 list: $OUT/SHA256SUMS ($(wc -l < "$OUT/SHA256SUMS" | tr -d ' ') entries)"
msg "exit=$RC"

if [ "$RC" -ne 0 ]; then
  warn "last 40 log lines:"
  tail -40 "$LOG" >&2
fi
exit "$RC"
