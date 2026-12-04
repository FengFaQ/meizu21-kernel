#!/bin/sh
# run_all.sh — P10 #6 配置/ABI 复算：一条命令重算全部指标并跑离线接口门禁。
#
# 两种模式（必须显式选择，不再有隐式候选路径）：
#
#  1) 基线复算（显式，需全部 BASELINE_*）：
#       BASELINE_BUILD=... BASELINE_MODULES=... BASELINE_TOOLCHAIN_LOCK=... \
#       BASELINE_GIT_COMMIT=... sh run_all.sh --baseline
#     - BASELINE_BUILD     基线统一构建目录（vmlinux/Image/System.map/symvers/.config/modules.order）
#     - BASELINE_MODULES   基线运行时模块集（历史/预编译，仅用于复现基线结论，不进入候选）
#     - BASELINE_GIT_COMMIT 生成该构建物的 commit（必须显式，不猜）
#     - BASELINE_TOOLCHAIN_LOCK toolchain lock 文件
#
#  2) 候选复算（只接受统一构建收据）：
#       RECEIPT=/path/receipt.json sh run_all.sh --receipt /path/receipt.json [--modules-dir DIR]
#     - 收据内已含 VMLINUX/Image/System.map/symvers/.config/modules.order 的绝对路径与 sha256；
#       --modules-dir 可省略（默认取收据记录值），但始终重新校验。
#     - 收据校验失败 / 跨批次混搭 / 模块集合与 modules.order 不一致 → 立即 exit 2。
#     - 外部模块集合只由收据定义：默认直接扫描收据记录的 ko；--external-modules
#       DIR 仅作重定位根，必须逐项 sha256/size/vermagic 与收据相等且无多/少。
#       KMI 同时报告树内子项与合并后缺口。
#     - 历史模块只能通过 build-receipt.py verify --compare-modules 对照，不进入候选集合。
#
#  3) 只校验 release 资产摘要（负例测试用）：
#       sh run_all.sh --verify-assets [--release-dir DIR]
#
# 可覆盖变量：OUT REL TREE STOCK_IMAGE STOCK_CONFIG STOCK_EXPORTS STOCK_FUNCS
#             KMI_LIST HIST_MODULE_CSV HIST_LOADCHECK HIST_STOCK_CRC ROM_MANIFEST
# 依赖：python3(+pyelftools), pahole, depmod, make, modinfo + /work/toolchain
set -eu

HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
MZ21=$(CDPATH= cd -- "$HERE/.." && pwd)
TREE=${TREE:-$(CDPATH= cd -- "$HERE/../../.." && pwd)}
RECEIPT_TOOL="$MZ21/build-receipt.py"
RECOMPUTE="$HERE/configabi_recompute.py"

OUT=${OUT:-/work/p10/out/configabi}
REL=${REL:-/work/p10/inputs/release-assets}

STOCK_IMAGE=${STOCK_IMAGE:-/work/rom_Image.bin}
STOCK_CONFIG=${STOCK_CONFIG:-/work/m2461_stock.config}
STOCK_EXPORTS=${STOCK_EXPORTS:-/work/rom_exports.tsv}
STOCK_FUNCS=${STOCK_FUNCS:-/work/rom_funcs.tsv}
KMI_LIST=${KMI_LIST:-/work/kmi_symbol_list_full.raw}
HIST_MODULE_CSV=${HIST_MODULE_CSV:-/work/p10/inputs/audit-v2/MODULE-DEPENDENCY.csv}
HIST_LOADCHECK=${HIST_LOADCHECK:-/work/P4-WAVE3-LOADCHECK-final.txt}
HIST_STOCK_CRC=${HIST_STOCK_CRC:-/work/p10/inputs/project-evidence/stock-crc-check.txt}
ROM_MANIFEST=${ROM_MANIFEST:-/work/p10/inputs/audit-v2/RUNTIME-MODULE-MANIFEST.csv}

export PATH=/work/toolchain/bin:$PATH

usage() {
    sed -n '2,26p' "$0" | sed 's/^# \{0,1\}//'
}

die() {
    echo "run_all: ERROR: $*" >&2
    exit 2
}

