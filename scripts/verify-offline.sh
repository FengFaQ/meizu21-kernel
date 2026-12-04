#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
#
# verify-offline.sh — 一键离线验收（草案 / draft）
#
# 校验项
#   1. 6 件核心产物：Image、vmlinux、System.map、Module.symvers、.config、DTB。
#   2. 设备树逐字节：DTB 的字节数与 SHA-256 必须匹配期望值。
#   3. 486 模块清单：337 树内 + 149 外部；名称、数量、SHA-256 与清单一致。
#   4. 486 模块 ELF 符号闭环：每个 .ko 的未定义符号必须由 486 模块内部
#      或内核导出表（Module.symvers）解析。
#   5. GKI 6,501 导出对齐：符号集合与 CRC 必须与基线 exports TSV 一致；
#      可选核对 protected export 头文件。
#
# 输出
#   <out-dir>/verify-report.txt   人类可读报告
#   <out-dir>/verify-report.json  机器可读结果
#
# 用法
#   ./scripts/verify-offline.sh \
#       --build-dir <build-out> \
#       --dtb <path/to.dtb> \
#       --ext-dir <external-modules-root> \
#       --manifest <RUNTIME-MODULE-MANIFEST.csv> \
#       --exports-ref <exports-after.tsv> \
#       [--protected-header <gki_module_protected_exports.h>] \
#       [--expect-dtb-sha <sha256>] [--expect-dtb-bytes N] \
#       [--expect-total 486] [--expect-intree 337] [--expect-ext 149] \
#       [--expect-exports 6501] [--expect-protected N] \
#       [--allow-unresolved FILE] [--elf-lenient] \
#       [--readelf NAME] [--out-dir DIR] [--tmpdir DIR]
#
# 退出码
#   0 全部 PASS 或 SKIP；1 存在 FAIL；2 用法错误；3 缺少必需输入。
set -euo pipefail

PROG=${0##*/}
die() { printf '[verify-offline][error] %s\n' "$*" >&2; exit 2; }
log() { printf '[verify-offline] %s\n' "$*"; }

usage() { sed -n '2,42p' "$0" | sed 's/^# \{0,1\}//'; }

BUILD_DIR=""
DTB=""
EXT_DIR=""
MANIFEST=""
EXPORTS_REF=""
PROTECTED_HEADER=""
OUT_DIR=""
TMPBASE="${TMPDIR:-/tmp}"
EXPECT_DTB_SHA=""
EXPECT_DTB_BYTES=""
EXPECT_TOTAL=486
EXPECT_INTREE=337
EXPECT_EXT=149
EXPECT_EXPORTS=6501
EXPECT_PROTECTED=""
ALLOW_UNRESOLVED=""
ELF_LENIENT=0
READELF_BIN="${READELF:-readelf}"

while [ $# -gt 0 ]; do
  case "$1" in
    --build-dir)        BUILD_DIR=${2:-}; shift 2 ;;
    --dtb)              DTB=${2:-}; shift 2 ;;
    --ext-dir)          EXT_DIR=${2:-}; shift 2 ;;
    --manifest)         MANIFEST=${2:-}; shift 2 ;;
    --exports-ref)      EXPORTS_REF=${2:-}; shift 2 ;;
    --protected-header) PROTECTED_HEADER=${2:-}; shift 2 ;;
    --out-dir)          OUT_DIR=${2:-}; shift 2 ;;
    --tmpdir)           TMPBASE=${2:-}; shift 2 ;;
    --expect-dtb-sha)   EXPECT_DTB_SHA=${2:-}; shift 2 ;;
    --expect-dtb-bytes) EXPECT_DTB_BYTES=${2:-}; shift 2 ;;
    --expect-total)     EXPECT_TOTAL=${2:-}; shift 2 ;;
    --expect-intree)    EXPECT_INTREE=${2:-}; shift 2 ;;
    --expect-ext)       EXPECT_EXT=${2:-}; shift 2 ;;
    --expect-exports)   EXPECT_EXPORTS=${2:-}; shift 2 ;;
    --expect-protected) EXPECT_PROTECTED=${2:-}; shift 2 ;;
    --allow-unresolved) ALLOW_UNRESOLVED=${2:-}; shift 2 ;;
    --elf-lenient)      ELF_LENIENT=1; shift ;;
    --readelf)          READELF_BIN=${2:-}; shift 2 ;;
    -h|--help)          usage; exit 0 ;;
    *) die "未知参数: $1（使用 --help）" ;;
  esac
