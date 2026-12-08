#!/usr/bin/env bash
# 把输入核心与 librime 放进应用包的 Frameworks，并给 librime、octagram 换成带版本令牌的 install name。
#
# 升级时输入法进程会在同一进程里打开新版核心（见 CoreSwap.swift）。dyld 按 install name 复用已加载的库，
# 如果新旧版本都叫 @rpath/librime.1.dylib，新核心会绑到旧 librime 上。令牌不同，两个版本就各用各的。
#
# 用法：stage_frameworks.sh <Frameworks 目录> <libsuzu_input_core.dylib> <librime 目录> <令牌>
set -euo pipefail

FW="$1"
CORE="$2"
RIME_DIR="$3"
TOKEN="$4"

RIME="librime.${TOKEN}.dylib"
OCT="librime-octagram.${TOKEN}.dylib"

mkdir -p "$FW"
# 清掉旧构建留下的其他版本，只留本次的三个库
find "$FW" -maxdepth 1 -type f -name '*.dylib' ! -name "$RIME" ! -name "$OCT" ! -name libsuzu_input_core.dylib -delete

cp -f "$RIME_DIR/librime.1.dylib" "$FW/$RIME"
cp -f "$RIME_DIR/rime-plugins/librime-octagram.dylib" "$FW/$OCT"
cp -f "$CORE" "$FW/libsuzu_input_core.dylib"
chmod u+w "$FW/$RIME" "$FW/$OCT" "$FW/libsuzu_input_core.dylib"

install_name_tool -id "@rpath/$RIME" "$FW/$RIME" 2>/dev/null
install_name_tool -id "@rpath/$OCT" -change @rpath/librime.1.dylib "@rpath/$RIME" "$FW/$OCT" 2>/dev/null
install_name_tool -change @rpath/librime.1.dylib "@rpath/$RIME" \
  -change @rpath/librime-octagram.dylib "@rpath/$OCT" "$FW/libsuzu_input_core.dylib" 2>/dev/null

# install_name_tool 会让原签名失效，Apple 芯片上必须重签才能加载。发布打包时会再用正式身份签一次。
for lib in "$FW/$RIME" "$FW/$OCT" "$FW/libsuzu_input_core.dylib"; do
  codesign --force --sign - "$lib" 2>/dev/null
done

# 核对：核心与 octagram 不再引用不带令牌的 librime
if otool -L "$FW/libsuzu_input_core.dylib" "$FW/$OCT" | grep -Eq '@rpath/librime(-octagram)?\.(1\.)?dylib'; then
  echo "错误：仍有库引用不带版本令牌的 librime" >&2
  exit 1
fi
