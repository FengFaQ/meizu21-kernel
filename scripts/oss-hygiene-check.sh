#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
#
# oss-hygiene-check.sh — 开源前自动化体检（草案 / draft）
#
# 检查项
#   * 个人路径：/home/<user>、/Users/<user>、/mnt/<drive>/、C:\Users\...
#   * 隐私串：IMEI 样 15 位数字、MAC、serialno=、androidboot.serialno、邮箱
#   * 敏感材料：私钥块、云访问密钥、keystore
#   * 大体积文件：超过 --max-bytes（默认 20 MiB）
#   * 受限二进制：.ext4/.img/.bin/.mbn/.elf/.ko/.tar.zst/.pem/.key 等
#   * 许可证：LICENSE/COPYING 存在、README 存在、每个 scripts/*.sh 有 SPDX
#
# 用法
#   ./scripts/oss-hygiene-check.sh [--root DIR] [--out-dir DIR]
#       [--max-bytes N] [--allow-file FILE] [--no-fail] [--self-test]
#
# 输出
#   <out-dir>/hygiene-report.txt
#   <out-dir>/hygiene-report.json
#
# 退出码
#   0 无阻断项；1 存在阻断项；2 用法/环境错误。
set -euo pipefail

PROG=${0##*/}
die() { printf '[hygiene][error] %s\n' "$*" >&2; exit 2; }
log() { printf '[hygiene] %s\n' "$*"; }

ROOT="."
OUT_DIR=""
MAX_BYTES=20971520
ALLOW_FILE=""
NO_FAIL=0
SELFTEST=0
TMPBASE="${TMPDIR:-/tmp}"

while [ $# -gt 0 ]; do
  case "$1" in
    --root)       ROOT=${2:-}; shift 2 ;;
    --out-dir)    OUT_DIR=${2:-}; shift 2 ;;
    --max-bytes)  MAX_BYTES=${2:-}; shift 2 ;;
    --allow-file) ALLOW_FILE=${2:-}; shift 2 ;;
    --tmpdir)     TMPBASE=${2:-}; shift 2 ;;
    --no-fail)    NO_FAIL=1; shift ;;
    --self-test)  SELFTEST=1; shift ;;
    -h|--help)    sed -n '2,30p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) die "未知参数: $1（使用 --help）" ;;
  esac
done

[ -d "$ROOT" ] || die "根目录不存在: $ROOT"
ROOT=$(cd "$ROOT" && pwd -P)
case "$MAX_BYTES" in ''|*[!0-9]*) die "--max-bytes 必须是整数" ;; esac
if [ -n "$OUT_DIR" ]; then
  mkdir -p "$OUT_DIR" || die "无法创建输出目录: $OUT_DIR"
  OUT_DIR=$(cd "$OUT_DIR" && pwd -P)
else
  OUT_DIR="$TMPBASE/hygiene-report-$(date +%Y%m%dT%H%M%S)"
  mkdir -p "$OUT_DIR"
fi

WORK=$(mktemp -d "$TMPBASE/hygiene.XXXXXX") || die "无法创建临时目录"
cleanup() { rm -rf -- "$WORK" 2>/dev/null || true; }
trap cleanup EXIT

FIND_EXCLUDES=( -name .git -o -name node_modules -o -name build -o -name out -o -name tmp -o -name .venv -o -name __pycache__ )
SELF_REL="scripts/$PROG"
ALLOW_ARGS=()
if [ -n "$ALLOW_FILE" ] && [ -f "$ALLOW_FILE" ]; then
  ALLOW_ARGS=( -vEf "$ALLOW_FILE" )
fi

