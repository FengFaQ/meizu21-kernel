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
#
# 并发发布说明：01/02/03/04 四条链可能同时结束并都想写 ci-artifacts 分支。
# 每个 job 都是 --depth 1 克隆，本地 ref 停在自己克隆时刻的 tip；若另一个 job
# 在这期间先推成功，再用 --force 推就会被 GitHub 的 ref lock 拒绝：
#   ! [remote rejected] ci-artifacts -> ci-artifacts
#   (cannot lock ref 'refs/heads/ci-artifacts': is at <A> but expected <B>)
# 这是 run 47583201717 失败的原因（编译与打包本身全部成功）。
# 对策：push 失败 → fetch 最新远端 tip（--depth 1，与本地无 merge-base，不能 rebase）
# → reset --hard 到该 tip → 重新写入产物并提交 → 再推；最多 5 次。
# 保留 --force 是必要的：浅克隆下本地历史与远端不一定快进，普通 push 更容易被拒。
MERGE_MSG="ci(${WF}): run ${RUN_ID} ${CONCLUSION}"

stage_and_commit() {
  mkdir -p "$WORK/repo/$DEST"
  cp -a "$WORK/pkg/$DEST/." "$WORK/repo/$DEST/" 2>/dev/null || true
  git -C "$WORK/repo" add -A
  if git -C "$WORK/repo" diff --cached --quiet; then
    log "无变化，跳过提交"
    return 1
  fi
  git -C "$WORK/repo" commit -m "$MERGE_MSG" --no-gpg-sign \
    || log "提交为空（可能无变化）"
  return 0
}

if stage_and_commit; then
  PUSH_OK=0
  for attempt in 1 2 3 4 5; do
    if git -C "$WORK/repo" push origin "$BRANCH" --force 2>"$WORK/push.err"; then
      PUSH_OK=1
      break
    fi
    log "push 重试 ${attempt}/5（远端 $BRANCH 被其它 run 推进，改用最新 tip 重放）"
    grep -E 'remote rejected|cannot lock ref|failed to push' "$WORK/push.err" >&2 || true
    sleep $((attempt * 3))
    # 取最新远端 tip，把基底换成它后重新写入产物（浅克隆没有 merge-base，
    # 所以不做 rebase：直接 reset --hard 到 FETCH_HEAD 再重新 stage 一次）
    if git -C "$WORK/repo" fetch --depth=1 origin "$BRANCH"; then
      git -C "$WORK/repo" reset --hard FETCH_HEAD
      stage_and_commit || log "产物已存在于最新历史，无需再次提交"
    fi
  done
  if [ "$PUSH_OK" -ne 1 ]; then
    echo "::error::ci-publish 重试 5 次仍无法推送到 $BRANCH（最后一次 stderr 见上）"
    cat "$WORK/push.err" >&2 || true
    exit 1
  fi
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