# 直接执行 sha256sum -c，用退出码判定；日志落盘后再打印（无管道掩蔽）。
verify_assets() {
    _rel=$1
    _log=$2
    [ -f "$_rel/SHA256SUMS" ] || die "缺少 $_rel/SHA256SUMS（摘要清单不存在）"
    mkdir -p "$(dirname -- "$_log")"
    if ! ( cd "$_rel" && sha256sum -c SHA256SUMS ) >"$_log" 2>&1; then
        echo "release 资产 SHA256SUMS 校验失败（日志 $_log）:" >&2
        cat "$_log" >&2
        exit 2
    fi
    echo "release 资产 SHA256SUMS: OK（$(grep -c . "$_log") 项，日志 $_log）"
    sed 's/^/   /' "$_log"
}

MODE=
RECEIPT=${RECEIPT:-}
MODULES_DIR_ARG=
EXT_ARGS=
for d in ${EXTERNAL_MODULES:-}; do EXT_ARGS="$EXT_ARGS --external-modules $d"; done
while [ $# -gt 0 ]; do
    case "$1" in
        --baseline) MODE=baseline ;;
        --receipt) MODE=candidate; RECEIPT=$2; shift ;;
        --modules-dir) MODULES_DIR_ARG=$2; shift ;;
        --external-modules) EXT_ARGS="$EXT_ARGS --external-modules $2"; shift ;;
        --verify-assets) MODE=verify-assets ;;
        --release-dir) REL=$2; shift ;;
        -h|--help) usage; exit 0 ;;
        *) die "未知参数: $1（用 --help 查看用法）" ;;
    esac
    shift
done
if [ -z "$MODE" ] && [ -n "$RECEIPT" ]; then MODE=candidate; fi
[ -n "$MODE" ] || { usage; die "必须显式选择 --baseline 或 --receipt（不再有隐式候选路径）"; }

mkdir -p "$OUT"

if [ "$MODE" = "verify-assets" ]; then
    verify_assets "$REL" "$OUT/asset-verify-verify-assets.log"
    exit 0
fi

if [ "$MODE" = "baseline" ]; then
    : "${BASELINE_BUILD:?基线模式必须显式设置 BASELINE_BUILD}"
    : "${BASELINE_MODULES:?基线模式必须显式设置 BASELINE_MODULES（历史运行时集，仅基线复算）}"
    : "${BASELINE_TOOLCHAIN_LOCK:?基线模式必须显式设置 BASELINE_TOOLCHAIN_LOCK}"
    : "${BASELINE_GIT_COMMIT:?基线模式必须显式设置 BASELINE_GIT_COMMIT（不猜构建来源）}"

    echo "== [1/4] release 资产摘要直检 =="
    verify_assets "$REL" "$OUT/asset-verify-baseline.log"

    echo
    echo "== [2/4] 基线统一构建收据 =="
    python3 -I "$RECEIPT_TOOL" create \
        --build-dir "$BASELINE_BUILD" \
        --modules-dir "$BASELINE_BUILD" \
        --out "$OUT/receipt-baseline.json" \
        --git-commit "$BASELINE_GIT_COMMIT" \
        --toolchain-lock "$BASELINE_TOOLCHAIN_LOCK" \
            || die "收据生成失败（构建产物缺失或模块集合与 modules.order 不一致）"
    python3 -I "$RECEIPT_TOOL" verify \
        --receipt "$OUT/receipt-baseline.json" \
        --modules-dir "$BASELINE_BUILD" \
            > "$OUT/receipt-baseline-verify.txt" 2>&1 \
            || { cat "$OUT/receipt-baseline-verify.txt" >&2; die "基线收据校验失败"; }
    cat "$OUT/receipt-baseline-verify.txt"

    eval "$(python3 -I "$RECEIPT_TOOL" paths --receipt "$OUT/receipt-baseline.json")"
    # 基线运行时模块集是显式历史输入（仅复现基线结论；不进入候选）。
    RUNTIME_MODULES=$BASELINE_MODULES
    echo "基线运行时模块集（历史/预编译，仅基线复算）: $RUNTIME_MODULES"

    echo
    echo "== [3/4] 基线与 release 资产对照（信息性，不冒充候选） =="
    REL_IMAGE=$(awk '$2 ~ /^Image-/ {print $2}' "$REL/SHA256SUMS" | head -1)
    if [ -n "$REL_IMAGE" ] && cmp -s "$IMAGE" "$REL/$REL_IMAGE"; then
        echo "   baseline Image == release $REL_IMAGE : IDENTICAL"
    else
        echo "   baseline Image != release ${REL_IMAGE:-<none>}（构建非确定性；两者不互相冒充）"
    fi
    if cmp -s "$SYMVERS" "$REL/Module.symvers"; then
        echo "   baseline Module.symvers == release Module.symvers : IDENTICAL"
    else
        echo "   baseline Module.symvers != release Module.symvers"
    fi

    ROLE=runtime