done

[ -n "$BUILD_DIR" ] || die "缺少 --build-dir"
[ -d "$BUILD_DIR" ] || { printf '[verify-offline][error] 构建目录不存在: %s\n' "$BUILD_DIR" >&2; exit 3; }
BUILD_DIR=$(cd "$BUILD_DIR" && pwd -P)
[ -n "$OUT_DIR" ] || OUT_DIR="$BUILD_DIR/verify-report"
mkdir -p "$OUT_DIR" || die "无法创建报告目录: $OUT_DIR"
OUT_DIR=$(cd "$OUT_DIR" && pwd -P)

WORK=$(mktemp -d "$TMPBASE/verify-offline.XXXXXX") || die "无法创建临时目录"
RESULTS="$WORK/checks.tsv"
ANALYSIS="$WORK/analysis.json"
: > "$RESULTS"
cleanup() { rm -rf -- "$WORK" 2>/dev/null || true; }
trap cleanup EXIT

TAB='	'
sanitize() { printf '%s' "$1" | tr '\t\n' '  '; }
record() {
  local status=$1 check=$2 detail=$3
  printf '%s\t%s\t%s\n' "$status" "$check" "$(sanitize "$detail")" >> "$RESULTS"
  printf '%-4s %-26s %s\n' "$status" "$check" "$(sanitize "$detail")"
}
file_sha() { sha256sum -- "$1" | cut -d' ' -f1; }
file_bytes() { stat -c %s -- "$1"; }

log "构建目录: $BUILD_DIR"
log "报告目录: $OUT_DIR"

# ---------- 1. 核心产物 ----------
CORE_NAMES=(Image vmlinux System.map Module.symvers .config)
CORE_OK=0
for n in "${CORE_NAMES[@]}"; do
  p="$BUILD_DIR/$n"
  if [ -f "$p" ] && [ -s "$p" ]; then
    CORE_OK=$((CORE_OK + 1))
    record PASS "core:$n" "bytes=$(file_bytes "$p") sha256=$(file_sha "$p")"
  else
    record FAIL "core:$n" "缺失或为空: $p"
  fi
done
if [ -n "$DTB" ] && [ -f "$DTB" ] && [ -s "$DTB" ]; then
  CORE_OK=$((CORE_OK + 1))
  record PASS "core:DTB" "bytes=$(file_bytes "$DTB") sha256=$(file_sha "$DTB")"
elif [ -n "$DTB" ]; then
  record FAIL "core:DTB" "缺失或为空: $DTB"
else
  record SKIP "core:DTB" "未提供 --dtb"
fi
if [ "$CORE_OK" -eq 6 ]; then
  record PASS "core:count" "6/6 核心产物齐全"
else
  record FAIL "core:count" "$CORE_OK/6 核心产物齐全"
fi

# ---------- 2. DTB 逐字节 ----------
if [ -n "$DTB" ] && [ -f "$DTB" ]; then
  DTB_SHA=$(file_sha "$DTB")
  DTB_BYTES=$(file_bytes "$DTB")
  if [ -n "$EXPECT_DTB_SHA" ] && [ "$DTB_SHA" = "$EXPECT_DTB_SHA" ]; then
    record PASS "dtb:sha256" "$DTB_SHA"
  elif [ -n "$EXPECT_DTB_SHA" ]; then
    record FAIL "dtb:sha256" "实际 $DTB_SHA != 期望 $EXPECT_DTB_SHA"
  else
    record SKIP "dtb:sha256" "未提供 --expect-dtb-sha（实际 $DTB_SHA）"
  fi
  if [ -n "$EXPECT_DTB_BYTES" ] && [ "$DTB_BYTES" = "$EXPECT_DTB_BYTES" ]; then
    record PASS "dtb:bytes" "$DTB_BYTES"
  elif [ -n "$EXPECT_DTB_BYTES" ]; then
    record FAIL "dtb:bytes" "实际 $DTB_BYTES != 期望 $EXPECT_DTB_BYTES"
  else
    record SKIP "dtb:bytes" "未提供 --expect-dtb-bytes（实际 $DTB_BYTES）"
  fi
fi

