#!/usr/bin/env bash
# 重新编译 PasswordKeeper 并记下指纹。只在确实要改它时运行：指纹一变，用户就要重填一次 WebDAV 密码。
# 平时的构建直接用仓库里编译好的那份，换编译器也不会变
set -euo pipefail
cd "$(dirname "$0")"
clang -arch arm64 -mmacosx-version-min=15.0 -Os -fobjc-arc -Wall -Wno-deprecated-declarations main.m -o PasswordKeeper \
  -framework Foundation -framework Security
strip -x PasswordKeeper
./sign.sh "${SUZU_SIGN_IDENTITY:-Suzu Local Dev Signing}" . tmp.xpc
codesign -dvvv tmp.xpc 2>&1 | sed -n 's/^CDHash=//p' > fingerprint
rm -r tmp.xpc
cat fingerprint
