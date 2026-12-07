import SwiftUI

// MARK: - 快捷键与工具（只读清单）

/// 一个功能：名称、按键（多个时任按其一）、说明。按键按 Suzu 默认方案（雾凇拼音）列出。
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

private let shortcutGroups: [ShortcutGroup] = [
    ShortcutGroup(title: String(localized: "选词与翻页"), items: [
        ShortcutItem(label: String(localized: "选词"), keys: ["1–9", "0"], help: String(localized: "选当前页对应位置的候选。")),
        ShortcutItem(label: String(localized: "上屏高亮的候选"), keys: ["空格"], help: ""),
        ShortcutItem(label: String(localized: "翻页"), keys: ["-", "=", "Page Up", "Page Down"], help: String(localized: "- 与 Page Up 向前，= 与 Page Down 向后。")),
        ShortcutItem(label: String(localized: "移动高亮"), keys: ["↑", "↓"], help: ""),
        ShortcutItem(label: String(localized: "以词定字"), keys: ["[", "]"], help: String(localized: "[ 上屏高亮候选的第一个字，] 上屏最后一个字。")),
        ShortcutItem(label: String(localized: "上屏原始输入"), keys: ["回车"], help: String(localized: "上屏打出的字母，不转换。")),
        ShortcutItem(label: String(localized: "删除一个音节"), keys: ["⌃退格"], help: ""),
        ShortcutItem(label: String(localized: "取消输入"), keys: ["Esc"], help: ""),
    ]),
    ShortcutGroup(title: String(localized: "删词与降频"), items: [
        ShortcutItem(label: String(localized: "删词"), keys: ["⌃D"], help: String(localized: "高亮的候选以后不再出现。")),
        ShortcutItem(label: String(localized: "隐藏"), keys: ["⌃X"], help: String(localized: "高亮的候选在这个拼音下不再出现，其他拼音照常。")),
        ShortcutItem(label: String(localized: "降频"), keys: ["⌃J"], help: String(localized: "高亮的候选在这个拼音下排到第 4 位以后。")),
        ShortcutItem(label: String(localized: "删除学到的词"), keys: ["⌃Delete"], help: String(localized: "从用户词库删除高亮的候选，或降低它的词频。")),
        ShortcutItem(label: String(localized: "撤销刚学的词"), keys: ["退格"], help: String(localized: "上屏后紧接着按退格，这次上屏不计入用户词库。")),
    ], footer: String(localized: "有些应用会先占用 ⌃D 这类快捷键，输入法收不到。这时可以改用 ⌃Delete。")),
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
    var body: some View {
        Form {
            ForEach(shortcutGroups) { group in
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
        .formStyle(.grouped)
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
