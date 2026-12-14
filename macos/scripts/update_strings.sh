#!/bin/bash
# 从设置 App 的 Swift 源码提取界面文案，更新 SuzuSettings/Resources/zh-Hans.lproj/Localizable.strings。
# 键是代码里的原文，值是界面实际显示的文字。润色时只改等号右边的值；
# 再次运行时已有的值保留不变，新文案追加到文件末尾，代码里已删除的条目会列出来。
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO="$(cd "$SCRIPT_DIR/../.." && pwd)"
STRINGS="$SCRIPT_DIR/../SuzuSettings/Resources/zh-Hans.lproj/Localizable.strings"
WORK="$REPO/tmp/strings-extract"

rm -rf "$WORK"
mkdir -p "$WORK" "$(dirname "$STRINGS")"
cd "$REPO"
SOURCES=(
  macos/Shared/Sources/AppearanceSettings.swift
  macos/Shared/Sources/AppUpdater.swift
  macos/SuzuSettings/Sources/App/SuzuSettingsApp.swift
  macos/SuzuSettings/Sources/App/SelfCheck.swift
  macos/SuzuSettings/Sources/Bridge/SettingsBridge.swift
  macos/SuzuSettings/Sources/Settings/SettingsStore.swift
  macos/SuzuSettings/Sources/Settings/SettingsRootView.swift
  macos/SuzuSettings/Sources/Settings/ReleaseNotes.swift
  macos/SuzuSettings/Sources/Settings/Components.swift
  macos/SuzuSettings/Sources/Settings/AppearanceView.swift
  macos/SuzuSettings/Sources/Settings/ParametersView.swift
  macos/SuzuSettings/Sources/Settings/EmojiMappingView.swift
  macos/SuzuSettings/Sources/Dicts/DictStore.swift
  macos/SuzuSettings/Sources/Dicts/DictsView.swift
  macos/SuzuSettings/Sources/Settings/ShortcutsView.swift
  macos/SuzuSettings/Sources/Settings/StatusView.swift
  macos/SuzuSettings/Sources/Models/ModelLibrary.swift
  macos/SuzuSettings/Sources/Models/RangeDownloader.swift
  macos/SuzuSettings/Sources/Models/ModelStore.swift
  macos/SuzuSettings/Sources/Models/ModelSettingsView.swift
  macos/SuzuSettings/Sources/Models/PleromaDownloads.swift
  macos/SuzuSettings/Sources/Models/PleromaView.swift
  macos/SuzuSettings/Sources/Migration/SquirrelMigrator.swift
  macos/SuzuSettings/Sources/Migration/MigrationView.swift
  macos/SuzuSettings/Sources/Setup/SetupGuideView.swift
)
swiftc -c -wmo -module-name SuzuSettings -swift-version 6 -target arm64-apple-macosx15.0 \
  -import-objc-header macos/Shared/Sources/SuzuCore-Bridging-Header.h -I input-core/include \
  -emit-localized-strings -emit-localized-strings-path "$WORK" -o "$WORK/SuzuSettings.o" "${SOURCES[@]}"

python3 -I - "$WORK" "$STRINGS" "${SOURCES[@]}" <<'PY'
import json, re, sys
from pathlib import Path

work, strings_path, sources = Path(sys.argv[1]), Path(sys.argv[2]), sys.argv[3:]
HAN = re.compile('[一-鿿]')
ESCAPES = {'n': chr(10), 't': chr(9)}

def unescape(s):
    return re.sub(r'\\(.)', lambda m: ESCAPES.get(m.group(1), m.group(1)), s)

def escape(s):
    return (s.replace(chr(92), chr(92) * 2).replace('"', chr(92) + '"')
             .replace(chr(10), chr(92) + 'n').replace(chr(9), chr(92) + 't'))

existing = {}
if strings_path.exists():
    pattern = re.compile(r'^"((?:[^"\\]|\\.)*)"\s*=\s*"((?:[^"\\]|\\.)*)";\s*$')
    for line in strings_path.read_text(encoding='utf-8').splitlines():
        m = pattern.match(line)
        if m:
            existing[unescape(m.group(1))] = unescape(m.group(2))

order, seen = [], set()
for source in sources:
    data = json.loads((work / (Path(source).stem + '.stringsdata')).read_text(encoding='utf-8'))
    entries = sorted(data['tables'].get('Localizable', []), key=lambda e: e['location']['startingLine'])
    keys = []
    for e in entries:
        if e['key'] not in seen and HAN.search(e['key']):
            seen.add(e['key'])
            keys.append(e['key'])
    if keys:
        order.append((Path(source).name, keys))

lines = ['/* Suzu 设置的界面文案。键是代码里的原文，润色时只改等号右边。',
         '   %@、%lld 等是程序填入的内容，要原样保留。由 macos/scripts/update_strings.sh 生成。 */', '']
added = 0
for name, keys in order:
    lines.append(f'/* {name} */')
    for key in keys:
        if key not in existing:
            added += 1
        lines.append(f'"{escape(key)}" = "{escape(existing.get(key, key))}";')
    lines.append('')
strings_path.write_text(chr(10).join(lines), encoding='utf-8')

stale = sorted(set(existing) - seen)
print(f'共 {len(seen)} 条，新增 {added} 条，保留已有译文 {len(seen) - added} 条。')
if stale:
    print('代码里已不再使用、已从文件移除的条目：')
    for key in stale:
        print('  ' + key)
PY
rm -rf "$WORK"