else
    # ---------------- 候选：收据是唯一入口 ----------------
    [ -n "$RECEIPT" ] || die "候选模式必须提供 RECEIPT 或 --receipt"
    [ -f "$RECEIPT" ] || die "收据不存在: $RECEIPT"

    echo "== [1/4] 候选统一构建收据校验 =="
    if [ -n "$MODULES_DIR_ARG" ]; then
        VERIFY_MODULES=$MODULES_DIR_ARG
    else
        VERIFY_MODULES=
    fi
    if [ -n "$VERIFY_MODULES" ]; then
        python3 -I "$RECEIPT_TOOL" verify --receipt "$RECEIPT" \
            --modules-dir "$VERIFY_MODULES" > "$OUT/receipt-verify.txt" 2>&1 \
            || { cat "$OUT/receipt-verify.txt" >&2; die "收据校验失败（拒绝跨批次/模块集合不一致）"; }
    else
        python3 -I "$RECEIPT_TOOL" verify --receipt "$RECEIPT" \
            > "$OUT/receipt-verify.txt" 2>&1 \
            || { cat "$OUT/receipt-verify.txt" >&2; die "收据校验失败（拒绝跨批次/模块集合不一致）"; }
    fi
    cat "$OUT/receipt-verify.txt"

    eval "$(python3 -I "$RECEIPT_TOOL" paths --receipt "$RECEIPT")"
    # paths 输出 MODULES_DIR；显式 --modules-dir 优先，但仍已按收据哈希校验。
    if [ -n "$MODULES_DIR_ARG" ]; then MODULES_DIR=$MODULES_DIR_ARG; fi
    RUNTIME_MODULES=$MODULES_DIR
    echo "候选模块目录（收据绑定，已校验）: $RUNTIME_MODULES"
    EXT_COUNT=$(python3 -I - "$RECEIPT" <<'PYEOF'
import json,sys
r=json.load(open(sys.argv[1]))
print(len(r.get("external",{}).get("modules",[])))
PYEOF
)
    echo "收据绑定外部模块: $EXT_COUNT（集合仅由该收据定义）"
    ROLE=build
fi

echo
echo "== [4/4] 全量复算 =="
cd /tmp   # 避免 /work 下的 dis.py 等脚本 shadow stdlib（配合 python3 -I）
RECOMPUTE_RC=0
python3 -I "$RECOMPUTE" all --outdir "$OUT" \
    --release-dir "$REL" --tree "$TREE" \
    --vmlinux "$VMLINUX" --system-map "$SYSTEM_MAP" \
    --image "$IMAGE" --symvers "$SYMVERS" \
    --stock-image "$STOCK_IMAGE" \
    --stock-config "$STOCK_CONFIG" \
    --stock-exports "$STOCK_EXPORTS" \
    --stock-funcs "$STOCK_FUNCS" \
    --kmi-list "$KMI_LIST" \
    --modules "$RUNTIME_MODULES" \
    --modules-role "$ROLE" \
    --intree-build "$BUILD_DIR" \
    --hist-module-csv "$HIST_MODULE_CSV" \
    --hist-loadcheck "$HIST_LOADCHECK" \
    --hist-stock-crc "$HIST_STOCK_CRC" \
    --rom-manifest "$ROM_MANIFEST" \
    --external-receipt "$RECEIPT" $EXT_ARGS || RECOMPUTE_RC=$?

echo
echo "== 门禁快照（18 项离线接口门禁；A19 不由本门禁覆盖） =="
python3 -I "$RECOMPUTE" gate --outdir "$OUT" --release-dir "$REL" \
    --modules-role "$ROLE" $EXT_ARGS > "$OUT/GATE-OUTPUT.txt" 2>&1 || {
    cat "$OUT/GATE-OUTPUT.txt"; exit 1; }
cat "$OUT/GATE-OUTPUT.txt"
[ "$RECOMPUTE_RC" -eq 0 ] || exit "$RECOMPUTE_RC"

echo
echo "== 产物 =="
ls -la "$OUT" | sed 's/^/   /'
