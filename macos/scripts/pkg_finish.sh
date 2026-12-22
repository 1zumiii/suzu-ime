#!/usr/bin/env bash
# 安装的最后一步，排在本体之后：首次安装时打开设置引导（添加输入法、辅助功能、下载模型），升级时什么都不做。
DIR="$(cd "$(dirname "$0")" && pwd)"
source "$DIR/pkg_location.sh" || exit 0
run "$TOOL" finish || true
exit 0
