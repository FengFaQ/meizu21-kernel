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

REMOTE_URL="https://x-access-token:${GITHUB_TOKEN}@github.com/${GITHUB_REPOSITORY}.git"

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
     "$REMOTE_URL" \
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
# 并发发布说明：01/02/03/04 四条链、以及同一条链的多个 job（如 03 的 12.6 与
# 12.7 两个 job）可能同时结束并都想写 ci-artifacts 分支。
# 每个 job 都是 --depth 1 克隆，本地 ref 停在自己克隆时刻的 tip。若另一个 job
# 在这期间先推成功，再用裸 --force 推会被 GitHub 的 ref lock 拒绝：
#   ! [remote rejected] ci-artifacts -> ci-artifacts
#   (cannot lock ref 'refs/heads/ci-artifacts': is at <A> but expected <B>)
# 这是 run 47583201717 失败的原因（编译与打包本身全部成功）。
# 但更隐蔽的是：ref lock 只在「几乎同时」时触发；若后到者稍晚一点推，
# 裸 --force 会**直接覆盖**先到者的提交，push 退出码 0、无任何报错，
# 先到者那一整目录的产物静默消失（实测 run 47586563807 / 47591013833 的
# 03-dtb/ 目录均为 404）。因此本脚本已改用普通 push，见下方 push 循环内注释。
# 对策：push 失败 → fetch 最新远端 tip（--depth 1，与本地无 merge-base，不能 rebase）
# → reset --hard 到该 tip → 重新写入产物并提交 → 再推；最多 5 次。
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
    # 关键：先把本地基底对齐到远端最新 tip，再用**普通 push**（不用 --force）。
    #
    # 为什么不用 --force —— 这是 03-dtb 目录丢失的根因：
    #   --force 是「无条件覆盖」，只要推上去就算成功、绝不报错。同 run 的两个
    #   job（03-dtb 与 03-dtb-12.7）几乎同时发布时，后到者会静默把先到者已经
    #   推上去的目录树覆盖掉：push 退出码 0，下面的重试逻辑永远不触发，产物
    #   彻底丢失且没有任何日志痕迹。实测证据：run 47586563807 的
    #   03-dtb/47586563807-success 与 run 47591013833 的
    #   03-dtb/47591013833-success 都是 404，而 03-dtb-12.7/ 下同名目录都在；
    #   两个 job 日志里都没有出现过 "push 重试"，印证「覆盖发生在 push 成功时」。
    #   遗失的 12.6 产物仍可从 ci-artifacts 历史提交 bf31e2e 取回。
    #
    # 为什么普通 push 就够：
    #   每次重试我们都 reset --hard 到远端最新 tip，然后在其上新增一个提交，
    #   所以新 tip 一定是远端 tip 的直接后继（fast-forward），根本不需要 force。
    #   一旦远端又被别人推进，普通 push 会以 "fetch first / non-fast-forward"
    #   明确失败，进入重试分支，绝无静默覆盖的可能。
    if git -C "$WORK/repo" push origin "$BRANCH" 2>"$WORK/push.err"; then
      PUSH_OK=1
      break
    fi
    log "push 重试 ${attempt}/5（远端 $BRANCH 被其它 run 推进，改用最新 tip 重放）"
    grep -E 'remote rejected|cannot lock ref|failed to push|fetch first|non-fast-forward|stale info' "$WORK/push.err" >&2 || true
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

  # 推成功后必须验证：目录真的在远端最新 tip 上。
  # 这是对「静默覆盖」的兜底——如果将来又退化成覆盖式推送，这里会立刻报错，
  # 而不是像 03-dtb 那样安安静静地 404、几小时后才被人发现。
  git -C "$WORK/repo" fetch --depth=1 origin "$BRANCH" >/dev/null 2>&1 || true
  if git -C "$WORK/repo" cat-file -e "FETCH_HEAD:$DEST" 2>/dev/null; then
    log "已推送 $DEST 到 $BRANCH（远端 tip 校验通过）"
  else
    echo "::error::推送后校验失败：$BRANCH 的最新 tip 上找不到 $DEST（可能被并发 run 覆盖）"
    exit 1
  fi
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
