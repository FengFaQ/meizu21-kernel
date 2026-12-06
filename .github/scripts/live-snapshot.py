#!/usr/bin/env python3
"""把一次资源快照 PUT 到 ci-live 分支（周期外推用）。

为什么要有这个脚本
------------------
04 链的两次失败都是 runner 被硬杀：Actions 日志 blob 直接 BlobNotFound、
ci-artifacts 目录不存在（连 STATUS.txt 都没有）。挂在末尾的
`if: always()` 收集步骤在那种情况下根本不会执行。
所以唯一的办法是**在构建过程中**把证据周期性推出 runner。

用法
----
    live-snapshot.py <snapshot_file> <HHMMSS>

环境变量（Actions 自动注入，无需在 workflow 里声明）
    GITHUB_REPOSITORY   owner/repo
    GITHUB_RUN_ID       当前 run id
    GITHUB_SHA          当前 head sha（首次创建 ci-live 分支时作起点）
    GITHUB_TOKEN        需要 contents:write

设计
----
- 用 REST contents API，而不是 git clone：每次 PUT 约 1 秒 / 4 KB，
  比 `ci-publish.sh`（每次 --depth 1 clone）低一个数量级。
- 每次写成**新文件名**（`snap-<HHMMSS>.txt`），不做读-改-写，
  天然避免并发冲突，也自带时间戳。
  注意：contents API 对**已存在**的路径要求带 `sha`，否则 422；
  所以文件名必须带秒（只到分钟的话，5 分钟一次的两次外推会撞名）。
- 首次运行时 ci-live 分支不存在 → PUT 返回 404 → 以 GITHUB_SHA 建分支再重试一次。
- **任何失败都不抛异常**（main 里 try/except 兜住并 exit 0），
  因为这是纯诊断步骤，绝不能让它影响构建。
"""

import base64
import json
import os
import sys
import urllib.error
import urllib.request

BRANCH = "ci-live"
# 允许覆盖 API 根（自建 GHES / 本地桩服务验证）。默认 api.github.com。
API = os.environ.get("LIVE_SNAPSHOT_API", "https://api.github.com").rstrip("/")


def _headers(token):
    return {
        "Authorization": "Bearer " + token,
        "Accept": "application/vnd.github+json",
        "User-Agent": "recovery-live-snapshot",
        "Content-Type": "application/json",
    }


def _request(url, payload, token, method):
    body = json.dumps(payload).encode("utf-8") if payload is not None else None
    req = urllib.request.Request(url, data=body, method=method, headers=_headers(token))
    return urllib.request.urlopen(req, timeout=20)


def put_snapshot(repo, runid, token, hhmm, blob):
    """返回 (status, note)。status 为 0 表示失败但已被吞掉。"""
    path = "04-live/%s/snap-%s.txt" % (runid, hhmm)
    url = "%s/repos/%s/contents/%s" % (API, repo, path)
    payload = {
        "message": "snap %s %s" % (runid, hhmm),
        "content": blob,
        "branch": BRANCH,
    }
    try:
        r = _request(url, payload, token, "PUT")
        return (getattr(r, "status", 200), "ok")
    except urllib.error.HTTPError as e:
        if e.code != 404:
            return (0, "HTTP %d" % e.code)
    except Exception as e:  # 网络/超时等
        return (0, "error %s" % type(e).__name__)

    # 404 = 分支还不存在：用当前 sha 建分支，再重试一次
    sha = os.environ.get("GITHUB_SHA", "")
    if not sha:
        return (0, "no GITHUB_SHA for branch bootstrap")
    try:
        _request(
            "%s/repos/%s/git/refs" % (API, repo),
            {"ref": "refs/heads/" + BRANCH, "sha": sha},
            token,
            "POST",
        )
    except Exception:
        # 可能已经被别的并发 run 建好了，忽略继续重试
        pass
    try:
        r = _request(url, payload, token, "PUT")
        return (getattr(r, "status", 200), "ok-after-bootstrap")
    except urllib.error.HTTPError as e:
        return (0, "retry HTTP %d" % e.code)
    except Exception as e:
        return (0, "retry error %s" % type(e).__name__)


def main(argv):
    if len(argv) < 3:
        sys.stderr.write("usage: live-snapshot.py <snapshot_file> <HHMMSS>\n")
        return 2
    snap_path, hhmm = argv[1], argv[2]
    repo = os.environ.get("GITHUB_REPOSITORY", "")
    runid = os.environ.get("GITHUB_RUN_ID", "")
    token = os.environ.get("GITHUB_TOKEN", "")
    if not (repo and runid and token):
        sys.stderr.write("[live-snapshot] 缺少 GITHUB_REPOSITORY/RUN_ID/TOKEN，跳过\n")
        return 0
    try:
        raw = open(snap_path, "rb").read()
    except OSError as e:
        sys.stderr.write("[live-snapshot] 读不到快照 %s: %s\n" % (snap_path, e))
        return 0
    blob = base64.b64encode(raw).decode("ascii")
    status, note = put_snapshot(repo, runid, token, hhmm, blob)
    sys.stderr.write(
        "[live-snapshot] %s/%s snap-%s.txt %d B -> %s (%s)\n"
        % (BRANCH, runid, hhmm, len(raw), status, note)
    )
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main(sys.argv))
    except Exception as e:  # 兜底：诊断步骤永不失败
        sys.stderr.write("[live-snapshot] 兜底吞掉异常: %s\n" % e)
        sys.exit(0)
