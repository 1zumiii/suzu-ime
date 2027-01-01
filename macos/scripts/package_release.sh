#!/usr/bin/env bash
# Suzu macOS 客户端发布签名、Hardened Runtime、公证装订与 .pkg 打包脚本。
#
# 安装时由用户选位置：“仅为我安装”装到 ~/Library/Input Methods，不要管理员密码；
# “为所有用户安装”装到 /Library/Input Methods，要管理员授权。只在首次安装时选，已经装在一处的不能改装另一处（见 pkg_preinstall.sh）。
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
DYLIBS=()
while IFS= read -r -d '' dylib; do DYLIBS+=("$dylib"); done \
  < <(find "$STAGED_APP/Contents/Frameworks" -maxdepth 1 -type f -name '*.dylib' -print0)
for dylib in "${DYLIBS[@]}"; do
  codesign "${SIGN_FLAGS[@]}" "$dylib"
done

if [[ -d "$STAGED_APP/Contents/Helpers/SuzuSettings.app" ]]; then
  "$SCRIPT_DIR/../PasswordKeeper/sign.sh" "$SIGN_ID" "$STAGED_APP/Contents/Helpers/SuzuSettings.app/Contents/XPCServices/izumiii.suzu.password-keeper.xpc"
  codesign "${SIGN_FLAGS[@]}" "$STAGED_APP/Contents/Helpers/SuzuSettings.app"
fi
codesign "${SIGN_FLAGS[@]}" "$STAGED_APP/Contents/Helpers/SuzuSettingsLauncher.app"
codesign "${SIGN_FLAGS[@]}" "$STAGED_APP/Contents/Helpers/SuzuUpdater.app"
codesign "${SIGN_FLAGS[@]}" --identifier izumiii.suzu.input-source "$STAGED_APP/Contents/Helpers/suzu-input-source"
# 语音输入是正式版的功能，没有它多半是打包的机器缺 Rust
if [[ ! -x "$STAGED_APP/Contents/Helpers/suzu-voice" ]]; then
  echo "错误：应用包里没有语音进程 suzu-voice，请装好 Rust（rustup）重新构建" >&2
  exit 1
fi
codesign "${SIGN_FLAGS[@]}" --identifier izumiii.suzu.voice "$STAGED_APP/Contents/Helpers/suzu-voice"

APP_FLAGS=("${SIGN_FLAGS[@]}")
if [[ "$MODE" == "release" ]]; then
  APP_FLAGS=(--force --options runtime --timestamp --entitlements "$REPO_ROOT/macos/Shared/Resources/SuzuInput.entitlements" --sign "$SIGN_ID")
fi
codesign "${APP_FLAGS[@]}" "$STAGED_APP"

echo "[3/5] 校验签名完整性与 Team ID 一致性 ..."
codesign --verify --deep --strict --verbose=2 "$STAGED_APP"

team_of() {
  codesign -dv "$1" 2>&1 | awk -F= '/^TeamIdentifier=/{print $2}'
}
APP_TEAM="$(team_of "$STAGED_APP")"
for bin in "${DYLIBS[@]}" "$STAGED_APP/Contents/Helpers/SuzuSettings.app" "$STAGED_APP/Contents/Helpers/SuzuSettingsLauncher.app" "$STAGED_APP/Contents/Helpers/SuzuUpdater.app" "$STAGED_APP/Contents/Helpers/suzu-input-source" "$STAGED_APP/Contents/Helpers/suzu-voice"; do
  BIN_TEAM="$(team_of "$bin")"
  if [[ "$BIN_TEAM" != "$APP_TEAM" ]]; then
    echo "错误：TeamIdentifier 不一致：$bin ($BIN_TEAM) != Suzu.app ($APP_TEAM)" >&2
    exit 1
  fi
done
echo "TeamIdentifier 校验通过：$APP_TEAM"