# ---------- 3. 收集 486 模块 ----------
MOD_LIST="$WORK/modules.tsv"
: > "$MOD_LIST"
INTREE_N=0
EXT_N=0
if [ -d "$BUILD_DIR" ]; then
  while IFS= read -r -d '' f; do
    printf 'intree\t%s\n' "$f" >> "$MOD_LIST"
    INTREE_N=$((INTREE_N + 1))
  done < <(find "$BUILD_DIR" -type f -name '*.ko' -print0 | sort -z)
fi
if [ -n "$EXT_DIR" ] && [ -d "$EXT_DIR" ]; then
  while IFS= read -r -d '' f; do
    printf 'external\t%s\n' "$f" >> "$MOD_LIST"
    EXT_N=$((EXT_N + 1))
  done < <(find "$EXT_DIR" -type f -name '*.ko' -print0 | sort -z)
elif [ -n "$EXT_DIR" ]; then
  record FAIL "modules:ext-dir" "外部模块目录不存在: $EXT_DIR"
else
  record SKIP "modules:ext-dir" "未提供 --ext-dir"
fi
TOTAL_N=$((INTREE_N + EXT_N))
record PASS "modules:collected" "intree=$INTREE_N external=$EXT_N total=$TOTAL_N"

if [ "$INTREE_N" -eq "$EXPECT_INTREE" ]; then
  record PASS "modules:intree-count" "$INTREE_N"
else
  record FAIL "modules:intree-count" "实际 $INTREE_N != 期望 $EXPECT_INTREE"
fi
if [ "$EXT_N" -eq "$EXPECT_EXT" ]; then
  record PASS "modules:ext-count" "$EXT_N"
else
  record FAIL "modules:ext-count" "实际 $EXT_N != 期望 $EXPECT_EXT"
fi
if [ "$TOTAL_N" -eq "$EXPECT_TOTAL" ]; then
  record PASS "modules:total-count" "$TOTAL_N"
else
  record FAIL "modules:total-count" "实际 $TOTAL_N != 期望 $EXPECT_TOTAL"
fi

# ---------- 4/5. 清单、ELF 闭环、GKI 导出 ----------
PY_ARGS=( --modules-list "$MOD_LIST" --results "$RESULTS" --analysis "$ANALYSIS"
          --expect-total "$EXPECT_TOTAL" --expect-intree "$EXPECT_INTREE"
          --expect-ext "$EXPECT_EXT" --expect-exports "$EXPECT_EXPORTS" )
if [ -n "$MANIFEST" ]; then PY_ARGS+=( --manifest "$MANIFEST" ); fi
if [ -n "$EXPORTS_REF" ]; then PY_ARGS+=( --exports-ref "$EXPORTS_REF" ); fi
if [ -n "$PROTECTED_HEADER" ]; then PY_ARGS+=( --protected-header "$PROTECTED_HEADER" ); fi
if [ -n "$EXPECT_PROTECTED" ]; then PY_ARGS+=( --expect-protected "$EXPECT_PROTECTED" ); fi
if [ -n "$ALLOW_UNRESOLVED" ]; then PY_ARGS+=( --allow-unresolved "$ALLOW_UNRESOLVED" ); fi
if [ "$ELF_LENIENT" -eq 1 ]; then PY_ARGS+=( --elf-lenient ); fi

SYMVERS="$BUILD_DIR/Module.symvers"
if [ -f "$SYMVERS" ]; then PY_ARGS+=( --symvers "$SYMVERS" ); fi

set +e
python3 -I -B - "${PY_ARGS[@]}" <<'PY'
import argparse, hashlib, json, os, re, struct, sys, time

ap = argparse.ArgumentParser(add_help=False)
ap.add_argument('--modules-list', required=True)
ap.add_argument('--manifest')
ap.add_argument('--symvers')
ap.add_argument('--exports-ref')
ap.add_argument('--protected-header')
ap.add_argument('--allow-unresolved')
ap.add_argument('--results', required=True)
ap.add_argument('--analysis', required=True)
ap.add_argument('--expect-total', type=int, default=486)
ap.add_argument('--expect-intree', type=int, default=337)
ap.add_argument('--expect-ext', type=int, default=149)
ap.add_argument('--expect-exports', type=int, default=6501)
ap.add_argument('--expect-protected', type=int)
ap.add_argument('--elf-lenient', action='store_true')
a = ap.parse_args()

rows = []          # (status, check, detail)
metrics = {}

def rec(status, check, detail):
    detail = str(detail).replace('\t', ' ').replace('\n', ' ')
    rows.append((status, check, detail))
    print('%-4s %-26s %s' % (status, check, detail))

