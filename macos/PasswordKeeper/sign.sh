#!/usr/bin/env bash
# 用法：sign.sh <证书名> <xpc 或本目录> [输出.xpc]。签名参数影响指纹，所有脚本都从这里签，不要另加参数
set -euo pipefail
target="$2"
if [[ $# -ge 3 ]]; then
  target="$3"
  mkdir -p "$target/Contents/MacOS"
  cp "$2/Info.plist" "$target/Contents/Info.plist"
  cp "$2/PasswordKeeper" "$target/Contents/MacOS/PasswordKeeper"
fi
codesign --force --options runtime --sign "$1" "$target"
