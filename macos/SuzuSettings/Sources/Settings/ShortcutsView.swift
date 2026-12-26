import AppKit
import Carbon
import SwiftUI

// MARK: - 快捷键与工具

private struct EditableShortcutSpec: Identifiable {
    let label: String
    let settingKey: String
    let defaultRimeKey: String
    let help: String
    var clearable = false      // 可以留空，不用按键
    var loneModifier = false   // 可以录单独的修饰键
    var id: String { settingKey }
}

private struct ShortcutItem: Identifiable {
    let label: String
    let keys: [String]
    let help: String
    var id: String { label }
}

private struct ShortcutGroup: Identifiable {
    let title: String
    let items: [ShortcutItem]
    var footer: String?
    var id: String { title }
}

private let editableShortcuts: [EditableShortcutSpec] = [
    EditableShortcutSpec(
        label: String(localized: "删词"),
        settingKey: "key_binder/drop_cand",
        defaultRimeKey: "Control+d",
        help: String(localized: "高亮的候选以后不再出现。")
    ),
    EditableShortcutSpec(
        label: String(localized: "隐藏"),
        settingKey: "key_binder/hide_cand",
        defaultRimeKey: "Control+x",
        help: String(localized: "高亮的候选在这个拼音下不再出现，其他拼音照常。")
    ),
    EditableShortcutSpec(
        label: String(localized: "降频"),
        settingKey: "key_binder/turn_down_cand",
        defaultRimeKey: "Control+j",
        help: String(localized: "高亮的候选在这个拼音下排到第 4 位以后。")
    ),
    EditableShortcutSpec(
        label: String(localized: "置顶"),
        settingKey: "key_binder/pin_cand",
        defaultRimeKey: "Control+t",
        help: String(localized: "高亮的候选在这个拼音下固定为首选，AI 排序不再改动；再按一次取消。")
    ),
    EditableShortcutSpec(
        label: String(localized: "删除学到的词"),
        settingKey: "key_binder/delete_candidate",
        defaultRimeKey: "Control+Delete",
        help: String(localized: "从用户词库删除高亮的候选，或降低它的词频。⌦ 是向后删除键，MacBook 键盘上按 fn+⌃+退格。")
    ),
    EditableShortcutSpec(
        label: String(localized: "以词定字（首字）"),
        settingKey: "key_binder/select_first_character",
        defaultRimeKey: "bracketleft",
        help: String(localized: "上屏高亮候选的第一个字。")
    ),
    EditableShortcutSpec(
        label: String(localized: "以词定字（末字）"),
        settingKey: "key_binder/select_last_character",
        defaultRimeKey: "bracketright",
        help: String(localized: "上屏高亮候选的最后一个字。")
    ),
    EditableShortcutSpec(
        label: String(localized: "中英切换"),
        settingKey: "key_binder/toggle_ascii_mode",
        defaultRimeKey: "Shift",
        help: String(localized: "输入中切换会把已打的字母上屏。可以录制单独的 ⇧、⌃ 或 ⌥，也可以录制组合键或 F 键。单独的键短按才切换。"),
        loneModifier: true
    ),
    EditableShortcutSpec(
        label: String(localized: "中英标点"),
        settingKey: "key_binder/toggle_ascii_punct",
        defaultRimeKey: "Control+Shift+3",
        help: ""
    ),
    EditableShortcutSpec(
        label: String(localized: "全半角切换"),
        settingKey: "key_binder/toggle_full_shape",
        defaultRimeKey: "",
        help: "",
        clearable: true
    ),
    EditableShortcutSpec(
        label: String(localized: "简繁切换"),
        settingKey: "key_binder/toggle_traditionalization",
        defaultRimeKey: "Control+Shift+4",
        help: ""
    ),
    EditableShortcutSpec(
        label: String(localized: "AI 排序开关"),
        settingKey: "key_binder/toggle_ai_rerank",
        defaultRimeKey: "Control+Shift+5",
        help: String(localized: "只对当前输入框临时开关 AI 排序。")
    ),
    EditableShortcutSpec(
        label: String(localized: "方案菜单"),
        settingKey: "key_binder/switcher",
        defaultRimeKey: "Control+Alt+grave",
        help: String(localized: "打开方案菜单，切换中英、全半角、简繁等。F4 也可打开。")
    ),
]