def sha256_file(p):
    h = hashlib.sha256()
    with open(p, 'rb') as f:
        for b in iter(lambda: f.read(1 << 20), b''):
            h.update(b)
    return h.hexdigest()

def read_modules():
    mods = []
    with open(a.modules_list, encoding='utf-8', errors='replace') as f:
        for line in f:
            line = line.rstrip('\n')
            if not line:
                continue
            scope, _, path = line.partition('\t')
            if path:
                mods.append((scope, path))
    return mods

mods = read_modules()
by_name = {}
dups = []
for scope, path in mods:
    name = os.path.basename(path)
    if name.endswith('.ko'):
        name = name[:-3]
    if name in by_name and by_name[name][1] != path:
        dups.append(name)
    by_name[name] = (scope, path)
if dups:
    rec('FAIL', 'modules:duplicates', '%d 个重名模块: %s' % (len(dups), ','.join(sorted(set(dups))[:10])))
else:
    rec('PASS', 'modules:duplicates', '无重名模块')
metrics['modules_actual'] = len(mods)
metrics['duplicates'] = sorted(set(dups))

# ---- manifest binding ----
if a.manifest:
    if not os.path.isfile(a.manifest):
        rec('FAIL', 'manifest:file', '清单不存在: %s' % a.manifest)
    else:
        with open(a.manifest, encoding='utf-8-sig', errors='replace') as f:
            raw = [ln for ln in f.read().splitlines() if ln.strip() and not ln.lstrip().startswith('#')]
        delim = ',' if a.manifest.lower().endswith(('.csv', '.tsv')) is False and ',' in (raw[0] if raw else '') else '\t'
        if raw:
            if '\t' in raw[0] and raw[0].count('\t') >= raw[0].count(','):
                delim = '\t'
            else:
                delim = ','
        header = [c.strip().lower() for c in raw[0].split(delim)] if raw else []
        name_col = None
        sha_col = None
        name_candidates = ('module_name', 'module', 'name')
        sha_candidates = ('our_sha256', 'sha256', 'ko_sha256', 'hash')
        for c in name_candidates:
            if c in header:
                name_col = header.index(c); break
        for c in sha_candidates:
            if c in header:
                sha_col = header.index(c); break
        if name_col is None or sha_col is None:
            rec('SKIP', 'manifest:columns', '未找到 name/sha256 列；表头=%s' % ','.join(header[:8]))
        else:
            bound = 0; missing = []; mismatch = []; unlisted = []
            listed = set()
            for ln in raw[1:]:
                cells = ln.split(delim)
                if len(cells) <= max(name_col, sha_col):
                    continue
                name = cells[name_col].strip()
                want = cells[sha_col].strip().lower()
                if not name:
                    continue
                listed.add(name)
                if name not in by_name:
                    missing.append(name); continue
                got = sha256_file(by_name[name][1])
                if want and want != 'unknown' and got != want:
                    mismatch.append(name)
                else:
                    bound += 1
            for name in by_name:
                if name not in listed:
                    unlisted.append(name)
            metrics['manifest'] = {'rows': len(listed), 'bound': bound,
                                   'missing': len(missing), 'mismatch': len(mismatch),
                                   'unlisted': len(unlisted)}
            if missing:
                rec('FAIL', 'manifest:missing', '%d 个清单模块无文件: %s' % (len(missing), ','.join(missing[:10])))
            else:
                rec('PASS', 'manifest:missing', '清单模块全部存在')
            if mismatch:
                rec('FAIL', 'manifest:sha256', '%d 个哈希不匹配: %s' % (len(mismatch), ','.join(mismatch[:10])))
            else:
                rec('PASS', 'manifest:sha256', '%d 个模块哈希与清单一致' % bound)
            if unlisted:
                rec('FAIL', 'manifest:unlisted', '%d 个实际模块不在清单: %s' % (len(unlisted), ','.join(unlisted[:10])))
            else:
                rec('PASS', 'manifest:unlisted', '无未声明模块')
            if len(listed) != a.expect_total:
                rec('FAIL', 'manifest:rows', '清单 %d 行 != 期望 %d' % (len(listed), a.expect_total))
            else:
                rec('PASS', 'manifest:rows', '%d 行' % len(listed))
else:
    rec('SKIP', 'manifest', '未提供 --manifest（只做数量检查）')

# ---- ELF symbol closure ----
SHT_SYMTAB = 2

