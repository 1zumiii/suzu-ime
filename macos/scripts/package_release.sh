#!/usr/bin/env bash
# Suzu macOS 客户端发布签名、Hardened Runtime、公证装订与 .pkg 打包脚本。
#
# 用法：
#   macos/scripts/package_release.sh [--local | --release] [--scope user|system] [--notarize]
#
# 环境变量：
#   SUZU_BUILD_APP          源 Suzu.app 路径（默认 tmp/build-macos/Suzu.app）
#   SUZU_OUT_DIR            输出目录（默认 tmp/release-macos）
#   SUZU_SIGN_IDENTITY      应用签名证书名（--local 默认 "Suzu Local Dev Signing"；--release 必填 Developer ID Application）
#   SUZU_INSTALLER_IDENTITY 安装包签名证书名（--release 可选 Developer ID Installer）
#   SUZU_NOTARY_PROFILE     xcrun notarytool 钥匙串配置名（启用 --notarize 时必填）

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"
ENTITLEMENTS="$REPO_ROOT/macos/Shared/Resources/Suzu.entitlements"

MODE="local"
SCOPE="user"
DO_NOTARIZE=0

while [[ $# -gt 0 ]]; do
  case "$1" in
    --local) MODE="local"; shift ;;
    --release) MODE="release"; shift ;;
    --scope) SCOPE="${2:?missing scope}"; shift 2 ;;
    --notarize) DO_NOTARIZE=1; shift ;;
    -h|--help)
      sed -n '2,15p' "$0"
      exit 0
      ;;
    *)
      echo "未知参数：$1" >&2
      exit 2
      ;;
  esac
done

SRC_APP="${SUZU_BUILD_APP:-$REPO_ROOT/tmp/build-macos/Suzu.app}"
OUT_DIR="${SUZU_OUT_DIR:-$REPO_ROOT/tmp/release-macos}"
VERSION="$(/usr/libexec/PlistBuddy -c 'Print :CFBundleShortVersionString' "$SRC_APP/Contents/Info.plist" 2>/dev/null || echo "0.1.0")"

if [[ ! -d "$SRC_APP" ]]; then
  echo "错误：未找到源应用包 $SRC_APP" >&2
  exit 1
fi

SIGN_ID="${SUZU_SIGN_IDENTITY:-}"
if [[ "$MODE" == "local" ]]; then
  SIGN_ID="${SIGN_ID:-Suzu Local Dev Signing}"
  SIGN_FLAGS=(--force --sign "$SIGN_ID")
else
  if [[ -z "$SIGN_ID" ]]; then
    echo "错误：--release 模式必须指定 SUZU_SIGN_IDENTITY（Developer ID Application 证书名）" >&2
    exit 1
  fi
  SIGN_FLAGS=(--force --options runtime --timestamp --entitlements "$ENTITLEMENTS" --sign "$SIGN_ID")
fi

rm -rf "$OUT_DIR"
mkdir -p "$OUT_DIR/payload" "$OUT_DIR/scripts"

STAGED_APP="$OUT_DIR/payload/Suzu.app"
echo "[1/5] 复制应用包到暂存目录 ..."
ditto "$SRC_APP" "$STAGED_APP"

echo "[2/5] 由内到外统一签名（模式：${MODE}，身份：${SIGN_ID}）..."
# Hardened Runtime 要求所有内嵌 dylib 与主 App 使用同一 Team ID
for dylib in \
  "$STAGED_APP/Contents/Frameworks/libsuzu_input_core.dylib" \
  "$STAGED_APP/Contents/Frameworks/librime.1.dylib" \
  "$STAGED_APP/Contents/Frameworks/librime-lua.dylib" \
  "$STAGED_APP/Contents/Frameworks/librime-octagram.dylib"; do
  if [[ -f "$dylib" ]]; then
    codesign "${SIGN_FLAGS[@]}" "$dylib"
  fi
done

if [[ -d "$STAGED_APP/Contents/Helpers/SuzuSettings.app" ]]; then
  codesign "${SIGN_FLAGS[@]}" "$STAGED_APP/Contents/Helpers/SuzuSettings.app"
fi

codesign "${SIGN_FLAGS[@]}" "$STAGED_APP"

echo "[3/5] 校验签名完整性与 Team ID 一致性 ..."
codesign --verify --deep --strict --verbose=2 "$STAGED_APP"