private let readonlyShortcutGroups: [ShortcutGroup] = [
    ShortcutGroup(title: String(localized: "选词与翻页"), items: [
        ShortcutItem(label: String(localized: "选词"), keys: ["1–9", "0"], help: ""),
        ShortcutItem(label: String(localized: "上屏高亮的候选"), keys: ["空格"], help: ""),
        ShortcutItem(label: String(localized: "翻页"), keys: ["-", "=", "Page Up", "Page Down"], help: String(localized: "- 与 Page Up 向前，= 与 Page Down 向后。")),
        ShortcutItem(label: String(localized: "移动高亮"), keys: ["↑", "↓"], help: ""),
        ShortcutItem(label: String(localized: "上屏原始输入"), keys: ["回车"], help: ""),
        ShortcutItem(label: String(localized: "删除一个音节"), keys: ["⌃退格"], help: ""),
        ShortcutItem(label: String(localized: "取消输入"), keys: ["Esc"], help: ""),
        ShortcutItem(label: String(localized: "撤销刚学的词"), keys: ["退格"], help: String(localized: "上屏后马上按，这次上屏不计入用户词库。")),
    ]),
    ShortcutGroup(title: String(localized: "输入工具"), items: [
        ShortcutItem(label: String(localized: "日期与时间"), keys: ["rq", "sj", "xq", "dt", "ts"], help: String(localized: "日期、时间、星期、ISO 8601 时间、时间戳。rqzh 为中文日期，rqen 为英文日期，这两个和同拼音的词一起排。")),
        ShortcutItem(label: String(localized: "农历"), keys: ["nl"], help: String(localized: "今天的农历。和同拼音的词一起排，可能要翻页。")),
        ShortcutItem(label: String(localized: "公历转农历"), keys: ["N20261207"], help: String(localized: "N 后接 8 位日期。")),
        ShortcutItem(label: String(localized: "计算器"), keys: ["cC1+2*3"], help: String(localized: "cC 后接算式。")),
        ShortcutItem(label: String(localized: "金额大写"), keys: ["R1234.5"], help: String(localized: "R 后接数字，给出数字与金额的大小写。")),
        ShortcutItem(label: String(localized: "Unicode"), keys: ["U62fc"], help: String(localized: "U 后接十六进制码位。")),
        ShortcutItem(label: String(localized: "UUID"), keys: ["uuid"], help: ""),
        ShortcutItem(label: String(localized: "符号"), keys: ["v1", "vjt"], help: String(localized: "v 后接数字或拼音缩写，例如 vjt 是箭头。")),
        ShortcutItem(label: String(localized: "部件拆字"), keys: ["uUmumu"], help: String(localized: "uU 后接各部件的拼音，例如 uUmumu 的候选里有“林”和“相”。")),
        ShortcutItem(label: String(localized: "部件辅码"), keys: ["lin`m"], help: String(localized: "拼音后加 ` 和部件拼音的首字母，筛出含这个部件的字。")),
    ]),
]

@MainActor
private final class ShortcutRecorder: ObservableObject {
    @Published var recordingKey: String?
    @Published var hintText: String?
    nonisolated(unsafe) private var monitor: Any?
    private var lone = LoneModifier()

    func toggle(for key: String, loneModifier: Bool, onRecorded: @escaping (String) -> Void) {
        if recordingKey == key {
            stop()
            return
        }
        stop()
        hintText = nil
        lone = LoneModifier()
        recordingKey = key
        NSApp.activate(ignoringOtherApps: true)
        monitor = NSEvent.addLocalMonitorForEvents(matching: [.keyDown, .flagsChanged]) { [weak self] event in
            guard let self else { return event }
            let flags = event.modifierFlags.intersection(.deviceIndependentFlagsMask)
            if event.type == .flagsChanged {
                guard loneModifier else { return event }
                guard let mod = LoneModifier.keys.first(where: { $0.code == event.keyCode }) else {
                    self.lone.used()
                    return event
                }
                if self.lone.changed(code: mod.code, flag: mod.flag, flags: flags, now: event.timestamp) != nil {
                    self.hintText = nil
                    self.stop()
                    onRecorded(mod.name)
                }
                return event
            }
            self.lone.used()
            if event.keyCode == UInt16(kVK_Escape), flags.isEmpty {
                self.hintText = nil
                self.stop()
                return nil
            }
            if flags.contains(.command) {
                // 让主菜单和第一响应者处理 ⌘ 快捷键，不把它们录成输入法按键。
                self.stop()
                return event
            }
            guard let rimeKey = RimeShortcutFormatter.rimeString(from: event) else {
                self.hintText = String(localized: "该按键暂不支持，请按其他快捷键。")
                return nil
            }
            self.hintText = nil
            self.stop()
            onRecorded(rimeKey)
            return nil
        }
    }

    func stop() {
        if let monitor {
            NSEvent.removeMonitor(monitor)
            self.monitor = nil
        }
        recordingKey = nil
    }

    deinit {
        if let monitor {
            NSEvent.removeMonitor(monitor)
        }
    }
}

struct ShortcutsView: View {
    @ObservedObject var store: SettingsStore
    @StateObject private var recorder = ShortcutRecorder()