def elf_symbols(path):
    with open(path, 'rb') as f:
        data = f.read()
    if len(data) < 64 or data[:4] != b'\x7fELF':
        raise ValueError('not ELF')
    if data[4] != 2 or data[5] != 1:
        raise ValueError('unsupported ELF class/endian (need ELF64 LE)')
    e_shoff = struct.unpack_from('<Q', data, 0x28)[0]
    e_shentsize = struct.unpack_from('<H', data, 0x3A)[0]
    e_shnum = struct.unpack_from('<H', data, 0x3C)[0]
    if e_shoff == 0 or e_shnum == 0:
        return set(), set()
    sections = []
    for i in range(e_shnum):
        off = e_shoff + i * e_shentsize
        if off + 64 > len(data):
            break
        sh_type = struct.unpack_from('<I', data, off + 4)[0]
        sh_offset = struct.unpack_from('<Q', data, off + 24)[0]
        sh_size = struct.unpack_from('<Q', data, off + 32)[0]
        sh_link = struct.unpack_from('<I', data, off + 40)[0]
        sh_entsize = struct.unpack_from('<Q', data, off + 56)[0] or 24
        sections.append((sh_type, sh_offset, sh_size, sh_link, sh_entsize))
    defined = set()
    undefined = set()
    for sh_type, sh_offset, sh_size, sh_link, sh_entsize in sections:
        if sh_type != SHT_SYMTAB or sh_link >= len(sections):
            continue
        str_type, str_off, str_size, _, _ = sections[sh_link]
        strtab = data[str_off:str_off + str_size]
        n = sh_size // sh_entsize
        for i in range(n):
            off = sh_offset + i * sh_entsize
            if off + 24 > len(data):
                break
            st_name = struct.unpack_from('<I', data, off)[0]
            st_info = data[off + 4]
            st_shndx = struct.unpack_from('<H', data, off + 6)[0]
            bind = st_info >> 4
            if bind not in (1, 2):  # GLOBAL / WEAK
                continue
            end = strtab.find(b'\x00', st_name)
            if end < 0:
                continue
            name = strtab[st_name:end].decode('utf-8', 'replace')
            if not name:
                continue
            if st_shndx == 0:
                undefined.add(name)
            else:
                defined.add(name)
    return defined, undefined

core_exports = set()
if a.symvers and os.path.isfile(a.symvers):
    with open(a.symvers, encoding='utf-8', errors='replace') as f:
        for line in f:
            parts = line.rstrip('\n').split('\t')
            if len(parts) >= 2 and parts[1]:
                core_exports.add(parts[1].strip())
else:
    if not a.symvers:
        rec('SKIP', 'elf:core-exports', '未提供 Module.symvers；仅做 486 模块内部闭环')
    else:
        rec('FAIL', 'elf:core-exports', 'Module.symvers 不存在: %s' % a.symvers)

allow = set()
if a.allow_unresolved and os.path.isfile(a.allow_unresolved):
    with open(a.allow_unresolved, encoding='utf-8', errors='replace') as f:
        for line in f:
            line = line.strip()
            if line and not line.startswith('#'):
                allow.add(line)

all_defined = set()
parsed = []
errors = []
for scope, path in mods:
    try:
        d, u = elf_symbols(path)
        all_defined |= d
        parsed.append((path, d, u))
    except Exception as e:
        errors.append((path, str(e)))

if errors:
    rec('FAIL', 'elf:parse', '%d 个模块解析失败（示例: %s）' % (len(errors), errors[0][0]))
else:
    rec('PASS', 'elf:parse', '%d 个模块 ELF64 解析成功' % len(parsed))

unresolved_modules = 0
unresolved_edges = 0
sample = []
total_undef = 0
for path, d, u in parsed:
    total_undef += len(u)
    miss = []
    for sym in u:
        if sym.startswith('__crc_'):
            continue
        if sym in all_defined or sym in core_exports or sym in allow:
            continue
        miss.append(sym)
    if miss:
        unresolved_modules += 1
        unresolved_edges += len(miss)
        if len(sample) < 20:
            sample.append('%s:%s' % (os.path.basename(path), ','.join(sorted(miss)[:3])))
metrics['elf'] = {'modules': len(parsed), 'undefined_edges': total_undef,
                  'unresolved_edges': unresolved_edges,
                  'unresolved_modules': unresolved_modules,
                  'sample': sample}
