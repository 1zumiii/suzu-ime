#!/usr/bin/env bash
# Suzu macOS 客户端开发期安装脚本：
# 1. 优先使用固定本地开发证书签名（避免 ad-hoc 重签改变 cdhash 导致辅助功能 AX 授权失效）；
# 2. 同目录原子换包（ditto -> .Suzu.app.new -> 签名校验 -> mv 换入 Suzu.app）；
# 3. killall Suzu 后绝不手动 open，改用 TISSelectInputSource 切换一次输入源触发系统按需拉起。
#
# 用法：
#   macos/scripts/install_dev.sh [build/Suzu.app 路径]
# 可选环境变量：
#   SUZU_SIGN_IDENTITY  覆盖签名证书名（默认优先 "Suzu Local Dev Signing"，未找到时回退 "-"）
#   SUZU_SKIP_SWITCH=1  跳过自动切换输入源

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"
SRC_APP="${1:-$REPO_ROOT/tmp/build-macos/Suzu.app}"
DST_DIR="$HOME/Library/Input Methods"
DST_APP="$DST_DIR/Suzu.app"
STAGE_APP="$DST_DIR/.Suzu.app.new"
BACKUP_APP="$DST_DIR/.Suzu.app.old"
DEFAULT_CERT="Suzu Local Dev Signing"
SUZU_TIS_ID="izumiii.suzu.inputmethod.Suzu.Hans"

if [[ ! -d "$SRC_APP" ]]; then
  echo "错误：未找到构建产物：$SRC_APP" >&2
  echo "请先执行：cmake --build tmp/build-macos" >&2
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
sign_target "$STAGE_APP/Contents/Helpers/suzu-input-source"
sign_target "$STAGE_APP"

codesign --verify --deep --strict "$STAGE_APP"

echo "[3/4] 原子换入 $DST_APP ..."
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

echo "[4/4] 结束旧进程并刷新输入源（不手动 open）..."
killall Suzu 2>/dev/null || true
killall SuzuSettings 2>/dev/null || true
sleep 0.3

if [[ "${SUZU_SKIP_SWITCH:-0}" != "1" ]] && command -v swift >/dev/null 2>&1; then
  swift - "$SUZU_TIS_ID" <<'SWIFT' || true
import Carbon
import Foundation

let targetID = CommandLine.arguments.count > 1 ? CommandLine.arguments[1] : "izumiii.suzu.inputmethod.Suzu.Hans"

func findSource(_ id: String) -> TISInputSource? {
    let props = [kTISPropertyInputSourceID as String: id] as CFDictionary
    guard let list = TISCreateInputSourceList(props, false)?.takeRetainedValue() as? [TISInputSource] else {
        return nil
    }
    return list.first
}

func currentSourceID() -> String? {
    guard let cur = TISCopyCurrentKeyboardInputSource()?.takeRetainedValue(),
          let raw = TISGetInputSourceProperty(cur, kTISPropertyInputSourceID) else {
        return nil
    }
    return Unmanaged<CFString>.fromOpaque(raw).takeUnretainedValue() as String
}

let before = currentSourceID() ?? ""
if let abc = findSource("com.apple.keylayout.ABC") ?? findSource("com.apple.keylayout.US") {
    _ = TISSelectInputSource(abc)
    usleep(300_000)
}
if before == targetID || before.hasPrefix("izumiii.suzu.inputmethod.Suzu") {
    if let suzu = findSource(targetID) {
        _ = TISSelectInputSource(suzu)
        print("已自动切换输入源：ABC -> \(targetID)")
    }
} else {
    print("当前输入源为 \(before.isEmpty ? "未知" : before)，下次切到 Suzu 时系统将按需启动新进程。")
}
SWIFT
fi

# Finder 常驻不退出，旧进程结束后不会重连新进程，重命名等输入框会直接按英文上屏。重启它，系统会自动拉起
/usr/bin/killall Finder 2>/dev/null || true

echo ""
echo "安装完成：$DST_APP"
codesign -dv --verbose=2 "$DST_APP" 2>&1 | grep -E '^(Authority|Identifier|CDHash|Signature)=' || true
echo ""
echo "注意："
echo "  - 微信、Notion、iTerm、Claude 等切换一次输入法即可重连新进程。"
echo "  - Antigravity、Codex (ChatGPT.app) 等长生命周期应用在 killall 后不会自动重连，需退出重开（Finder 已自动重启）。"
