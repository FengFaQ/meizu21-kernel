#!/bin/sh
# 一键离线测试：生成合成正/负样品 → 校验器 + 打包器门禁全量回归。
# 不联网、不调用 adb/fastboot、不修改任何输入镜像。
set -eu
DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
exec python3 "$DIR/run_tests.py" "$@"