if parsed:
    if unresolved_edges == 0:
        rec('PASS', 'elf:closure', '%d 模块、%d 条未定义边全部闭环' % (len(parsed), total_undef))
    elif a.elf_lenient:
        rec('WARN', 'elf:closure', '%d 模块存在 %d 条未解析边（--elf-lenient）' % (unresolved_modules, unresolved_edges))
    else:
        rec('FAIL', 'elf:closure', '%d 模块存在 %d 条未解析边: %s' % (unresolved_modules, unresolved_edges, '; '.join(sample)))

# ---- GKI exports ----
if a.exports_ref:
    if not os.path.isfile(a.exports_ref):
        rec('FAIL', 'gki:ref', '导出基线不存在: %s' % a.exports_ref)
    elif not a.symvers or not os.path.isfile(a.symvers):
        rec('SKIP', 'gki:exports', '缺少 Module.symvers，无法对齐')
    else:
        crc_re = re.compile(r'^(?:0x)?[0-9a-fA-F]{8,16}$')
        ref = {}
        with open(a.exports_ref, encoding='utf-8-sig', errors='replace') as f:
            for line in f:
                line = line.strip()
                if not line or line.startswith('#'):
                    continue
                parts = [p.strip() for p in line.split('\t') if p.strip()]
                if len(parts) < 2:
                    parts = line.split()
                crc = next((p for p in parts if crc_re.match(p)), None)
                sym = next((p for p in parts if p != crc and re.match(r'^[A-Za-z_][A-Za-z0-9_.]*$', p)), None)
                if crc and sym:
                    ref[sym] = crc.lower().removeprefix('0x')
        build = {}
        with open(a.symvers, encoding='utf-8', errors='replace') as f:
            for line in f:
                parts = line.rstrip('\n').split('\t')
                if len(parts) >= 2 and parts[1]:
                    build[parts[1].strip()] = parts[0].strip().lower().removeprefix('0x')
        missing = sorted(set(ref) - set(build))
        extra = sorted(set(build) - set(ref))
        crc_bad = sorted(s for s in (set(ref) & set(build)) if ref[s] != build[s])
        metrics['gki'] = {'ref': len(ref), 'build': len(build),
                          'missing': len(missing), 'extra': len(extra),
                          'crc_mismatch': len(crc_bad)}
        if len(ref) != a.expect_exports:
            rec('FAIL', 'gki:ref-count', '基线 %d != 期望 %d' % (len(ref), a.expect_exports))
        else:
            rec('PASS', 'gki:ref-count', '%d' % len(ref))
        if len(build) != a.expect_exports:
            rec('FAIL', 'gki:build-count', '构建导出 %d != 期望 %d' % (len(build), a.expect_exports))
        else:
            rec('PASS', 'gki:build-count', '%d' % len(build))
        if missing or extra:
            rec('FAIL', 'gki:symbol-set', '缺 %d / 多 %d（示例 %s）' % (
                len(missing), len(extra), ','.join((missing + extra)[:8])))
        else:
            rec('PASS', 'gki:symbol-set', '符号集合一致')
        if crc_bad:
            rec('FAIL', 'gki:crc', '%d 个 CRC 不一致: %s' % (len(crc_bad), ','.join(crc_bad[:8])))
        else:
            rec('PASS', 'gki:crc', 'CRC 全部一致')
else:
    rec('SKIP', 'gki:exports', '未提供 --exports-ref')

# ---- protected exports ----
if a.protected_header:
    if not os.path.isfile(a.protected_header):
        rec('FAIL', 'gki:protected', 'protected 头不存在: %s' % a.protected_header)
    else:
        names = set()
        with open(a.protected_header, encoding='utf-8', errors='replace') as f:
            for line in f:
                m = re.match(r'\s*#\s*define\s+([A-Za-z_][A-Za-z0-9_]*)', line)
                if m:
                    names.add(re.sub(r'^(__kstrtab_|__ksymtab_)', '', m.group(1)))
                    continue
                for q in re.findall(r'"([A-Za-z_][A-Za-z0-9_]*)"', line):
                    names.add(q)
        names = {n for n in names if not n.startswith('_GKI_')}
        metrics['protected'] = {'count': len(names)}
        if a.expect_protected is not None and len(names) != a.expect_protected:
            rec('FAIL', 'gki:protected-count', '%d != 期望 %d' % (len(names), a.expect_protected))
        elif a.symvers and os.path.isfile(a.symvers):
            build = set()
            with open(a.symvers, encoding='utf-8', errors='replace') as f:
                for line in f:
                    parts = line.rstrip('\n').split('\t')
                    if len(parts) >= 2:
                        build.add(parts[1].strip())
            absent = sorted(names - build)
            if absent:
                rec('FAIL', 'gki:protected-set', '%d 个 protected 符号未导出: %s' % (len(absent), ','.join(absent[:8])))
            else:
                rec('PASS', 'gki:protected-set', '%d 个 protected 符号均存在' % len(names))
        else:
            rec('SKIP', 'gki:protected-set', 'protected=%d（无 Module.symvers 交叉核验）' % len(names))
