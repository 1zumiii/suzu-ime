#!/bin/bash
# 编出语音识别引擎 TinyASR 的静态库 libtinyasr.a（Apache-2.0，https://github.com/dkaraush/tinyasr）
# 用法：core/voice/tinyasr/build.sh <工作目录> [Rust 目标，默认 aarch64-linux-android]，最后一行输出静态库的路径
# 源码取固定提交，再打上同目录的 suzu.patch：多个识别结果与 Suzu 用的 C 接口。需要 Rust（rustup）
set -euo pipefail

REV=c2e03f26442ab2e4b9e14c3919a85eede2f86d84
HERE="$(cd "$(dirname "$0")" && pwd)"
SRC="$1/tinyasr"
TARGET="${2:-aarch64-linux-android}"
PATH="$HOME/.cargo/bin:$PATH"

STAMP="$REV $(git hash-object "$HERE/suzu.patch")"
if [[ "$(cat "$SRC/.suzu-stamp" 2>/dev/null || true)" != "$STAMP" ]]; then
  [[ -d "$SRC/.git" ]] || git clone -q --filter=blob:none --no-checkout https://github.com/dkaraush/tinyasr.git "$SRC" >&2
  git -C "$SRC" checkout -q -f "$REV" -- Cargo.toml src include LICENSE README.md >&2 ||
    { git -C "$SRC" fetch -q origin "$REV" >&2; git -C "$SRC" checkout -q -f "$REV" -- Cargo.toml src include LICENSE README.md >&2; }
  rm -f "$SRC/src/suzu.rs"
  git -C "$SRC" apply "$HERE/suzu.patch" >&2
  echo "$STAMP" > "$SRC/.suzu-stamp"
fi
rustup target list --installed | grep -qx "$TARGET" || rustup target add "$TARGET" >&2
( cd "$SRC" && cargo build --release --lib --features c-api --target "$TARGET" >&2 )
echo "$SRC/target/$TARGET/release/libtinyasr.a"