scan_pattern() {
  # $1 = category, $2 = ERE, $3 = severity note
  local cat=$1 pat=$2 note=$3 out="$WORK/cat_$1.txt"
  : > "$out"
  if grep -rInE --binary-files=without-match --exclude-dir=.git --exclude-dir=node_modules \
        --exclude-dir=build --exclude-dir=out --exclude-dir=tmp --exclude-dir=__pycache__ \
        --exclude="$SELF_REL" --exclude="$PROG" --exclude="$(basename "$ALLOW_FILE" 2>/dev/null || true)" \
        -- "$pat" "$ROOT" 2>/dev/null > "$WORK/raw_$cat.txt"; then
    if [ "${#ALLOW_ARGS[@]}" -gt 0 ]; then
      grep "${ALLOW_ARGS[@]}" "$WORK/raw_$cat.txt" > "$out" 2>/dev/null || true
    else
      cat "$WORK/raw_$cat.txt" > "$out"
    fi
  fi
  # 去掉本报告目录自身的命中
  case "$OUT_DIR/" in "$ROOT"/*) grep -vF "$OUT_DIR/" "$out" > "$out.f" 2>/dev/null || true; mv -f "$out.f" "$out" ;; esac
  local n; n=$(wc -l < "$out" | tr -d ' ')
  log "$cat: $n 处"
}

log "扫描根目录: $ROOT"
log "报告目录:   $OUT_DIR"

scan_pattern personal_paths '(/home/[A-Za-z0-9._-]+|/Users/[A-Za-z0-9._-]+|/mnt/[A-Za-z]/|[A-Za-z]:[\\/](Users|Documents|Desktop)|/run/media/[^/]+/)' '个人/本机绝对路径'
scan_pattern privacy_imei_mac '(androidboot[.]serialno|ro[.]serialno|serialno=|\b([0-9A-Fa-f]{2}:){5}[0-9A-Fa-f]{2}\b|\b[0-9]{15}\b)' '设备标识或序列号'
scan_pattern privacy_email '[A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+\.[A-Za-z]{2,}' '邮箱地址'
scan_pattern secrets '-----BEGIN (RSA |EC |OPENSSH |DSA )?PRIVATE KEY-----|AKIA[0-9A-Z]{16}|ghp_[A-Za-z0-9]{36}' '私钥或云凭证'

# ---- 大文件与受限类型 ----
: > "$WORK/large_files.txt"
: > "$WORK/restricted_files.txt"
while IFS= read -r -d '' f; do
  rel=${f#"$ROOT"/}
  bytes=$(stat -c %s -- "$f" 2>/dev/null || echo 0)
  if [ "$bytes" -gt "$MAX_BYTES" ]; then
    printf '%s\t%s\n' "$rel" "$bytes" >> "$WORK/large_files.txt"
  fi
  case "$rel" in
    *.ext4|*.img|*.bin|*.mbn|*.elf|*.ko|*.simg|*.sparse|*.tar|*.tar.gz|*.tgz|*.tar.zst|*.zst|*.7z|*.zip|*.pem|*.key|*.p12|*.pfx|*.jks|*.keystore)
      printf '%s\t%s\n' "$rel" "$bytes" >> "$WORK/restricted_files.txt" ;;
  esac
done < <(find "$ROOT" \( -type d \( "${FIND_EXCLUDES[@]}" \) -prune \) -o -type f -print0)

# 显式放行的文本数据（.raw 符号表）不计入受限；.pem 公开验证锚需人工确认
log "large_files: $(wc -l < "$WORK/large_files.txt" | tr -d ' ') 处"
log "restricted_files: $(wc -l < "$WORK/restricted_files.txt" | tr -d ' ') 处"

# ---- 许可证与 SPDX ----
: > "$WORK/license_findings.txt"
LICENSE_FOUND=0
for n in LICENSE LICENSE.md LICENSE.txt COPYING COPYING.md COPYING.txt LICENCE; do
  if [ -f "$ROOT/$n" ]; then LICENSE_FOUND=1; break; fi
done
if [ "$LICENSE_FOUND" -eq 0 ]; then
  printf 'LICENSE\tmissing\n' >> "$WORK/license_findings.txt"
fi
[ -f "$ROOT/README.md" ] || printf 'README.md\tmissing\n' >> "$WORK/license_findings.txt"
if [ -d "$ROOT/scripts" ]; then
  while IFS= read -r -d '' s; do
    if ! grep -q 'SPDX-License-Identifier' "$s" 2>/dev/null; then
      printf '%s\tno-spdx\n' "${s#"$ROOT"/}" >> "$WORK/license_findings.txt"
    fi
  done < <(find "$ROOT/scripts" -type f -name '*.sh' -print0)
fi
log "license_findings: $(wc -l < "$WORK/license_findings.txt" | tr -d ' ') 处"

# ---- 汇总 ----
python3 -I -B - "$WORK" "$OUT_DIR" "$ROOT" "$MAX_BYTES" <<'PY'
import json, os, sys, time
work, out_dir, root, max_bytes = sys.argv[1:5]

def read_lines(name):
    p = os.path.join(work, name)
    if not os.path.isfile(p):
        return []
    with open(p, encoding='utf-8', errors='replace') as f:
        return [ln.rstrip('\n') for ln in f if ln.strip()]

def parse_hits(name, kind):
    rows = []
    for ln in read_lines(name):
        parts = ln.split(':', 2)
        path = parts[0]
        line = parts[1] if len(parts) > 1 else ''
        note = kind
        if kind == 'content' and len(parts) > 2:
            note = parts[2][:160]
        rows.append({'path': os.path.relpath(path, root), 'line': line, 'note': note})
    return rows

def parse_pairs(name):
    rows = []
    for ln in read_lines(name):
        parts = ln.split('\t', 1)
        rows.append({'path': parts[0], 'note': parts[1] if len(parts) > 1 else ''})
    return rows

cats = {}
cats['personal_paths'] = {'severity': 'FAIL', 'findings': parse_hits('cat_personal_paths.txt', 'content')}
cats['privacy_imei_mac'] = {'severity': 'FAIL', 'findings': parse_hits('cat_privacy_imei_mac.txt', 'location')}
cats['privacy_email'] = {'severity': 'WARN', 'findings': parse_hits('cat_privacy_email.txt', 'content')}
cats['secrets'] = {'severity': 'FAIL', 'findings': parse_hits('cat_secrets.txt', 'location')}
cats['large_files'] = {'severity': 'WARN', 'findings': parse_pairs('large_files.txt')}
cats['restricted_files'] = {'severity': 'FAIL', 'findings': parse_pairs('restricted_files.txt')}
cats['license'] = {'severity': 'FAIL', 'findings': parse_pairs('license_findings.txt')}

fails = sum(len(v['findings']) for v in cats.values() if v['severity'] == 'FAIL')
warns = sum(len(v['findings']) for v in cats.values() if v['severity'] == 'WARN')
doc = {
    'schema': 'mz21-oss-hygiene/1',
    'schema_version': 1,
    'generated_at': time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime()),
    'root': root,
    'max_bytes': int(max_bytes),
    'overall': 'FAIL' if fails else 'PASS',
    'fail_count': fails,
    'warn_count': warns,
    'categories': cats,
}
with open(os.path.join(out_dir, 'hygiene-report.json'), 'w', encoding='utf-8') as f:
    json.dump(doc, f, ensure_ascii=False, indent=2)
    f.write('\n')

lines = []
lines.append('MZ21 OSS hygiene report')
lines.append('generated_at: %s' % doc['generated_at'])
lines.append('root: %s' % root)
lines.append('overall: %s (FAIL=%d WARN=%d)' % (doc['overall'], fails, warns))
lines.append('')
for name, v in cats.items():
    lines.append('[%s] %s: %d' % (v['severity'], name, len(v['findings'])))
    for f in v['findings'][:40]:
        lines.append('  - %s%s  %s' % (f['path'],
                     (':' + f['line']) if f.get('line') else '',
                     f.get('note', '')))
    if len(v['findings']) > 40:
        lines.append('  ... 其余 %d 条见 JSON' % (len(v['findings']) - 40))
    lines.append('')
with open(os.path.join(out_dir, 'hygiene-report.txt'), 'w', encoding='utf-8') as f:
    f.write('\n'.join(lines) + '\n')
print('HYGIENE overall=%s FAIL=%d WARN=%d' % (doc['overall'], fails, warns))
print('REPORT %s' % os.path.join(out_dir, 'hygiene-report.txt'))
print('JSON   %s' % os.path.join(out_dir, 'hygiene-report.json'))
PY

# ---- 自测 ----
if [ "$SELFTEST" -eq 1 ]; then
  log "运行自测（在临时夹具中植入违规项）"
  FX=$(mktemp -d "$WORK/fixture.XXXXXX") || die "无法创建自测夹具"
  mkdir -p "$FX/scripts" "$FX/docs"
  printf 'SPDX-License-Identifier: GPL-2.0-only\n' > "$FX/scripts/good.sh"
  printf '#!/bin/sh\n' > "$FX/scripts/no-spdx.sh"
  printf 'see /home/alice/private/project\n' > "$FX/docs/path.txt"
  printf 'mac 00:11:22:33:44:55 imei 123456789012345\n' > "$FX/docs/pii.txt"
  printf -- '-----BEGIN OPENSSH PRIVATE KEY-----\nAAAA\n' > "$FX/key.pem"
  printf 'license\n' > "$FX/LICENSE"
  printf '# readme\n' > "$FX/README.md"
  truncate -s $((MAX_BYTES + 1)) "$FX/huge.dat"
  printf 'x' > "$FX/boot.img"
  mkdir -p "$FX/.git"
  printf '/home/someone/in/git\n' > "$FX/.git/should-be-ignored.txt"

  SELFTEST_OUT="$WORK/selftest-report"
  mkdir -p "$SELFTEST_OUT"
  OSS_HYGIENE_CHILD=1 bash "$0" --root "$FX" --out-dir "$SELFTEST_OUT" --max-bytes "$MAX_BYTES" --no-fail >/dev/null 2>&1 || true
  if python3 -I -B - "$SELFTEST_OUT/hygiene-report.json" <<'PY'
import json, sys
p = sys.argv[1]
d = json.load(open(p, encoding='utf-8'))
c = d['categories']
checks = [
    ('personal_paths', 1),
    ('privacy_imei_mac', 1),
    ('secrets', 1),
    ('large_files', 1),
    ('restricted_files', 1),
    ('license', 1),  # no-spdx.sh 命中
]
ok = True
for name, minimum in checks:
    n = len(c[name]['findings'])
    print('SELFTEST %-20s findings=%d (>=%d) %s' % (name, n, minimum, 'OK' if n >= minimum else 'FAIL'))
    ok = ok and n >= minimum
# .git 必须被忽略
if any('.git' in f['path'] for f in c['personal_paths']['findings']):
    print('SELFTEST git-ignore      FAIL')
    ok = False
else:
    print('SELFTEST git-ignore      OK')
sys.exit(0 if ok else 1)
PY
  then
    log "SELFTEST PASS"
    rm -rf -- "$FX"
  else
    log "SELFTEST FAIL"
    rm -rf -- "$FX"
    exit 1
  fi
fi

FAILS=$(python3 -I -B -c "import json,sys;print(json.load(open(sys.argv[1],encoding='utf-8'))['fail_count'])" "$OUT_DIR/hygiene-report.json")
if [ "$FAILS" -gt 0 ] && [ "$NO_FAIL" -eq 0 ]; then
  exit 1
fi
exit 0