else:
    rec('SKIP', 'gki:protected', '未提供 --protected-header')

with open(a.results, 'a', encoding='utf-8') as f:
    for status, check, detail in rows:
        f.write('%s\t%s\t%s\n' % (status, check, detail))
with open(a.analysis, 'w', encoding='utf-8') as f:
    json.dump({'metrics': metrics}, f, ensure_ascii=False, indent=2)
    f.write('\n')
PY
PY_RC=$?
set -e

if [ "$PY_RC" -ne 0 ]; then
  record FAIL "analysis:runtime" "Python 分析器返回 rc=$PY_RC（见上方输出）"
fi

# ---------- 报告 ----------
FAIL_N=$(awk -F'\t' '$1=="FAIL"' "$RESULTS" | wc -l | tr -d ' ')
PASS_N=$(awk -F'\t' '$1=="PASS"' "$RESULTS" | wc -l | tr -d ' ')
WARN_N=$(awk -F'\t' '$1=="WARN"' "$RESULTS" | wc -l | tr -d ' ')
SKIP_N=$(awk -F'\t' '$1=="SKIP"' "$RESULTS" | wc -l | tr -d ' ')
if [ "$FAIL_N" -gt 0 ]; then OVERALL=FAIL; else OVERALL=PASS; fi

REPORT_TXT="$OUT_DIR/verify-report.txt"
{
  printf 'MZ21 offline verification report\n'
  printf 'generated_at: %s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)"
  printf 'build_dir: %s\n' "$BUILD_DIR"
  printf 'overall: %s\n' "$OVERALL"
  printf 'summary: PASS=%s FAIL=%s WARN=%s SKIP=%s\n\n' "$PASS_N" "$FAIL_N" "$WARN_N" "$SKIP_N"
  printf '%-4s  %-26s  %s\n' STATUS CHECK DETAIL
  awk -F'\t' '{printf "%-4s  %-26s  %s\n", $1, $2, $3}' "$RESULTS"
  printf '\nDEVICE: no device access was performed; this is offline evidence only.\n'
} > "$REPORT_TXT"

python3 -I -B - "$RESULTS" "$ANALYSIS" "$REPORT_TXT" "$OUT_DIR/verify-report.json" \
  "$OVERALL" "$DTB" <<'PY'
import json, os, sys, time
results, analysis, report_txt, out_json, overall, dtb = sys.argv[1:7]
checks = []
with open(results, encoding='utf-8') as f:
    for line in f:
        parts = line.rstrip('\n').split('\t', 2)
        if len(parts) == 3:
            checks.append({'status': parts[0], 'check': parts[1], 'detail': parts[2]})
metrics = {}
try:
    with open(analysis, encoding='utf-8') as f:
        metrics = json.load(f).get('metrics', {})
except Exception:
    pass
doc = {
    'schema': 'mz21-offline-verify/1',
    'schema_version': 1,
    'generated_at': time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime()),
    'overall': overall,
    'counts': {s: sum(1 for c in checks if c['status'] == s)
               for s in ('PASS', 'FAIL', 'WARN', 'SKIP')},
    'dtb': dtb,
    'metrics': metrics,
    'checks': checks,
    'device': 'STOP (offline evidence only; no device access)',
}
with open(out_json, 'w', encoding='utf-8') as f:
    json.dump(doc, f, ensure_ascii=False, indent=2)
    f.write('\n')
print('WROTE %s' % out_json)
PY

log "总体: $OVERALL（PASS=$PASS_N FAIL=$FAIL_N WARN=$WARN_N SKIP=$SKIP_N）"
log "文本报告: $REPORT_TXT"
log "机器报告: $OUT_DIR/verify-report.json"
[ "$FAIL_N" -eq 0 ] || exit 1
exit 0