    var body: some View {
        SettingsForm {
            if let notice = recorder.hintText ?? store.shortcutErrorText {
                Section {
                    Label(notice, systemImage: "exclamationmark.triangle")
                        .font(.callout)
                        .foregroundStyle(.secondary)
                }
            }

            Section {
                ForEach(editableShortcuts) { item in
                    let current = store.shortcutValue(for: item.settingKey, fallback: item.defaultRimeKey)
                    let def = store.shortcutDefault(for: item.settingKey, fallback: item.defaultRimeKey)
                    EditableShortcutRow(
                        label: item.label,
                        help: item.help,
                        currentRimeKey: current,
                        defaultRimeKey: def,
                        isRecording: recorder.recordingKey == item.settingKey,
                        onToggleRecord: {
                            store.shortcutErrorText = nil
                            recorder.toggle(for: item.settingKey, loneModifier: item.loneModifier) { newKey in
                                store.saveShortcut(item.settingKey, value: newKey)
                            }
                        },
                        onReset: {
                            recorder.stop()
                            store.saveShortcut(item.settingKey, value: def)
                        },
                        onClear: item.clearable && !current.isEmpty ? {
                            recorder.stop()
                            store.saveShortcut(item.settingKey, value: "")
                        } : nil
                    )
                }
            } header: {
                Text("自定义快捷键")
            }

            ForEach(readonlyShortcutGroups) { group in
                Section {
                    ForEach(group.items) { item in
                        ShortcutRow(item: item)
                    }
                } header: {
                    Text(group.title)
                } footer: {
                    if let footer = group.footer { Text(footer) }
                }
            }
        }
        .onDisappear {
            recorder.stop()
        }
    }
}

private struct ShortcutRow: View {
    let item: ShortcutItem

    var body: some View {
        VStack(alignment: .leading, spacing: 3) {
            LabeledContent(item.label) {
                HStack(spacing: 4) {
                    ForEach(item.keys, id: \.self) { KeyCap(text: $0) }
                }
            }
            if !item.help.isEmpty {
                Text(item.help)
                    .font(.caption)
                    .foregroundStyle(.secondary)
                    .fixedSize(horizontal: false, vertical: true)
            }
        }
        .padding(.vertical, 2)
    }
}

private struct EditableShortcutRow: View {
    let label: String
    let help: String
    let currentRimeKey: String
    let defaultRimeKey: String
    let isRecording: Bool
    let onToggleRecord: () -> Void
    let onReset: () -> Void
    let onClear: (() -> Void)?

    var body: some View {
        VStack(alignment: .leading, spacing: 3) {
            LabeledContent(label) {
                HStack(spacing: 6) {
                    if isRecording {
                        Button(action: onToggleRecord) {
                            Text("按下快捷键…")
                                .font(.system(.callout, design: .monospaced))
                                .frame(minWidth: 88)
                        }
                        .buttonStyle(.borderedProminent)
                        .controlSize(.small)
                        .help(String(localized: "按 Esc 取消"))
                    } else {
                        Button(action: onToggleRecord) {
                            Text(currentRimeKey.isEmpty ? String(localized: "未设置") : RimeShortcutFormatter.displayString(for: currentRimeKey))
                                .font(.system(.callout, design: .monospaced))
                                .frame(minWidth: 52)
                        }
                        .buttonStyle(.bordered)
                        .controlSize(.small)
                        .help(String(localized: "点击修改快捷键"))
                    }

                    if let onClear {
                        Button(action: onClear) {
                            Image(systemName: "xmark")
                                .font(.caption)
                        }
                        .buttonStyle(.borderless)
                        .foregroundStyle(.secondary)
                        .help(String(localized: "清空快捷键"))
                    }

                    if currentRimeKey != defaultRimeKey, !defaultRimeKey.isEmpty {
                        Button(action: onReset) {
                            Image(systemName: "arrow.uturn.backward")
                                .font(.caption)
                        }
                        .buttonStyle(.borderless)
                        .foregroundStyle(.secondary)
                        .help(String(localized: "恢复默认"))
                    }
                }
            }
            if !help.isEmpty {
                Text(help)
                    .font(.caption)
                    .foregroundStyle(.secondary)
                    .fixedSize(horizontal: false, vertical: true)
            }
        }
        .padding(.vertical, 2)
    }
}

/// 一个按键或输入示例，画成只读键帽样式
private struct KeyCap: View {
    let text: String

    var body: some View {
        Text(text)
            .font(.system(.callout, design: .monospaced))
            .padding(.horizontal, 6)
            .padding(.vertical, 1)
            .background(Color.secondary.opacity(0.12), in: RoundedRectangle(cornerRadius: 5))
            .overlay(RoundedRectangle(cornerRadius: 5).strokeBorder(Color.secondary.opacity(0.25)))
            .textSelection(.enabled)
    }
}