# 两个组件包的脚本。keep_running.sh、stop_or_swap.sh 与开发安装脚本共用，pkg_location.sh 判断装在哪个位置、以哪个用户执行
cp "$SCRIPT_DIR/pkg_preinstall.sh" "$OUT_DIR/scripts/preinstall"
cp "$SCRIPT_DIR/pkg_postinstall.sh" "$OUT_DIR/scripts/postinstall"
cp "$SCRIPT_DIR/pkg_location.sh" "$SCRIPT_DIR/keep_running.sh" "$SCRIPT_DIR/stop_or_swap.sh" "$OUT_DIR/scripts/"

PKG_ID="izumiii.suzu.inputmethod.Suzu.pkg"

# 收尾步骤是一个不含文件的组件包，只带 postinstall，排在本体之后执行：
# 首次安装时打开设置引导（添加输入法、辅助功能、下载模型），升级时什么都不做。
FINISH_SCRIPTS="$OUT_DIR/finish-scripts"
mkdir -p "$FINISH_SCRIPTS"
cp "$SCRIPT_DIR/pkg_finish.sh" "$FINISH_SCRIPTS/postinstall"
cp "$SCRIPT_DIR/pkg_location.sh" "$FINISH_SCRIPTS/"
pkgbuild --nopayload --scripts "$FINISH_SCRIPTS" --identifier "$PKG_ID.finish" --version "$VERSION" \
  "$OUT_DIR/components/Suzu-finish.pkg" >/dev/null

COMPONENT_PKG="$OUT_DIR/components/Suzu-component.pkg"
PKG_PATH="$OUT_DIR/Suzu-${VERSION}.pkg"
echo "[4/5] 生成安装包：${PKG_PATH}..."
# 装到临时位置，由 postinstall 换入 Input Methods（原因见 suzu-input-source 的 BundleReplacer）。
# 选“仅为我安装”时，安装位置按用户家目录解析：/Library 落到 ~/Library
# 不许重定位，否则安装器会按包 ID 找到已装的 Suzu.app，直接覆盖它
BUNDLES="$OUT_DIR/components/bundles.plist"
pkgbuild --analyze --root "$OUT_DIR/payload" "$BUNDLES" >/dev/null
plutil -replace 0.BundleIsRelocatable -bool NO "$BUNDLES"
plutil -replace 0.BundleIsVersionChecked -bool NO "$BUNDLES"
pkgbuild \
  --root "$OUT_DIR/payload" \
  --component-plist "$BUNDLES" \
  --install-location "/Library/Application Support/SuzuInstaller" \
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
  <conclusion file="conclusion.html" mime-type="text/html"/>
  <domains enable_anywhere="false" enable_currentUserHome="true" enable_localSystem="true"/>
  <installation-check script="placeHint()"/>
  <script><![CDATA[
    // 安装器不能按现有的位置预选，打开时先告诉用户该选哪一项；选错了由 preinstall 拦下。命令行安装不提示。
    function placeHint() {
      var env = system.env || {};
      if (env.COMMAND_LINE_INSTALL) return true;
      var name = '/Library/Input Methods/Suzu.app';
      var place = '';
      if (system.files.fileExistsAtPath(env.HOME + name)) place = '仅为我安装';
      else if (system.files.fileExistsAtPath(name)) place = '为所有用户安装';
      if (!place) return true;
      my.result.title = '这台电脑上已经装有 Suzu';
      my.result.message = '现有的 Suzu 是“' + place + '”的。升级时，请在“安装位置”中选择同一项。';
      my.result.type = 'Warn';
      return false;
    }
  ]]></script>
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

mkdir -p "$OUT_DIR/resources"
cat > "$OUT_DIR/resources/conclusion.html" <<'HTML'
<!DOCTYPE html>
<html lang="zh-Hans">
<head><meta charset="utf-8"><style>:root{color-scheme:light dark}body{font:13px/1.6 -apple-system,sans-serif;margin:16px}</style></head>
<body>
<h3>Suzu 已安装</h3>
<p>如果这次是升级，已打开的应用（例如微信）可能无法用 Suzu 打字。遇到这种情况，请重新打开该应用。</p>
</body>
</html>
HTML

PRODUCTBUILD_ARGS=(--distribution "$OUT_DIR/components/Distribution" --package-path "$OUT_DIR/components" --resources "$OUT_DIR/resources")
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
