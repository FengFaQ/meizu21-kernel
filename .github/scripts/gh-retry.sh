#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
#
# gh-retry — 带镜像回退的 GitHub 克隆/下载辅助脚本（供 Actions runner 使用）。
#
# 依次尝试：直接访问 → gh-proxy.org → gh-proxy.com，任一高优先级镜像失败后
# 落到下一个。GitHub 原生 HTTPS 拉取时回退走全量归档（不支持增量 fetch，
# 但内核/恢复源一次性拉取本就接近全量，CI 中可接受）。
#
# 用法：
#   gh-retry git  <dir> <owner/repo> [extra git clone 参数…]
#   gh-retry file <url> <dest>
#
# 环境变量（可选）：
#   GH_MIRRORS      自定义镜像前缀列表，空格分隔；置空字符串即完全不使用镜像
#   GIT_DEPTH       浅克隆深度，默认 1（可设为 full 取消）
#   GH_RETRIES      每个地址的重试次数，默认 3
set -euo pipefail

GH_MIRRORS=${GH_MIRRORS-https://gh-proxy.org/https://github.com/ https://gh-proxy.com/https://github.com/}
GIT_DEPTH=${GIT_DEPTH-1}
GH_RETRIES=${GH_RETRIES-3}

log()  { printf '[gh-retry] %s\n' "$*"; }
die()  { printf '[gh-retry][error] %s\n' "$*" >&2; exit 1; }

retry() {
  local i=1
  while ! "$@"; do
    if [ "$i" -ge "$GH_RETRIES" ]; then
      return 1
    fi
    log "重试 $i/$GH_RETRIES: $*"
    i=$((i + 1))
    sleep $((i * 3))
  done
}

fetch_and_extract() {
  local url=$1 dir=$2
  shift 2
  local tar="$RUNNER_TEMP/gh-retry-$$.tar.gz"
  log "download $url"
  retry curl -fsSL --retry 3 --retry-delay 3 --connect-timeout 20 -o "$tar" "$url" || return 1
  mkdir -p "$dir.parent"
  rm -rf "$dir.parent/gh-extract-$$"
  mkdir -p "$dir.parent/gh-extract-$$"
  retry tar -xzf "$tar" -C "$dir.parent/gh-extract-$$" || { rm -f "$tar"; return 1; }
  rm -f "$tar"
  local first
  first=$(find "$dir.parent/gh-extract-$$" -mindepth 1 -maxdepth 1 | head -n 1)
  [ -n "$first" ] || return 1
  rm -rf "$dir"
  mv "$first" "$dir"
  rm -rf "$dir.parent/gh-extract-$$"
}

cmd_git() {
  local dir=$1 repo=$2
  shift 2
  local depth_args=()
  if [ "$GIT_DEPTH" != "full" ]; then
    depth_args=(--depth "$GIT_DEPTH")
  fi
  mkdir -p "$(dirname "$dir")"

  # 1) 原生 GitHub（git 协议，支持浅克隆）
  log "git clone https://github.com/$repo -> $dir"
  if retry git clone "${depth_args[@]}" "$@" "https://github.com/$repo.git" "$dir"; then
    return 0
  fi
  rm -rf "$dir"

  # 2) 镜像（git 协议）
  local m
  for m in $GH_MIRRORS; do
    log "git clone ${m}${repo} -> $dir"
    if retry git clone "${depth_args[@]}" "$@" "${m}${repo}" "$dir"; then
      return 0
    fi
    rm -rf "$dir"
  done

  # 3) 全量归档（tar.gz），仅支持分支名/标签
  local rev="" failed=0
  while [ $# -gt 0 ]; do
    case "$1" in
      -b|--branch) rev=$2; shift 2 ;;
      *) shift ;;
    esac
  done
  local ref=${rev:-HEAD}
  for m in "" $GH_MIRRORS; do
    local base=""
    if [ -n "$m" ]; then base=$m; else base="https://github.com/"; fi
    if fetch_and_extract "${base}${repo}/archive/${ref}.tar.gz" "$dir"; then
      return 0
    fi
    failed=1
  done
  [ "$failed" = 1 ] && die "所有下载地址均失败: $repo ($ref)"
}

cmd_file() {
  local url=$1 dest=$2
  local m
  mkdir -p "$(dirname "$dest")"
  if retry curl -fsSL --retry 3 --connect-timeout 20 -o "$dest" "$url"; then
    return 0
  fi
  for m in $GH_MIRRORS; do
    case "$url" in
      https://github.com/*|https://raw.githubusercontent.com/*|https://api.github.com/*|https://objects.githubusercontent.com/*)
        log "download ${m}${url}"
        if retry curl -fsSL --retry 3 --connect-timeout 20 -o "$dest" "${m}${url}"; then
          return 0
        fi
        ;;
    esac
  done
  die "下载失败: $url"
}

# 仅当作为脚本直接执行时才进入主入口；被 `source`/`. ` 加载时只提供函数定义，
# 不解析参数（避免 source 时 $1 为空而误报「未知子命令」）。
# 同时提供 `gh-retry` 包装函数：source 语境下工作流以 `gh-retry git|file …`
# 调用（历史上曾报 command not found），转发到 cmd_git/cmd_file。
gh-retry() {
  case "${1:-}" in
    git)  shift; [ $# -ge 2 ] || die "用法: gh-retry git <dir> <owner/repo> [参数…]"; cmd_git "$@" ;;
    file) shift; [ $# -eq 2 ] || die "用法: gh-retry file <url> <dest>"; cmd_file "$@" ;;
    *) die "未知子命令: ${1:-（空）}；用法: gh-retry git|file …" ;;
  esac
}

if [[ "${BASH_SOURCE[0]}" == "${0}" ]]; then
  gh-retry "$@"
fi
