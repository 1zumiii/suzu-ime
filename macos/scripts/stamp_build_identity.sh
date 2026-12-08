#!/usr/bin/env bash
# 构建的最后一步：给 Suzu.app 写上构建身份，并按它放好带令牌的动态库。
#
# 发布版本号（CFBundleShortVersionString）只给用户看，不用来区分构建产物。区分靠下面两项内容摘要：
#   SuzuCoreToken     核心、librime 与方案数据（SharedSupport）的摘要。版本目录按它命名，
#                     librime 的 install name 也带上它；内容不变就不换核心，变了就在进程内换。
#   SuzuFrontendHash  输入法前端主程序的摘要。前端只能随进程重启生效，与运行中的不同时，换核心改为重启。
# 摘要按未改 install name、未签名的输入文件算，与签名和令牌本身无关，同样的输入总得到同样的令牌。
#
# 用法：stamp_build_identity.sh <Suzu.app> <libsuzu_input_core.dylib> <librime 目录>
set -euo pipefail

APP="$1"
CORE="$2"
RIME_DIR="$3"
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
PLIST="$APP/Contents/Info.plist"
SHARED="$APP/Contents/SharedSupport"

digest() { /usr/bin/shasum -a 256 | /usr/bin/cut -c1-16; }

core_inputs() {
  /usr/bin/shasum -a 256 "$CORE" "$RIME_DIR/librime.1.dylib" "$RIME_DIR/rime-plugins/librime-octagram.dylib" |
    /usr/bin/awk '{print $1}'
  if [[ -d "$SHARED" ]]; then
    (cd "$SHARED" && /usr/bin/find . -type f -print0 | LC_ALL=C /usr/bin/sort -z | /usr/bin/xargs -0 /usr/bin/shasum -a 256)
  fi
}

TOKEN="c$(core_inputs | digest)"
FRONTEND="$(/usr/bin/shasum -a 256 < "$APP/Contents/MacOS/Suzu" | digest)"

"$SCRIPT_DIR/stage_frameworks.sh" "$APP/Contents/Frameworks" "$CORE" "$RIME_DIR" "$TOKEN"

/usr/libexec/PlistBuddy -c "Set :SuzuCoreToken $TOKEN" "$PLIST"
/usr/libexec/PlistBuddy -c "Delete :SuzuFrontendHash" "$PLIST" 2>/dev/null || true
/usr/libexec/PlistBuddy -c "Add :SuzuFrontendHash string $FRONTEND" "$PLIST"
echo "构建身份：核心 ${TOKEN}，前端 ${FRONTEND}"
