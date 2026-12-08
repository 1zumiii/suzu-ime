#!/usr/bin/env bash
# Suzu macOS 客户端发布签名、Hardened Runtime、公证装订与 .pkg 打包脚本。
#
# 安装包只装到当前用户的 ~/Library/Input Methods（Distribution 只开 enable_currentUserHome）：
# 安装器以当前用户身份运行，不要 root，不会把打包机的路径写进包里。
#
# 用法：
#   macos/scripts/package_release.sh [--local | --release] [--notarize]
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
DO_NOTARIZE=0

while [[ $# -gt 0 ]]; do
  case "$1" in
    --local) MODE="local"; shift ;;
    --release) MODE="release"; shift ;;
    --notarize) DO_NOTARIZE=1; shift ;;
    -h|--help)
      sed -n '2,18p' "$0"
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
mkdir -p "$OUT_DIR/payload" "$OUT_DIR/scripts" "$OUT_DIR/components"

STAGED_APP="$OUT_DIR/payload/Suzu.app"
echo "[1/5] 复制应用包到暂存目录 ..."
ditto "$SRC_APP" "$STAGED_APP"

echo "[2/5] 由内到外统一签名（模式：${MODE}，身份：${SIGN_ID}）..."
# Hardened Runtime 要求所有内嵌 dylib 与主 App 使用同一 Team ID
# librime 带版本令牌（stage_frameworks.sh），按目录列出全部 dylib
DYLIBS=()
while IFS= read -r -d '' dylib; do DYLIBS+=("$dylib"); done \
  < <(find "$STAGED_APP/Contents/Frameworks" -maxdepth 1 -type f -name '*.dylib' -print0)
for dylib in "${DYLIBS[@]}"; do
  codesign "${SIGN_FLAGS[@]}" "$dylib"
done

if [[ -d "$STAGED_APP/Contents/Helpers/SuzuSettings.app" ]]; then
  codesign "${SIGN_FLAGS[@]}" "$STAGED_APP/Contents/Helpers/SuzuSettings.app"
fi
codesign "${SIGN_FLAGS[@]}" --identifier izumiii.suzu.input-source "$STAGED_APP/Contents/Helpers/suzu-input-source"

codesign "${SIGN_FLAGS[@]}" "$STAGED_APP"

echo "[3/5] 校验签名完整性与 Team ID 一致性 ..."
codesign --verify --deep --strict --verbose=2 "$STAGED_APP"

team_of() {
  codesign -dv "$1" 2>&1 | awk -F= '/^TeamIdentifier=/{print $2}'
}
APP_TEAM="$(team_of "$STAGED_APP")"
for bin in "${DYLIBS[@]}" "$STAGED_APP/Contents/Helpers/SuzuSettings.app" "$STAGED_APP/Contents/Helpers/suzu-input-source"; do
  BIN_TEAM="$(team_of "$bin")"
  if [[ "$BIN_TEAM" != "$APP_TEAM" ]]; then
    echo "错误：TeamIdentifier 不一致：$bin ($BIN_TEAM) != Suzu.app ($APP_TEAM)" >&2
    exit 1
  fi
done
echo "TeamIdentifier 校验通过：$APP_TEAM"

# postinstall 以当前用户身份运行。支持进程内换核心的输入法进程（suzu_runtime.txt 里 swap=1）先请它换上新核心，
# 它答应（accepted）或已是新版（current）就不结束进程，宿主的输入连接不断；其余情况照旧结束进程，系统按需拉起新版。
cat > "$OUT_DIR/scripts/postinstall" <<'POSTINSTALL'
#!/usr/bin/env bash
SUPPORT="$HOME/Library/Application Support/Suzu"
STATE="$SUPPORT/suzu_runtime.txt"
REPLY="$SUPPORT/suzu_swap_reply.txt"

for pid in $(/usr/bin/pgrep -U "$(/usr/bin/id -u)" -x Suzu); do
  keep=0
  if /usr/bin/grep -qx "pid=$pid" "$STATE" 2>/dev/null && /usr/bin/grep -qx "swap=1" "$STATE" 2>/dev/null; then
    /bin/rm -f "$REPLY"
    if /bin/kill -USR1 "$pid" 2>/dev/null; then
      for _ in $(/usr/bin/seq 1 100); do
        if [[ -f "$REPLY" ]]; then
          read -r reply_pid answer < "$REPLY" || true
          if [[ "$reply_pid" == "$pid" ]]; then
            [[ "$answer" == "accepted" || "$answer" == "current" ]] && keep=1
            break
          fi
        fi
        /bin/sleep 0.1
      done
    fi
  fi
  if [[ "$keep" != "1" ]]; then
    /bin/kill -TERM "$pid" 2>/dev/null || true
  fi
