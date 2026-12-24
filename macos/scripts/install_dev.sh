#!/usr/bin/env bash
# Suzu macOS 客户端开发期安装脚本：
# 1. 优先使用固定本地开发证书签名（避免 ad-hoc 重签改变 cdhash 导致辅助功能 AX 授权失效）；
# 2. 同目录原子换包（ditto -> .Suzu.app.new -> 签名校验 -> mv 换入 Suzu.app）；
# 3. 与正式版 postinstall 共用 stop_or_swap.sh：进程能在进程内换新就不结束；否则结束进程，由系统按需拉起。
#    不切换输入源：跨进程 TISSelectInputSource 从键盘布局切入输入法会让 IMK 停止送键（rime/squirrel#1162）。
#
# 用法：
#   macos/scripts/install_dev.sh [build/Suzu.app 路径]
# 可选环境变量：
#   SUZU_SIGN_IDENTITY  覆盖签名证书名（默认优先 "Suzu Local Dev Signing"，未找到时回退 "-"）

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"
SRC_APP="${1:-$REPO_ROOT/tmp/build-macos/Suzu.app}"
DST_DIR="$HOME/Library/Input Methods"
DST_APP="$DST_DIR/Suzu.app"
STAGE_APP="$DST_DIR/.Suzu.app.new"
BACKUP_APP="$DST_DIR/.Suzu.app.old"
DEFAULT_CERT="Suzu Local Dev Signing"

if [[ -d "/Library/Input Methods/Suzu.app" ]]; then
  echo "错误：Suzu 目前为所有用户安装（/Library/Input Methods），再装到用户目录会两份并存。" >&2
  echo "请先移除系统目录那一份并注销一次。" >&2
  exit 1
fi

if [[ ! -d "$SRC_APP" ]]; then
  echo "错误：未找到构建产物：$SRC_APP" >&2
  echo "请先执行：cmake --build tmp/build-macos" >&2
  exit 1
fi

# 拒绝 Debug 构建：核心与推理库未优化，推理慢数倍，装机会表现为成串超时与卡顿
BUILD_CACHE="$(dirname "$SRC_APP")/CMakeCache.txt"
if [[ -f "$BUILD_CACHE" ]] && grep -q '^CMAKE_BUILD_TYPE:STRING=Debug$' "$BUILD_CACHE" && [[ "${SUZU_ALLOW_DEBUG_INSTALL:-}" != 1 ]]; then
  echo "错误：$SRC_APP 是 Debug 构建，推理未优化，不能装机或做性能对照。" >&2
  echo "请用 Release 构建（如 tmp/build-macos）；确需安装 Debug 构建时设 SUZU_ALLOW_DEBUG_INSTALL=1。" >&2
  exit 1
fi

# 选择签名身份
SIGN_ID="${SUZU_SIGN_IDENTITY:-}"
if [[ -z "$SIGN_ID" ]]; then
  if security find-identity -p codesigning 2>/dev/null | grep -Fq "\"$DEFAULT_CERT\""; then
    SIGN_ID="$DEFAULT_CERT"
  else
    SIGN_ID="-"
    echo "提示：未在钥匙串找到 \"$DEFAULT_CERT\"，回退为 ad-hoc (-) 签名。"
    echo "      ad-hoc 重签会改变 cdhash，导致辅助功能（AX）授权失效。"
  fi
fi

mkdir -p "$DST_DIR"
rm -rf "$STAGE_APP" "$BACKUP_APP"

echo "[1/4] 暂存应用包到 $STAGE_APP ..."
ditto "$SRC_APP" "$STAGE_APP"

echo "[2/4] 使用身份 \"$SIGN_ID\" 由内到外签名并校验 ..."
sign_target() {
  local target="$1"
  if [[ -e "$target" ]]; then
    codesign --force --sign "$SIGN_ID" "$target"
  fi
}

# 先签嵌套动态库与辅助设置 App，最后签主应用包
while IFS= read -r -d '' dylib; do
  sign_target "$dylib"
done < <(find "$STAGE_APP/Contents/Frameworks" -maxdepth 1 -type f -name '*.dylib' -print0)
sign_target "$STAGE_APP/Contents/Helpers/SuzuSettings.app"
sign_target "$STAGE_APP/Contents/Helpers/SuzuSettingsLauncher.app"
sign_target "$STAGE_APP/Contents/Helpers/SuzuUpdater.app"
sign_target "$STAGE_APP/Contents/Helpers/suzu-input-source"
sign_target "$STAGE_APP"

codesign --verify --deep --strict "$STAGE_APP"

echo "[3/4] 原子换入 $DST_APP ..."
"$SCRIPT_DIR/keep_running.sh" "$DST_APP"
if [[ -d "$DST_APP" ]]; then
  mv "$DST_APP" "$BACKUP_APP"
fi

if ! mv "$STAGE_APP" "$DST_APP"; then
  echo "错误：换入失败，正在回滚旧包 ..." >&2
  if [[ -d "$BACKUP_APP" ]]; then
    mv "$BACKUP_APP" "$DST_APP"
  fi
  exit 1
fi
rm -rf "$BACKUP_APP"

echo "[4/4] 在进程内换新或结束旧进程（不切换输入源，不手动 open）..."
killall SuzuSettings 2>/dev/null || true
"$DST_APP/Contents/Helpers/suzu-input-source" prebuild-index || true
# 与正式版 postinstall 相同：能在进程内换新就不结束进程；外壳有改动时有序重启；读不到构建身份时不动进程
"$SCRIPT_DIR/stop_or_swap.sh"
# 与正式版 postinstall 相同：把设置启动器放进“应用程序”
"$DST_APP/Contents/Helpers/suzu-input-source" install-launcher || true

echo ""
echo "安装完成：$DST_APP"
codesign -dv --verbose=2 "$DST_APP" 2>&1 | grep -E '^(Authority|Identifier|CDHash|Signature)=' || true
echo ""
echo "注意："
echo "  - 结束过旧进程时，先切换一次输入法，新进程才会启动，多数应用随之重连。"
echo "  - 微信等个别应用切换输入法、移除再添加 Suzu 都不会重连，需退出重开。"
