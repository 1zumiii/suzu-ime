import SwiftUI

/// 设置页面共用的居中内容栏。页头、表单、自绘页面和底栏都照这个宽度对齐；默认窗口下占满，两侧各留 24。
struct SettingsColumn: ViewModifier {
    static let width: CGFloat = 960
    static let gutter: CGFloat = 24

    func body(content: Content) -> some View {
        content
            .frame(maxWidth: Self.width)
            .padding(.horizontal, Self.gutter)
            .frame(maxWidth: .infinity)
    }
}

/// 一行设置：左边是名称和说明，右边的控件对整行居中
struct SettingsRow<Control: View>: View {
    let title: String
    var help = ""
    @ViewBuilder let control: Control

    var body: some View {
        LabeledContent {
            control
        } label: {
            Text(title)
            if !help.isEmpty { Text(help).fixedSize(horizontal: false, vertical: true) }
        }
    }
}

extension View {
    func settingsColumn() -> some View { modifier(SettingsColumn()) }

    /// 设置页面的卡片底
    func settingsCard(radius: CGFloat = 12) -> some View {
        background(StudioLook.card, in: RoundedRectangle(cornerRadius: radius))
            .overlay(RoundedRectangle(cornerRadius: radius).strokeBorder(StudioLook.line, lineWidth: 1))
    }
}

/// 一屏里会重复出现的主要操作：平时只有描边，鼠标移到卡片上才填满
struct CardActionStyle: ButtonStyle {
    var lit = false
    @Environment(\.isEnabled) private var enabled

    func makeBody(configuration: Configuration) -> some View {
        let shape = RoundedRectangle(cornerRadius: 6), on = lit && enabled
        configuration.label
            .font(.system(size: 12.5, weight: .medium))
            .foregroundStyle(on ? Color.white : SyzygyTheme.accent)
            .padding(.horizontal, 11)
            .frame(height: 24)
            .background(SyzygyTheme.accent.opacity(on ? 1 : 0.10), in: shape)
            .overlay(shape.strokeBorder(SyzygyTheme.accent.opacity(on ? 0 : 0.38), lineWidth: 1))
            .opacity(enabled ? (configuration.isPressed ? 0.75 : 1) : 0.45)
            .contentShape(shape)
    }
}

/// 输入框，与绘境里的一样凹下去，正在编辑时描边变亮
private struct StudioInput: ViewModifier {
    @FocusState private var focused: Bool

    func body(content: Content) -> some View {
        content
            .textFieldStyle(.plain)
            .focused($focused)
            .padding(.horizontal, 7)
            .padding(.vertical, 4)
            .studioField(focused: focused)
    }
}

extension View {
    func studioInput() -> some View { modifier(StudioInput()) }
}

/// 设置页面的分组表单。系统分组样式的卡片最宽 704，不能调整，所以自己排版，字号与系统一致，行距比系统宽松。
struct SettingsFormStyle: FormStyle {
    /// 卡片里的文字离边多远，组标题和脚注也按它对齐
    private static let inset: CGFloat = 16

    func makeBody(configuration: Configuration) -> some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 0) {
                Group(sections: configuration.content) { sections in
                ForEach(sections) { section in
                    if section.header.isEmpty, section.id == sections.first?.id { Color.clear.frame(height: 20) }   // 没有标题的第一张卡片不贴着页头
                    if !section.header.isEmpty {
                        HStack { section.header }
                            .font(.pageHeadline)
                            .frame(maxWidth: .infinity, alignment: .leading)
                            .padding(.horizontal, Self.inset)
                            .padding(.top, 20)
                            .padding(.bottom, 10)
                    }
                    if !section.content.isEmpty { card(section.content) }
                    if !section.footer.isEmpty {
                        VStack(alignment: .leading) { section.footer }
                            .font(.pageSubheadline)
                            .foregroundStyle(.secondary)
                            .frame(maxWidth: .infinity, alignment: .leading)
                            .padding(.horizontal, Self.inset)
                            .padding(.top, 10)
                    }
                    Color.clear.frame(height: 10)
                }
                }
            }
            .settingsColumn()
            .padding(.bottom, 10)
        }
        .font(.pageBody)
        .labeledContentStyle(SettingsRowStyle())
        .toggleStyle(SettingsToggleStyle())
    }

    private func card(_ rows: SubviewsCollection) -> some View {
        VStack(alignment: .leading, spacing: 0) {
            ForEach(rows) { row in
                if row.id != rows.first?.id {
                    StudioLook.line.opacity(0.7).frame(height: 1).padding(.horizontal, Self.inset)
                }
                row.frame(maxWidth: .infinity, alignment: .leading).padding(.horizontal, Self.inset).padding(.vertical, 13)
            }
        }
        .settingsCard()
    }
}

/// 行标题：第一段是名称，其余各段是说明
private struct SettingsRowLabel<Label: View>: View {
    let label: Label

    var body: some View {
        VStack(alignment: .leading, spacing: 3) {
            Group(subviews: label) { parts in
                parts.first
                ForEach(parts.dropFirst()) { $0.font(.pageSubheadline).foregroundStyle(.secondary) }
            }
        }
    }
}

private struct SettingsRowStyle: LabeledContentStyle {
    func makeBody(configuration: Configuration) -> some View {
        HStack {
            SettingsRowLabel(label: configuration.label)
            Spacer(minLength: 8)
            // 按钮等控件比文字高，收掉多出的部分，行高与纯文字行接近
            configuration.content.foregroundStyle(.secondary).padding(.vertical, -3)
        }
    }
}

private struct SettingsToggleStyle: ToggleStyle {
    func makeBody(configuration: Configuration) -> some View {
        HStack {
            SettingsRowLabel(label: configuration.label)
            Spacer(minLength: 8)
            Toggle(isOn: configuration.$isOn) { configuration.label }
                .labelsHidden()
                .toggleStyle(.switch)
                .controlSize(.mini)
        }
    }
}
