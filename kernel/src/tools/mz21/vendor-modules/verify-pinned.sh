#!/bin/sh
# verify-pinned.sh — 只读核对 O= 构建目录与 PINNED.tsv 是否一致（不触发构建）
#
# 用法: tools/mz21/vendor-modules/verify-pinned.sh <O= 构建目录>
#
# 检查（仅 kind=in-tree 行）：
#   1. expected_artifact 存在于 O= 且在 modules.ko.list 中
#   2. SHA256SUMS 中该产物的 sha256 与实际文件一致
#   3. config_fragment 在 O=/.config 中为 m/y
# 退出码: 0 = 全部一致；1 = 有差异；2 = 用法/前置条件错误。
set -u

HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
LIST="$HERE/PINNED.tsv"
O=${1:-}
[ -n "$O" ] || { echo "usage: $0 <O= build dir>" >&2; exit 2; }
[ -d "$O" ] || { echo "not a directory: $O" >&2; exit 2; }
[ -f "$LIST" ] || { echo "PINNED.tsv not found: $LIST" >&2; exit 2; }

n=0
fail=0
TAB=$(printf '\t')
while IFS="$TAB" read -r module kind repo commit build_dir artifact cfg cfgstate sstat lic nec; do
    [ "$module" = "module" ] && continue
    [ "$kind" = "in-tree" ] || continue
    n=$((n + 1))
    if [ ! -f "$O/$artifact" ]; then
        echo "MISSING-ARTIFACT  $module  $artifact"
        fail=$((fail + 1))
        continue
    fi
    if [ -f "$O/modules.ko.list" ] && ! grep -qxF "$artifact" "$O/modules.ko.list"; then
        echo "NOT-IN-KO-LIST    $module  $artifact"
        fail=$((fail + 1))
    fi
    if [ -f "$O/SHA256SUMS" ]; then
        want=$(awk -v p="$artifact" '$2 == p { print $1; exit }' "$O/SHA256SUMS")
        got=$(sha256sum "$O/$artifact" | cut -d' ' -f1)
        if [ -z "$want" ]; then
            echo "NO-SHA-ENTRY      $module  $artifact"
            fail=$((fail + 1))
        elif [ "$want" != "$got" ]; then
            echo "SHA-MISMATCH      $module  $artifact"
            fail=$((fail + 1))
        fi
    fi
    case "$cfgstate" in
        yes)
            if [ -f "$O/.config" ] && ! grep -qE "^$cfg=(m|y)$" "$O/.config"; then
                echo "CONFIG-NOT-ENABLED $module  $cfg"
                fail=$((fail + 1))
            fi
            ;;
        check:*)
            echo "CONFIG-CHECK       $module  $cfg（组合/副开关，需人工确认）"
            ;;
    esac
done < "$LIST"

echo "checked_in_tree=$n failures=$fail"
[ "$fail" -eq 0 ]