team_of() {
  codesign -dv "$1" 2>&1 | awk -F= '/^TeamIdentifier=/{print $2}'
}
APP_TEAM="$(team_of "$STAGED_APP")"
for bin in \
  "$STAGED_APP/Contents/Frameworks/libsuzu_input_core.dylib" \
  "$STAGED_APP/Contents/Frameworks/librime.1.dylib" \
  "$STAGED_APP/Contents/Frameworks/librime-lua.dylib" \
  "$STAGED_APP/Contents/Frameworks/librime-octagram.dylib" \
  "$STAGED_APP/Contents/Helpers/SuzuSettings.app"; do
  BIN_TEAM="$(team_of "$bin")"
  if [[ "$BIN_TEAM" != "$APP_TEAM" ]]; then
    echo "错误：TeamIdentifier 不一致：$bin ($BIN_TEAM) != Suzu.app ($APP_TEAM)" >&2
    exit 1
  fi
done
echo "TeamIdentifier 校验通过：$APP_TEAM"

# 编写 postinstall：清理会遮挡系统级新版的用户级旧副本，并结束旧进程让系统按需拉起新版
cat > "$OUT_DIR/scripts/postinstall" <<'POSTINSTALL'
#!/usr/bin/env bash
set -euo pipefail

# 若本次装在系统级 /Library/Input Methods/Suzu.app，则清理当前登录用户目录下的旧副本，
# 避免 macOS 优先加载 ~/Library/Input Methods/Suzu.app 导致升级不生效。
if [[ -d "/Library/Input Methods/Suzu.app" ]]; then
  CONSOLE_USER="$(stat -f '%Su' /dev/console 2>/dev/null || true)"
  if [[ -n "$CONSOLE_USER" && "$CONSOLE_USER" != "root" && "$CONSOLE_USER" != "loginwindow" ]]; then
    USER_HOME="$(dscl . -read "/Users/$CONSOLE_USER" NFSHomeDirectory 2>/dev/null | awk '{print $2}' || true)"
    USER_APP="${USER_HOME}/Library/Input Methods/Suzu.app"
    if [[ -n "$USER_HOME" && -d "$USER_APP" ]]; then
      rm -rf "$USER_APP"
      echo "[Suzu] 已移除用户目录下的旧版本副本：$USER_APP"
    fi
  fi
fi

# 结束旧进程让系统在下次切换输入源时按需拉起新版本，绝不手动 open -gj
killall Suzu 2>/dev/null || true
killall SuzuSettings 2>/dev/null || true

cat <<'NOTE'
[Suzu 安装完成]
1. 请切换一次输入法（如 ABC -> Suzu）以启用新版本。
2. 若 Antigravity、ChatGPT/Codex 等长生命周期应用在升级后未弹出候选窗，
   请退出并重新打开对应应用，或注销重新登录 macOS。
NOTE
exit 0
POSTINSTALL
chmod +x "$OUT_DIR/scripts/postinstall"

if [[ "$SCOPE" == "system" ]]; then
  INSTALL_LOC="/Library/Input Methods"
else
  INSTALL_LOC="$HOME/Library/Input Methods"
fi

PKG_PATH="$OUT_DIR/Suzu-${VERSION}-${SCOPE}.pkg"
echo "[4/5] 生成安装包：${PKG_PATH}（安装位置：${INSTALL_LOC}）..."
PKGBUILD_ARGS=(
  --component "$STAGED_APP"
  --install-location "$INSTALL_LOC"
  --scripts "$OUT_DIR/scripts"
  --identifier "izumiii.suzu.inputmethod.Suzu.pkg.${SCOPE}"
  --version "$VERSION"
)
if [[ "$MODE" == "release" && -n "${SUZU_INSTALLER_IDENTITY:-}" ]]; then
  PKGBUILD_ARGS+=(--sign "$SUZU_INSTALLER_IDENTITY")
fi
pkgbuild "${PKGBUILD_ARGS[@]}" "$PKG_PATH"

if [[ "$DO_NOTARIZE" == "1" ]]; then
  if [[ "$MODE" != "release" || -z "${SUZU_NOTARY_PROFILE:-}" ]]; then
    echo "错误：--notarize 仅支持 --release 模式且需设置 SUZU_NOTARY_PROFILE" >&2
    exit 1
  fi
  echo "[5/5] 提交 Apple 公证并装订票据 ..."
  xcrun notarytool submit "$PKG_PATH" --keychain-profile "$SUZU_NOTARY_PROFILE" --wait
  xcrun stapler staple "$PKG_PATH"
  xcrun stapler validate "$PKG_PATH"
else
  echo "[5/5] 跳过公证（未传 --notarize）。"
fi

echo ""
echo "打包完成："
echo "  App: $STAGED_APP"
echo "  Pkg: $PKG_PATH"
