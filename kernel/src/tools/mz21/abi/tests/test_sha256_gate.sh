#!/bin/sh
# test_sha256_gate.sh — release 资产 SHA256SUMS 校验的负例测试。
#
# 目的：证明 run_all.sh 的摘要校验不会被管道/日志掩蔽：
#   - 被校验文件被篡改 → 必须非零退出
#   - SHA256SUMS 摘要行被篡改 → 必须非零退出
#   - SHA256SUMS 被删除 → 必须非零退出
#   - 未篡改的副本 → 必须 0（正控制）
#
# 用法：sh test_sha256_gate.sh
# 可覆盖：REL（默认 /work/p10/inputs/release-assets）
#         TEST_ROOT（默认 /work/p10/out/abi-tests）
# 退出码：0 = 全部符合预期；1 = 有反例未被拒绝 / 正控制失败。
set -u

HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ABI=$(CDPATH= cd -- "$HERE/.." && pwd)
RUN_ALL="$ABI/run_all.sh"
REL=${REL:-/work/p10/inputs/release-assets}
TEST_ROOT=${TEST_ROOT:-/work/p10/out/abi-tests}

[ -f "$RUN_ALL" ] || { echo "找不到 $RUN_ALL" >&2; exit 1; }
[ -f "$REL/SHA256SUMS" ] || { echo "找不到 $REL/SHA256SUMS" >&2; exit 1; }
mkdir -p "$TEST_ROOT"
T=$(mktemp -d "$TEST_ROOT/sha256.XXXXXX") || exit 1
FAILED=0

mkcopy() {
    _dst=$1
    cp -a "$REL" "$_dst" || { echo "复制 release 资产失败" >&2; exit 1; }
}

run_case() {
    # $1=name $2=release_dir $3=expect(zero|nonzero)
    _name=$1; _dir=$2; _expect=$3
    _out="$T/out-$_name"
    _log="$T/$_name.stderr"
    OUT="$_out" sh "$RUN_ALL" --verify-assets --release-dir "$_dir" \
        >"$_out.stdout" 2> "$T/$_name.stderr"
    _rc=$?
    _verdict=FAIL
    if [ "$_expect" = zero ] && [ "$_rc" -eq 0 ]; then _verdict=PASS; fi
    if [ "$_expect" = nonzero ] && [ "$_rc" -ne 0 ]; then _verdict=PASS; fi
    [ "$_verdict" = PASS ] || FAILED=$((FAILED + 1))
    echo "CASE $_name expect=$_expect rc=$_rc $_verdict"
    echo "  stderr: $(tr '\n' ' ' < "$_log" | cut -c1-300)"
    echo "  logdir: $_out"
    printf 'case=%s expect=%s rc=%d verdict=%s\n' "$_name" "$_expect" "$_rc" "$_verdict" \
        >> "$T/SUMMARY.txt"
}

echo "== SHA256SUMS 门禁负例测试 =="
echo "REL=$REL"
echo "workdir=$T"
echo

# 0) 正控制：未篡改副本必须通过。
mkcopy "$T/rel-pristine"
run_case pristine "$T/rel-pristine" zero

# 1) 篡改被校验文件（追加 1 字节）。
mkcopy "$T/rel-tamper-file"
printf 'x' >> "$T/rel-tamper-file/RELEASE-NOTES.md"
run_case tamper_file "$T/rel-tamper-file" nonzero

# 2) 篡改 SHA256SUMS 的摘要行（首行首字符）。
mkcopy "$T/rel-tamper-sums"
sed -i '1s/^./0/' "$T/rel-tamper-sums/SHA256SUMS"
run_case tamper_digest "$T/rel-tamper-sums" nonzero

# 3) 删除 SHA256SUMS。
mkcopy "$T/rel-no-sums"
rm -f "$T/rel-no-sums/SHA256SUMS"
run_case missing_sums "$T/rel-no-sums" nonzero

echo
if [ "$FAILED" -ne 0 ]; then
    echo "RESULT: FAIL（$FAILED 个用例不符合预期）"
    echo "evidence: $T"
    exit 1
fi
echo "RESULT: PASS（正控制 1 + 负例 3 全部符合预期）"
echo "evidence: $T"
