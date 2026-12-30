#!/usr/bin/env bash
# PasswordKeeper 的指纹没有变，并且只答应 Suzu 设置。用法：password_keeper_test.sh <macos 目录> <临时目录>
set -euo pipefail
cert="Suzu Local Dev Signing"
security find-identity -p codesigning 2>/dev/null | grep -Fq "\"$cert\"" || { echo "没有签名证书，跳过"; exit 77; }
src="$1/PasswordKeeper" dir="$2"
rm -rf "$dir"
mkdir -p "$dir"
clang -fobjc-arc "$1/Tests/PasswordKeeperCaller.m" -framework Foundation -o "$dir/caller"

# 名称 标识 证书 应有的结果
try() {
  local app="$dir/$1.app"
  mkdir -p "$app/Contents/MacOS" "$app/Contents/XPCServices"
  cp "$dir/caller" "$app/Contents/MacOS/suzu-test"
  plutil -create xml1 "$app/Contents/Info.plist"
  plutil -insert CFBundleIdentifier -string "$2" "$app/Contents/Info.plist"
  plutil -insert CFBundleExecutable -string suzu-test "$app/Contents/Info.plist"
  plutil -insert CFBundlePackageType -string APPL "$app/Contents/Info.plist"
  plutil -insert LSBackgroundOnly -bool true "$app/Contents/Info.plist"
  local keeper="$app/Contents/XPCServices/izumiii.suzu.password-keeper.xpc"
  "$src/sign.sh" "$cert" "$src" "$keeper" 2>/dev/null
  local print
  print="$(codesign -dvvv "$keeper" 2>&1 | sed -n 's/^CDHash=//p')"
  [[ "$print" == "$(cat "$src/fingerprint")" ]] || { echo "指纹变了，用户要重填密码：$print"; exit 1; }
  codesign --force --identifier "$2" --sign "$3" "$app" 2>/dev/null
  local got=0
  "$app/Contents/MacOS/suzu-test" || got=$?
  echo "$1：$got"
  [[ $got == "$4" ]] || { echo "应为 $4"; exit 1; }
}
try "Suzu 测试 - 设置" izumiii.suzu.settings "$cert" 0
try "Suzu 测试 - 冒用标识" izumiii.suzu.settings - 1
try "Suzu 测试 - 其他程序" izumiii.suzu.test.other "$cert" 1
