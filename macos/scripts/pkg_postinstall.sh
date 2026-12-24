#!/usr/bin/env bash
# 安装包本体的 postinstall
DIR="$(cd "$(dirname "$0")" && pwd)"
source "$DIR/pkg_location.sh"; LOGGED_IN=$?

# 换入新版。不直接装到 APP：安装器会先删旧的再放新的，见 suzu-input-source 的 BundleReplacer
"$STAGE/Suzu.app/Contents/Helpers/suzu-input-source" replace "$APP" || { /bin/rm -rf "$STAGE"; exit 1; }
/bin/rm -rf "$STAGE"
[[ "$LOGGED_IN" == 0 ]] || { echo "Suzu installer: 没有登录的用户，跳过注册"; exit 0; }

# 旧版还在运行时先建好新版的词库索引，建不成也照常安装
run "$TOOL" prebuild-index || true
# 先请正在运行的输入法进程在进程内换核心，换不了才结束进程
run /bin/bash -s < "$DIR/stop_or_swap.sh"
run /usr/bin/killall SuzuSettings 2>/dev/null || true
# 注册输入源，Suzu 不在启用列表里时尝试启用。macOS 26.5 起系统不让程序启用第三方输入法，这时由收尾步骤打开设置引导。
run "$TOOL" install || true
# 把设置启动器放进“应用程序”，没有输入框聚焦时也能从 Spotlight、启动台打开设置
run "$TOOL" install-launcher || true
exit 0
