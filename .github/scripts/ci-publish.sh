#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
#
# ci-publish.sh — 把 CI 产物与日志提交回本仓库的 ci-artifacts 分支，
# 供仓库维护者（无需 token）git fetch 后读取，避免依赖 GitHub artifact API。
#
# 用法：
#   ci-publish.sh <artifact-dir> <workflow-name> <run-id> <conclusion>
#
# 行为：
#   - 将 <artifact-dir> 下所有文件收集到 ci-artifacts/<workflow-name>/<run-id>-<conclusion>/
#   - 浅克隆/增量更新 ci-artifacts 分支，追加后强制推送
#   - 若 <artifact-dir> 不存在或为空，则只写一个 status 说明文件
#
# 依赖：git、以及 GITHUB_TOKEN 或已配置的 push 凭据。
#   Actions 默认在 checkout 时用 GITHUB_TOKEN 授权 push（permissions.contents: write）。
set -euo pipefail

SRC=${1:?用法: ci-publish.sh <artifact-dir> <workflow> <run-id> <conclusion>}
WF=${2:?缺 workflow 名}
RUN_ID=${3:?缺 run-id}
CONCLUSION=${4:?缺 conclusion}

log() { printf '[ci-publish] %s\n' "$*"; }

# 源目录标准化（允许不存在）
SRC=$(CDPATH= cd -- "$(dirname -- "$SRC")" 2>/dev/null && pwd -P)/$(basename -- "$SRC")
DEST="ci-artifacts/$WF/$RUN_ID-$CONCLUSION"

# 目标分支
BRANCH=ci-artifacts

WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

# 1) 准备待提交内容
mkdir -p "$WORK/pkg/$DEST"

# 跳过超大文件（GitHub 单文件 100MB 限制；留占位说明）
MAX_BYTES=$((50 * 1024 * 1024))

if [ -d "$SRC" ] && [ -n "$(find "$SRC" -type f 2>/dev/null | head -1 || true)" ]; then
  while IFS= read -r f; do
    rel="${f#$SRC/}"
    sz=$(stat -c %s "$f" 2>/dev/null || echo 0)
    if [ "$sz" -gt "$MAX_BYTES" ]; then
      echo "跳过超大文件(${sz} 字节): $rel" >> "$WORK/pkg/$DEST/SKIPPED-LARGE-FILES.txt"
    else
      mkdir -p "$WORK/pkg/$DEST/$(dirname "$rel")"
      cp -f "$f" "$WORK/pkg/$DEST/$rel" 2>/dev/null || true
    fi
  done < <(find "$SRC" -type f)
  log "收集产物: $(find "$SRC" -type f | wc -l) 个文件 -> $DEST"
else
  log "无产物，写入空状态标记"
fi

# 状态文件（总是写入）
{
  echo "workflow: $WF"
  echo "run_id: $RUN_ID"
  echo "conclusion: $CONCLUSION"
  echo "sha: ${GITHUB_SHA:-unknown}"
  echo "time: $(date -u +%Y-%m-%dT%H:%M:%SZ)"
  echo "files: $(find "$SRC" -type f 2>/dev/null | wc -l)"
} > "$WORK/pkg/$DEST/STATUS.txt"

# 2) 克隆/更新 ci-artifacts 分支
git config --global user.name  "${GIT_AUTHOR_NAME:-CI}"
git config --global user.email "${GIT_AUTHOR_EMAIL:-ci@users.noreply.github.com}"

if git clone --depth 1 --branch "$BRANCH" \
     "https://x-access-token:${GITHUB_TOKEN}@github.com/${GITHUB_REPOSITORY}.git" \
     "$WORK/repo" 2>/dev/null; then
  log "克隆现有 $BRANCH 分支"
else
  log "分支 $BRANCH 不存在，创建空分支"
  git clone --depth 1 "https://x-access-token:${GITHUB_TOKEN}@github.com/${GITHUB_REPOSITORY}.git" "$WORK/repo"
  git -C "$WORK/repo" checkout --orphan "$BRANCH"
  git -C "$WORK/repo" rm -rf . >/dev/null 2>&1 || true
fi

# 3) 合并产物并提交
mkdir -p "$WORK/repo/$DEST"
cp -a "$WORK/pkg/$DEST/." "$WORK/repo/$DEST/" 2>/dev/null || true
git -C "$WORK/repo" add -A
if git -C "$WORK/repo" diff --cached --quiet; then
  log "无变化，跳过提交"
else
  git -C "$WORK/repo" commit -m "ci(${WF}): run ${RUN_ID} ${CONCLUSION}" --no-gpg-sign \
    || log "提交为空（可能无变化）"
  git -C "$WORK/repo" push origin "$BRANCH" --force
  log "已推送 $DEST 到 $BRANCH"
fi

# 4) 输出摘要
echo "::group::ci-publish 摘要"
echo "分支: $BRANCH"
echo "路径: $DEST"
# 用变量缓冲后再截断，避免 `head` 提前关闭管道使 find/sed 收到 SIGPIPE，
# 而 `set -o pipefail` 又把该信号转为非零退出，导致「push 已成功但 step 仍报 failure」。
mapfile -t _files < <(find "$WORK/repo/$DEST" -type f 2>/dev/null | sed 's#^#  #')
for _f in "${_files[@]:0:50}"; do
  printf '%s\n' "$_f"
done
[ "${#_files[@]}" -gt 50 ] && echo "  ...(共 ${#_files[@]} 个文件，仅显示前 50)"
echo "::endgroup::"
