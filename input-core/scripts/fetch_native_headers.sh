#!/bin/bash
# 原生候选管线在 macOS 与 Linux 上要的头文件（Windows 用 fetch_native_headers_win.ps1）：
#   1. librime 1.18.0 源码（android/trime/app/src/main/jni/librime 子模块）与它的 deps/marisa-trie 子模块
#   2. boost 1.92.0 头文件：与 librime 1.18.0 发布包编译时用的版本一致，signals2 等模板布局要相同
# boost 只解出 boost/ 目录，放在 <依赖目录>/boost-1.92.0，构建时用 -DSUZU_BOOST_SOURCE_DIR 指向它。
# 本机已初始化 android/trime/app/src/main/jni/boost 子模块时不需要第 2 步（input-core 默认用它）。
# 用法：input-core/scripts/fetch_native_headers.sh [依赖目录，默认 $IME_DEPS 或 ~/Dev/ime-deps]
set -euo pipefail

DEPS="${1:-${IME_DEPS:-$HOME/Dev/ime-deps}}"
REPO="$(cd "$(dirname "$0")/../.." && pwd)"

RIME_SRC="android/trime/app/src/main/jni/librime"
if [[ ! -f "$REPO/$RIME_SRC/src/rime/engine.h" ]]; then
  git -C "$REPO" submodule update --init --depth 1 "$RIME_SRC"
fi
if [[ ! -f "$REPO/$RIME_SRC/deps/marisa-trie/include/marisa.h" ]]; then
  git -C "$REPO/$RIME_SRC" submodule update --init --depth 1 deps/marisa-trie
fi

VERSION=1.92.0
SHA256=c4a3b310ddd2472416e091067166b0713be97c63f38c212c484ada022fd296ce
DIR="$DEPS/boost-$VERSION"
if [[ -f "$DIR/boost/signals2.hpp" ]]; then
  echo "已存在：$DIR"
  exit 0
fi
FOLDER="boost_${VERSION//./_}"
TMP="$(mktemp -d "${TMPDIR:-/tmp}/suzu-boost.XXXX")"
trap 'rm -rf "$TMP"' EXIT
curl -fsSL --retry 3 -o "$TMP/$FOLDER.tar.gz" "https://archives.boost.io/release/$VERSION/source/$FOLDER.tar.gz"
actual="$( (shasum -a 256 "$TMP/$FOLDER.tar.gz" 2>/dev/null || sha256sum "$TMP/$FOLDER.tar.gz") | cut -d' ' -f1)"
[[ "$actual" == "$SHA256" ]] || { echo "boost $VERSION SHA-256 不符：$actual" >&2; exit 1; }
mkdir -p "$DIR"
tar -xzf "$TMP/$FOLDER.tar.gz" -C "$DIR" --strip-components=1 "$FOLDER/boost"
echo "boost 头文件：$DIR"
