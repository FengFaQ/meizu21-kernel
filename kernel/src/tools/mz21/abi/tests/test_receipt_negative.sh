#!/bin/sh
# test_receipt_negative.sh — 统一构建收据的跨批次/篡改负例测试。
#
# 以 build-20694ee212fb 为基线批次生成收据，然后：
#   A. 把 Image 换成 -rerun 批次       → 必须拒绝（非零）
#   B. 把 System.map 换成 -rerun 批次  → 必须拒绝
#   C. 把 Module.symvers 改 1 字节     → 必须拒绝
#   D. 把 --modules-dir 换成 -rerun    → 必须拒绝（.ko 哈希不同）
#   E. 原样收据 + 原批次               → 必须通过（正控制）
#
# 用法：sh test_receipt_negative.sh
# 可覆盖：BUILD / RERUN / LOCK / GIT_COMMIT / TEST_ROOT
set -u

HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ABI=$(CDPATH= cd -- "$HERE/.." && pwd)
TOOL=$(CDPATH= cd -- "$ABI/.." && pwd)/build-receipt.py

BUILD=${BUILD:-/work/p10/out/build-20694ee212fb}
RERUN=${RERUN:-/work/p10/out/build-20694ee212fb-rerun}
LOCK=${LOCK:-/work/p10/wt-build/tools/mz21/toolchain.lock.p10}
GIT_COMMIT=${GIT_COMMIT:-b6abd4b7b5b284807d76efdf296d97798206ea20}
TEST_ROOT=${TEST_ROOT:-/work/p10/out/abi-tests}

[ -f "$TOOL" ] || { echo "找不到 $TOOL" >&2; exit 1; }
[ -d "$BUILD" ] || { echo "找不到基线批次 $BUILD" >&2; exit 1; }
[ -d "$RERUN" ] || { echo "找不到对照批次 $RERUN" >&2; exit 1; }
[ -f "$LOCK" ] || { echo "找不到 toolchain lock $LOCK" >&2; exit 1; }
mkdir -p "$TEST_ROOT"
T=$(mktemp -d "$TEST_ROOT/receipt.XXXXXX") || exit 1
STAGE=$T/stage
FAILED=0

for rel in vmlinux arch/arm64/boot/Image System.map Module.symvers .config modules.order; do
    mkdir -p "$STAGE/$(dirname "$rel")"
    ln -s "$BUILD/$rel" "$STAGE/$rel"
done

echo "== 收据负例测试 =="
echo "BUILD=$BUILD"
echo "RERUN=$RERUN"
echo "workdir=$T"
echo

python3 -I "$TOOL" create --build-dir "$STAGE" --modules-dir "$BUILD" \
    --out "$T/receipt.json" --git-commit "$GIT_COMMIT" --toolchain-lock "$LOCK" \
    > "$T/create.txt" 2>&1
if [ $? -ne 0 ]; then
    cat "$T/create.txt" >&2
    echo "收据生成失败，测试终止" >&2
    exit 1
fi
grep -E 'receipt_sha256|modules ' "$T/create.txt" | sed 's/^/  /'
echo

run_verify() {
    # $1=name $2=expect(zero|nonzero) [$3=modules_dir]
    _name=$1; _expect=$2
    _log="$T/$_name.stderr"
    if [ -n "${3:-}" ]; then
        python3 -I "$TOOL" verify --receipt "$T/receipt.json" --modules-dir "$3" \
            > "$T/$_name.stdout" 2> "$_log"
    else
        python3 -I "$TOOL" verify --receipt "$T/receipt.json" \
            > "$T/$_name.stdout" 2> "$_log"
    fi
    _rc=$?
    _verdict=FAIL
    if [ "$_expect" = zero ] && [ "$_rc" -eq 0 ]; then _verdict=PASS; fi
    if [ "$_expect" = nonzero ] && [ "$_rc" -ne 0 ]; then _verdict=PASS; fi
    [ "$_verdict" = PASS ] || FAILED=$((FAILED + 1))
    echo "CASE $_name expect=$_expect rc=$_rc $_verdict"
    echo "  stderr: $(tr '\n' ' ' < "$_log" | cut -c1-300)"
    printf 'case=%s expect=%s rc=%d verdict=%s\n' "$_name" "$_expect" "$_rc" "$_verdict" \
        >> "$T/SUMMARY.txt"
}

# E) 正控制：原样收据 + 原批次。
run_verify pristine zero

# A) Image 换成 -rerun 批次。
ln -sfn "$RERUN/arch/arm64/boot/Image" "$STAGE/arch/arm64/boot/Image"
run_verify swap_image nonzero
ln -sfn "$BUILD/arch/arm64/boot/Image" "$STAGE/arch/arm64/boot/Image"

# B) System.map 换成 -rerun 批次。
ln -sfn "$RERUN/System.map" "$STAGE/System.map"
run_verify swap_system_map nonzero
ln -sfn "$BUILD/System.map" "$STAGE/System.map"

# C) Module.symvers 改 1 字节（追加一个 NUL）。
cp "$BUILD/Module.symvers" "$T/symvers.tampered"
printf '\0' >> "$T/symvers.tampered"
rm -f "$STAGE/Module.symvers"
cp "$T/symvers.tampered" "$STAGE/Module.symvers"
run_verify tamper_symvers nonzero
rm -f "$STAGE/Module.symvers"
ln -s "$BUILD/Module.symvers" "$STAGE/Module.symvers"

# D) modules-dir 换成另一批次。
run_verify cross_batch_modules nonzero "$RERUN"

echo
if [ "$FAILED" -ne 0 ]; then
    echo "RESULT: FAIL（$FAILED 个用例不符合预期）"
    echo "evidence: $T"
    exit 1
fi
echo "RESULT: PASS（正控制 1 + 负例 4 全部符合预期）"
echo "evidence: $T"
