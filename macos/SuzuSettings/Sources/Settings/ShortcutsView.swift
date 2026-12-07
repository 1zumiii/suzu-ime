import AppKit
import Carbon
import SwiftUI

// MARK: - 快捷键与工具

/// 一个功能：名称、只读按键或可编辑配置键、说明。
private struct ShortcutItem: Identifiable {
    let label: String
    let keys: [String]
    let help: String
    let settingKey: String?
    let defaultRimeKey: String?

    init(label: String, keys: [String], help: String) {
        self.label = label
        self.keys = keys
        self.help = help
        self.settingKey = nil
        self.defaultRimeKey = nil
    }

    init(label: String, settingKey: String, defaultRimeKey: String, help: String) {
        self.label = label
        self.keys = []
        self.help = help
        self.settingKey = settingKey
        self.defaultRimeKey = defaultRimeKey
    }

    var id: String { settingKey ?? label }
}

private struct ShortcutGroup: Identifiable {
    let title: String
    let items: [ShortcutItem]
    var footer: String?
    var id: String { title }
}

private let shortcutGroups: [ShortcutGroup] = [
    ShortcutGroup(title: String(localized: "选词与翻页"), items: [
        ShortcutItem(label: String(localized: "选词"), keys: ["1–9", "0"], help: String(localized: "选当前页对应位置的候选。")),
        ShortcutItem(label: String(localized: "上屏高亮的候选"), keys: ["空格"], help: ""),
        ShortcutItem(label: String(localized: "翻页"), keys: ["-", "=", "Page Up", "Page Down"], help: String(localized: "- 与 Page Up 向前，= 与 Page Down 向后。")),
        ShortcutItem(label: String(localized: "移动高亮"), keys: ["↑", "↓"], help: ""),
        ShortcutItem(
            label: String(localized: "以词定字（首字）"),
            settingKey: "key_binder/select_first_character",
            defaultRimeKey: "bracketleft",
            help: String(localized: "上屏高亮候选的第一个字。")
        ),
        ShortcutItem(
            label: String(localized: "以词定字（末字）"),
            settingKey: "key_binder/select_last_character",
            defaultRimeKey: "bracketright",
            help: String(localized: "上屏高亮候选的最后一个字。")
        ),
        ShortcutItem(label: String(localized: "上屏原始输入"), keys: ["回车"], help: String(localized: "上屏打出的字母，不转换。")),
        ShortcutItem(label: String(localized: "删除一个音节"), keys: ["⌃退格"], help: ""),
        ShortcutItem(label: String(localized: "取消输入"), keys: ["Esc"], help: ""),
    ]),
    ShortcutGroup(title: String(localized: "删词与降频"), items: [
        ShortcutItem(
            label: String(localized: "删词"),
            settingKey: "key_binder/drop_cand",
            defaultRimeKey: "Control+d",
            help: String(localized: "高亮的候选以后不再出现。")
        ),
        ShortcutItem(
            label: String(localized: "隐藏"),
            settingKey: "key_binder/hide_cand",
            defaultRimeKey: "Control+x",
            help: String(localized: "高亮的候选在这个拼音下不再出现，其他拼音照常。")
        ),
        ShortcutItem(
            label: String(localized: "降频"),
            settingKey: "key_binder/turn_down_cand",
            defaultRimeKey: "Control+j",
            help: String(localized: "高亮的候选在这个拼音下排到第 4 位以后。")
        ),
        ShortcutItem(label: String(localized: "删除学到的词"), keys: ["⌃Delete"], help: String(localized: "从用户词库删除高亮的候选，或降低它的词频。")),
        ShortcutItem(label: String(localized: "撤销刚学的词"), keys: ["退格"], help: String(localized: "上屏后紧接着按退格，这次上屏不计入用户词库。")),
    ], footer: String(localized: "点击快捷键即可修改，修改后立即生效。若 ⌃D 在部分应用中被占用，可改为其他组合键。")),
    ShortcutGroup(title: String(localized: "开关"), items: [
        ShortcutItem(label: String(localized: "方案菜单"), keys: ["F4", "⌃`"], help: String(localized: "切换中英、全半角、简繁等。")),
        ShortcutItem(label: String(localized: "AI 排序开关"), keys: ["⌃⇧5"], help: String(localized: "只对当前输入框临时开关。")),
        ShortcutItem(label: String(localized: "中英标点"), keys: ["⌃⇧3"], help: ""),
        ShortcutItem(label: String(localized: "简繁切换"), keys: ["⌃⇧4"], help: ""),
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

struct ShortcutsView: View {
    @ObservedObject var store: SettingsStore
    @State private var recordingKey: String?
    @State private var recorderHint: String?
    @State private var keyMonitor: Any?

    var body: some View {
        Form {
            if let notice = recorderHint ?? store.shortcutErrorText {
                Section {
                    Label(notice, systemImage: "exclamationmark.triangle")
                        .font(.callout)
                        .foregroundStyle(.secondary)
                }
            }
            ForEach(shortcutGroups) { group in
                Section {
                    ForEach(group.items) { item in
                        if let settingKey = item.settingKey, let defKey = item.defaultRimeKey {
                            EditableShortcutRow(
                                label: item.label,
                                help: item.help,
                                currentRimeKey: store.shortcutValue(for: settingKey, fallback: defKey),
                                defaultRimeKey: store.shortcutDefault(for: settingKey, fallback: defKey),
                                isRecording: recordingKey == settingKey,
                                onToggleRecord: { toggleRecording(for: settingKey) },
                                onReset: {
                                    stopRecording()
                                    store.saveShortcut(settingKey, value: store.shortcutDefault(for: settingKey, fallback: defKey))
                                }
                            )
                        } else {
                            ShortcutRow(item: item)
                        }
                    }
                } header: {
                    Text(group.title)
                } footer: {
                    if let footer = group.footer { Text(footer) }
                }
            }
        }
        .formStyle(.grouped)
        .onDisappear {
            stopRecording()
        }
    }

    private func toggleRecording(for key: String) {
        if recordingKey == key {
            stopRecording()
            return
        }
        stopRecording()
        recorderHint = nil
        store.shortcutErrorText = nil
        recordingKey = key
        keyMonitor = NSEvent.addLocalMonitorForEvents(matching: .keyDown) { event in
            handleRecordedEvent(event, for: key)
            return nil
        }
    }

    private func stopRecording() {
        if let monitor = keyMonitor {
            NSEvent.removeMonitor(monitor)
            keyMonitor = nil
        }
        recordingKey = nil
    }

    private func handleRecordedEvent(_ event: NSEvent, for settingKey: String) {
        let flags = event.modifierFlags.intersection(.deviceIndependentFlagsMask)
        if event.keyCode == UInt16(kVK_Escape), flags.isEmpty {
            recorderHint = nil
            stopRecording()
            return
        }
        if flags.contains(.command) {
            recorderHint = String(localized: "不支持 ⌘ 组合键，请改用 ⌃、⌥ 或 ⇧。")
            return
        }
        guard let rimeKey = RimeShortcutFormatter.rimeString(from: event) else {
            recorderHint = String(localized: "该按键暂不支持，请按其他快捷键。")
            return
        }
        recorderHint = nil
        stopRecording()
        store.saveShortcut(settingKey, value: rimeKey)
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

    var body: some View {
        VStack(alignment: .leading, spacing: 3) {
            LabeledContent(label) {
                HStack(spacing: 6) {
                    Button(action: onToggleRecord) {
                        Text(isRecording ? String(localized: "按下快捷键…") : RimeShortcutFormatter.displayString(for: currentRimeKey))
                            .font(.system(.callout, design: .monospaced))
                            .padding(.horizontal, 8)
                            .padding(.vertical, 2)
                            .background(
                                isRecording ? Color.accentColor.opacity(0.18) : Color.secondary.opacity(0.12),
                                in: RoundedRectangle(cornerRadius: 5)
                            )
                            .overlay(
                                RoundedRectangle(cornerRadius: 5)
                                    .strokeBorder(isRecording ? Color.accentColor : Color.secondary.opacity(0.3))
                            )
                    }
                    .buttonStyle(.plain)
                    .help(isRecording ? String(localized: "按 Esc 取消") : String(localized: "点击修改快捷键"))

                    if currentRimeKey != defaultRimeKey {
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

/// 一个按键或输入示例，画成键帽样式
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
        "BackSpace": "退格", "Return": "回车", "Escape": "Esc", "space": "空格",
        "Page_Up": "Page Up", "Page_Down": "Page Down",
        "Left": "←", "Right": "→", "Up": "↑", "Down": "↓",
        "bracketleft": "[", "bracketright": "]", "minus": "-", "equal": "=", "grave": "`",
        "comma": ",", "period": ".", "slash": "/", "backslash": "\\", "semicolon": ";",
        "apostrophe": "'", "plus": "+", "underscore": "_",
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
