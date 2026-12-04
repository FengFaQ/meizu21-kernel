#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0
#
# MZ21 P10 — case-sensitivity evidence tool.
#
# 1) Proves the working filesystem keeps CaseTest and casetest as two distinct
#    files with different inodes/contents.
# 2) Finds every group of paths in the source commit that differ only by case
#    (expected: 13 groups / 26 files) and verifies, for each file, that the
#    bytes on disk equal the bytes in the git blob (sha256).
#
# Exit 0 only if the probe proves case sensitivity, there are exactly 13
# groups / 26 files, and all 26 disk files match their HEAD blobs.

set -uo pipefail

SELF_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SRC="$(cd "$SELF_DIR/../.." && pwd)"
COMMIT="HEAD"
PROBE_DIR=""
OUT=""

msg() { printf '[case] %s\n' "$*"; }
die() { printf '[case][fatal] %s\n' "$*" >&2; exit 2; }

while [ $# -gt 0 ]; do
  case "$1" in
    --src) SRC="$2"; shift 2 ;;
    --commit) COMMIT="$2"; shift 2 ;;
    --probe-dir) PROBE_DIR="$2"; shift 2 ;;
    --out) OUT="$2"; shift 2 ;;
    -h|--help) sed -n '2,16p' "$0"; exit 0 ;;
    *) die "unknown argument: $1" ;;
  esac
done

SRC="$(cd "$SRC" && pwd)" || die "bad --src"
[ -z "$PROBE_DIR" ] && PROBE_DIR="$(dirname "$SRC")/case-sensitivity"
[ -z "$OUT" ] && OUT="$PROBE_DIR/case-sensitivity-evidence.txt"

emit() { printf '%s\n' "$*"; }
if [ -n "$OUT" ]; then
  exec > >(tee "$OUT") 2>&1
fi

mkdir -p "$PROBE_DIR" || die "cannot create $PROBE_DIR"
printf 'case-sensitive-probe-upper\n' > "$PROBE_DIR/CaseTest"
printf 'case-sensitive-probe-lower\n' > "$PROBE_DIR/casetest"

FAIL=0

emit "# MZ21 P10 case-sensitivity evidence"
emit "# generated_at=$(date -u +%Y-%m-%dT%H:%M:%SZ)"
emit "# src=$SRC"
emit "# commit=$(git -C "$SRC" rev-parse "$COMMIT")"
emit "#"
emit "[probe]"
emit "probe_dir=$PROBE_DIR"
emit "fs_type=$(stat -f -c %T "$PROBE_DIR" 2>/dev/null || echo unknown)"
# 只统计两个探测名；证据文件本身也写在 PROBE_DIR，不能计入。
# 大小写不敏感文件系统上 casetest 与 CaseTest 指向同一 inode/内容，下面的
# sha256 不等 + inode 不同两道检查会失败。
PROBE_COUNT=0
for f in CaseTest casetest; do
  [ -f "$PROBE_DIR/$f" ] && PROBE_COUNT=$((PROBE_COUNT + 1))
done
emit "distinct_file_count=$PROBE_COUNT (expected 2)"
[ "$PROBE_COUNT" = "2" ] || FAIL=1
if [ -f "$PROBE_DIR/CaseTest" ] && [ -f "$PROBE_DIR/casetest" ]; then
  [ "$(stat -c %i "$PROBE_DIR/CaseTest")" != "$(stat -c %i "$PROBE_DIR/casetest")" ] || FAIL=1
fi
for f in CaseTest casetest; do
  if [ -f "$PROBE_DIR/$f" ]; then
    emit "$f inode=$(stat -c %i "$PROBE_DIR/$f") size=$(stat -c %s "$PROBE_DIR/$f") sha256=$(sha256sum "$PROBE_DIR/$f" | cut -d' ' -f1) content=$(cat "$PROBE_DIR/$f")"
  else
    emit "$f MISSING"
    FAIL=1
  fi
done
SHA_U="$(sha256sum "$PROBE_DIR/CaseTest" 2>/dev/null | cut -d' ' -f1)"
SHA_L="$(sha256sum "$PROBE_DIR/casetest" 2>/dev/null | cut -d' ' -f1)"
[ -n "$SHA_U" ] && [ -n "$SHA_L" ] && [ "$SHA_U" != "$SHA_L" ] || FAIL=1
emit "probe_result=$([ "$FAIL" -eq 0 ] && echo PASS || echo FAIL)"
emit ""

emit "[collision-groups]"
mapfile -t CGROUPS < <(git -C "$SRC" ls-tree -r --name-only "$COMMIT" | tr 'A-Z' 'a-z' | sort | uniq -d)
emit "group_count=${#CGROUPS[@]} (expected 13)"
[ "${#CGROUPS[@]}" -eq 13 ] || FAIL=1
emit ""
printf 'group\tpath\tdisk_sha256\tblob_sha256\tresult\n'
TOTAL=0
GI=0
for g in "${CGROUPS[@]}"; do
  GI=$((GI + 1))
  mapfile -t PATHS < <(git -C "$SRC" ls-tree -r --name-only "$COMMIT" | awk -v g="$g" 'tolower($0)==g')
  if [ "${#PATHS[@]}" -ne 2 ]; then
    emit "GROUP-ANOMALY: $g has ${#PATHS[@]} paths"
    FAIL=1
  fi
  for p in "${PATHS[@]}"; do
    TOTAL=$((TOTAL + 1))
    BLOB_SHA="$(git -C "$SRC" cat-file blob "$COMMIT:$p" | sha256sum | cut -d' ' -f1)"
    if [ -f "$SRC/$p" ]; then
      DISK_SHA="$(sha256sum "$SRC/$p" | cut -d' ' -f1)"
    else
      DISK_SHA="MISSING"
    fi
    if [ "$DISK_SHA" = "$BLOB_SHA" ]; then RESULT="MATCH"; else RESULT="MISMATCH"; FAIL=1; fi
    printf '%d\t%s\t%s\t%s\t%s\n' "$GI" "$p" "$DISK_SHA" "$BLOB_SHA" "$RESULT"
  done
done
emit ""
emit "total_collision_files=$TOTAL (expected 26)"
[ "$TOTAL" -eq 26 ] || FAIL=1
emit "filesystem_case_sensitive=$([ "$PROBE_COUNT" = 2 ] && echo YES || echo NO)"
emit "all_26_blobs_match_disk=$([ "$FAIL" -eq 0 ] && echo YES || echo NO)"
emit "OVERALL=$([ "$FAIL" -eq 0 ] && echo PASS || echo FAIL)"
exit "$FAIL"
