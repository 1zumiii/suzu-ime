#!/usr/bin/env bash
# 构建的最后一步：给 Suzu.app 写上构建身份，并放好输入核心。
#
# 发布版本号（CFBundleShortVersionString）只给用户看，不用来区分构建产物。区分靠下面两项内容摘要：
#   SuzuCoreToken     核心与方案数据（SharedSupport）的摘要。版本目录按它命名；
#                     内容不变就不换核心，变了就在进程内换。
#   SuzuFrontendHash  输入法前端主程序的摘要。前端只能随进程重启生效，与运行中的不同时，换核心改为重启。
# 摘要按未签名的输入文件算，与签名无关，同样的输入总得到同样的令牌。
#
# 用法：stamp_build_identity.sh <Suzu.app> <libsuzu_input_core.dylib>
set -euo pipefail

APP="$1"
CORE="$2"
PLIST="$APP/Contents/Info.plist"
SHARED="$APP/Contents/SharedSupport"

digest() { /usr/bin/shasum -a 256 | /usr/bin/cut -c1-16; }

core_inputs() {
  /usr/bin/shasum -a 256 "$CORE" | /usr/bin/awk '{print $1}'
  if [[ -d "$SHARED" ]]; then
    (cd "$SHARED" && /usr/bin/find . -type f -print0 | LC_ALL=C /usr/bin/sort -z | /usr/bin/xargs -0 /usr/bin/shasum -a 256)
  fi
}

TOKEN="c$(core_inputs | digest)"
FRONTEND="$(/usr/bin/shasum -a 256 < "$APP/Contents/MacOS/Suzu" | digest)"

FW="$APP/Contents/Frameworks"
mkdir -p "$FW"
# 清掉旧构建留下的库（早先的版本还带 librime）
find "$FW" -maxdepth 1 -type f -name '*.dylib' ! -name libsuzu_input_core.dylib -delete
cp -f "$CORE" "$FW/libsuzu_input_core.dylib"
chmod u+w "$FW/libsuzu_input_core.dylib"
# 签名后才能加载。发布打包时会再用正式身份签一次
codesign --force --sign - "$FW/libsuzu_input_core.dylib" 2>/dev/null
# 核心只能依赖系统库：带上别的动态库，新旧两版在同一进程里会共用一份
if otool -L "$FW/libsuzu_input_core.dylib" | tail -n +2 | grep -Ev '@rpath/libsuzu_input_core\.dylib|^[[:space:]]+/(usr/lib|System)/'; then
  echo "错误：输入核心依赖了系统以外的动态库" >&2
  exit 1
fi

/usr/libexec/PlistBuddy -c "Set :SuzuCoreToken $TOKEN" "$PLIST"
/usr/libexec/PlistBuddy -c "Delete :SuzuFrontendHash" "$PLIST" 2>/dev/null || true
/usr/libexec/PlistBuddy -c "Add :SuzuFrontendHash string $FRONTEND" "$PLIST"
echo "构建身份：核心 ${TOKEN}，前端 ${FRONTEND}"
