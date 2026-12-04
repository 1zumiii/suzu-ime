#!/bin/bash
# 下载固定版本的 librime macOS 发布包（含 librime-lua 插件），校验 sha256 后解到依赖目录。
# 用法：input-core/scripts/fetch_librime.sh [依赖根目录]
# 依赖根目录默认取环境变量 IME_DEPS，其次 ~/Dev/ime-deps，与 core/cmake/deps.cmake 一致。
set -euo pipefail

VERSION=1.17.0
COMMIT=33e7814
ASSET="rime-${COMMIT}-macOS-universal.tar.bz2"
SHA256=11d8dc663c6ec06d5ccb6111ba664a9e7b631b703ac6acd07cffbac664021850
URL="https://github.com/rime/librime/releases/download/${VERSION}/${ASSET}"

DEPS_ROOT="${1:-${IME_DEPS:-$HOME/Dev/ime-deps}}"
DEST="$DEPS_ROOT/librime-$VERSION"
REPO_ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
DL_DIR="$REPO_ROOT/tmp/librime-download"

if [[ -f "$DEST/dist/include/rime_api.h" ]]; then
  echo "已存在：$DEST"
  exit 0
fi

mkdir -p "$DL_DIR"
if [[ ! -f "$DL_DIR/$ASSET" ]]; then
  curl -fL --retry 3 -o "$DL_DIR/$ASSET.part" "$URL"
  mv "$DL_DIR/$ASSET.part" "$DL_DIR/$ASSET"
fi
echo "$SHA256  $DL_DIR/$ASSET" | shasum -a 256 -c -

mkdir -p "$DEST.part"
tar -xjf "$DL_DIR/$ASSET" -C "$DEST.part"
mv "$DEST.part" "$DEST"
rm "$DL_DIR/$ASSET"
rmdir "$DL_DIR" 2>/dev/null || true
echo "已解到：$DEST"
