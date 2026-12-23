#!/usr/bin/env bash
# 构建的最后一步：给 Suzu.app 写上构建身份，并放好输入核心。
#
# 发布版本号（CFBundleShortVersionString）只给用户看，不用来区分构建产物。区分靠下面三项内容摘要：
#   SuzuCoreToken     核心与方案数据（SharedSupport）的摘要。版本目录按它命名；
#                     内容不变就不换核心，变了就在进程内换。
#   SuzuFrontendHash  前端的编译输入摘要（见 cmake_frontend_identity.cmake）。变了就在进程内换上新前端。
#   SuzuShellHash     外壳源码的摘要。外壳只能随进程重启生效，变了就改为重启。
# 摘要与签名无关，同样的输入总得到同样的值。
#
# 用法：stamp_build_identity.sh <Suzu.app> <libsuzu_input_core.dylib> <SuzuFrontend.dylib> <前端标识> <外壳标识>
set -euo pipefail

APP="$1"
CORE="$2"
FRONTEND="$3"
FRONTEND_ID="$4"
SHELL_ID="$5"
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

# 前端标识按输入算，这里核对产物：同样的标识编出了不同的内容，说明有输入没计入标识，升级时会漏换
RECORD="$(dirname "$FRONTEND")/identity.txt"
BUILT="$FRONTEND_ID $(/usr/bin/shasum -a 256 < "$FRONTEND" | digest)"
if [[ -f "$RECORD" ]] && read -r last_id last_sum < "$RECORD" && [[ "$last_id" == "$FRONTEND_ID" && "$last_id $last_sum" != "$BUILT" ]]; then
  echo "错误：前端标识 $FRONTEND_ID 没变，编译结果却变了。请把漏掉的输入加进 cmake_frontend_identity.cmake；" >&2
  echo "      确认与输入无关时，删掉 $RECORD 再构建。" >&2
  exit 1
fi
echo "$BUILT" > "$RECORD"
# 导入的 C 类型都要带标识，漏掉的会与旧版串用大小
if SHARED_TYPES="$(nm "$FRONTEND" | grep -oE '\$sSo[0-9]+Suzu[A-Za-z0-9_]+' | grep -vE "_$FRONTEND_ID|SuzuShellHost|SuzuFrontendAPI|SuzuFrontendController" | sort -u)" && [[ -n "$SHARED_TYPES" ]]; then
  echo "错误：这些 C 类型没有带上前端标识：" >&2
  echo "$SHARED_TYPES" >&2
  exit 1
fi

FW="$APP/Contents/Frameworks"
mkdir -p "$FW"
# 清掉旧构建留下的库
find "$FW" -maxdepth 1 -type f -name '*.dylib' ! -name libsuzu_input_core.dylib ! -name "SuzuFrontend_$FRONTEND_ID.dylib" -delete
cp -f "$FRONTEND" "$FW/SuzuFrontend_$FRONTEND_ID.dylib"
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
/usr/libexec/PlistBuddy -c "Set :SuzuFrontendHash $FRONTEND_ID" "$PLIST"
/usr/libexec/PlistBuddy -c "Set :SuzuShellHash $SHELL_ID" "$PLIST"
echo "构建身份：核心 ${TOKEN}，前端 ${FRONTEND_ID}，外壳 ${SHELL_ID}"