// MARK: - Rime 按键串转换与展示

private enum RimeShortcutFormatter {
    private static let nonPrintingNames: [UInt16: String] = [
        UInt16(kVK_Delete): "BackSpace",
        UInt16(kVK_Tab): "Tab",
        UInt16(kVK_Return): "Return",
        UInt16(kVK_ForwardDelete): "Delete",
        UInt16(kVK_Home): "Home",
        UInt16(kVK_LeftArrow): "Left",
        UInt16(kVK_UpArrow): "Up",
        UInt16(kVK_RightArrow): "Right",
        UInt16(kVK_DownArrow): "Down",
        UInt16(kVK_PageUp): "Page_Up",
        UInt16(kVK_PageDown): "Page_Down",
        UInt16(kVK_End): "End",
        UInt16(kVK_F1): "F1", UInt16(kVK_F2): "F2", UInt16(kVK_F3): "F3", UInt16(kVK_F4): "F4",
        UInt16(kVK_F5): "F5", UInt16(kVK_F6): "F6", UInt16(kVK_F7): "F7", UInt16(kVK_F8): "F8",
        UInt16(kVK_F9): "F9", UInt16(kVK_F10): "F10", UInt16(kVK_F11): "F11", UInt16(kVK_F12): "F12",
    ]

    private static let asciiKeyNames: [Character: String] = [
        " ": "space", "!": "exclam", "\"": "quotedbl", "#": "numbersign", "$": "dollar",
        "%": "percent", "&": "ampersand", "'": "apostrophe", "(": "parenleft", ")": "parenright",
        "*": "asterisk", "+": "plus", ",": "comma", "-": "minus", ".": "period", "/": "slash",
        ":": "colon", ";": "semicolon", "<": "less", "=": "equal", ">": "greater", "?": "question",
        "@": "at", "[": "bracketleft", "\\": "backslash", "]": "bracketright", "^": "asciicircum",
        "_": "underscore", "`": "grave", "{": "braceleft", "|": "bar", "}": "braceright", "~": "asciitilde",
    ]

    private static let displayNames: [String: String] = [
        "BackSpace": "退格", "Delete": "⌦", "Return": "回车", "Escape": "Esc", "space": "空格",
        "Page_Up": "Page Up", "Page_Down": "Page Down",
        "Left": "←", "Right": "→", "Up": "↑", "Down": "↓",
        "bracketleft": "[", "bracketright": "]", "minus": "-", "equal": "=", "grave": "`",
        "comma": ",", "period": ".", "slash": "/", "backslash": "\\", "semicolon": ";",
        "apostrophe": "'", "plus": "+", "underscore": "_",
        "Shift": "⇧ Shift", "Control": "⌃ Control", "Alt": "⌥ Option",
    ]

    static func rimeString(from event: NSEvent) -> String? {
        let flags = event.modifierFlags.intersection(.deviceIndependentFlagsMask)
        guard !flags.contains(.command) else { return nil }

        let keyName: String
        if let special = nonPrintingNames[event.keyCode] {
            keyName = special
        } else {
            let hasShortcutMod = !flags.intersection([.control, .option]).isEmpty
            let text = hasShortcutMod ? event.charactersIgnoringModifiers : (event.characters ?? event.charactersIgnoringModifiers)
            guard let text, text.count == 1, let ch = text.first,
                  let scalar = ch.unicodeScalars.first,
                  scalar.value >= 0x20 && scalar.value < 0x7f else {
                return nil
            }
            if let mapped = asciiKeyNames[ch] {
                keyName = mapped
            } else {
                keyName = String(ch)
            }
        }

        var parts: [String] = []
        if flags.contains(.control) { parts.append("Control") }
        if flags.contains(.option) { parts.append("Alt") }
        if flags.contains(.shift) { parts.append("Shift") }
        parts.append(keyName)
        return parts.joined(separator: "+")
    }

    static func displayString(for rimeKey: String) -> String {
        let stripped = rimeKey.trimmingCharacters(in: CharacterSet(charactersIn: "{} "))
        guard !stripped.isEmpty else { return "" }
        let parts = stripped.split(separator: "+").map(String.init)
        guard let last = parts.last else { return stripped }

        var mods = ""
        for p in parts.dropLast() {
            switch p {
            case "Control": mods += "⌃"
            case "Alt": mods += "⌥"
            case "Shift": mods += "⇧"
            case "Super": mods += "⌘"
            default: break
            }
        }

        let keyLabel: String
        if let mapped = displayNames[last] {
            keyLabel = mapped
        } else if last.count == 1, let ch = last.first, ch.isASCII && ch.isLetter, !mods.isEmpty {
            keyLabel = last.uppercased()
        } else {
            keyLabel = last
        }
        return mods + keyLabel
    }
}