done
/usr/bin/killall SuzuSettings 2>/dev/null || true
# 注册输入源，Suzu 不在启用列表里时尝试启用。macOS 26.5 起系统不让程序启用第三方输入法，这时由收尾步骤打开设置引导。
"$HOME/Library/Input Methods/Suzu.app/Contents/Helpers/suzu-input-source" install || true
exit 0
POSTINSTALL
chmod +x "$OUT_DIR/scripts/postinstall"

PKG_ID="izumiii.suzu.inputmethod.Suzu.pkg"

# 收尾步骤是一个不含文件的组件包，只带 postinstall，排在本体之后执行：
# 首次安装时打开设置引导（添加输入法、辅助功能、下载模型），升级时什么都不做。
FINISH_SCRIPTS="$OUT_DIR/finish-scripts"
mkdir -p "$FINISH_SCRIPTS"
cat > "$FINISH_SCRIPTS/postinstall" <<'FINISH'
#!/usr/bin/env bash
"$HOME/Library/Input Methods/Suzu.app/Contents/Helpers/suzu-input-source" finish || true
exit 0
FINISH
chmod +x "$FINISH_SCRIPTS/postinstall"
pkgbuild --nopayload --scripts "$FINISH_SCRIPTS" --identifier "$PKG_ID.finish" --version "$VERSION" \
  "$OUT_DIR/components/Suzu-finish.pkg" >/dev/null

COMPONENT_PKG="$OUT_DIR/components/Suzu-component.pkg"
PKG_PATH="$OUT_DIR/Suzu-${VERSION}.pkg"
echo "[4/5] 生成安装包：${PKG_PATH}（安装到当前用户的 ~/Library/Input Methods）..."
# 家目录域里，安装位置按用户家目录解析：/Library/Input Methods 落到 ~/Library/Input Methods
pkgbuild \
  --component "$STAGED_APP" \
  --install-location "/Library/Input Methods" \
  --scripts "$OUT_DIR/scripts" \
  --identifier "$PKG_ID" \
  --version "$VERSION" \
  "$COMPONENT_PKG"

ARCHS="$(lipo -archs "$STAGED_APP/Contents/MacOS/Suzu" | tr ' ' ',')"
MIN_OS="$(/usr/libexec/PlistBuddy -c 'Print :LSMinimumSystemVersion' "$STAGED_APP/Contents/Info.plist" 2>/dev/null || echo "15.0")"
cat > "$OUT_DIR/components/Distribution" <<DIST
<?xml version="1.0" encoding="utf-8"?>
<installer-gui-script minSpecVersion="2">
  <title>Suzu 输入法</title>
  <options customize="never" require-scripts="false" hostArchitectures="${ARCHS}"/>
  <domains enable_anywhere="false" enable_currentUserHome="true" enable_localSystem="false"/>
  <allowed-os-versions><os-version min="${MIN_OS}"/></allowed-os-versions>
  <choices-outline>
    <line choice="suzu"/>
    <line choice="finish"/>
  </choices-outline>
  <choice id="suzu" visible="false"><pkg-ref id="${PKG_ID}"/></choice>
  <choice id="finish" visible="false"><pkg-ref id="${PKG_ID}.finish"/></choice>
  <pkg-ref id="${PKG_ID}" version="${VERSION}" onConclusion="none">Suzu-component.pkg</pkg-ref>
  <pkg-ref id="${PKG_ID}.finish" version="${VERSION}">Suzu-finish.pkg</pkg-ref>
</installer-gui-script>
DIST

PRODUCTBUILD_ARGS=(--distribution "$OUT_DIR/components/Distribution" --package-path "$OUT_DIR/components")
if [[ "$MODE" == "release" && -n "${SUZU_INSTALLER_IDENTITY:-}" ]]; then
  PRODUCTBUILD_ARGS+=(--sign "$SUZU_INSTALLER_IDENTITY")
fi
productbuild "${PRODUCTBUILD_ARGS[@]}" "$PKG_PATH"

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
