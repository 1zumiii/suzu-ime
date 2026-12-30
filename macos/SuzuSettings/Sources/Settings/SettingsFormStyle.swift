import SwiftUI

/// 设置页面共用的居中内容栏。表单、自绘页面和底栏都照这个宽度对齐；默认窗口下两侧各留 38，窄窗口时留 20。
struct SettingsColumn: ViewModifier {
    static let width: CGFloat = 780
    static let gutter: CGFloat = 20

    func body(content: Content) -> some View {
        content
            .frame(maxWidth: Self.width)
            .padding(.horizontal, Self.gutter)
            .frame(maxWidth: .infinity)
    }
}

extension View {
    func settingsColumn() -> some View { modifier(SettingsColumn()) }
}

/// 设置页面的分组表单。系统分组样式的卡片最宽 704，不能调整，所以自己排版，行距和字号与系统一致。
struct SettingsFormStyle: FormStyle {
    func makeBody(configuration: Configuration) -> some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 0) {
                ForEach(sections: configuration.content) { section in
                    if !section.header.isEmpty {
                        HStack { section.header }
                            .font(.headline)
                            .frame(maxWidth: .infinity, alignment: .leading)
                            .padding(.horizontal, 10)
                            .padding(.top, 20)
                            .padding(.bottom, 10)
                    }
                    if !section.content.isEmpty { card(section.content) }
                    if !section.footer.isEmpty {
                        VStack(alignment: .leading) { section.footer }
                            .font(.subheadline)
                            .foregroundStyle(.secondary)
                            .frame(maxWidth: .infinity, alignment: .leading)
                            .padding(.horizontal, 10)
                            .padding(.top, 10)
                    }
                    Color.clear.frame(height: 10)
                }
            }
            .settingsColumn()
            .padding(.bottom, 10)
        }
        .labeledContentStyle(SettingsRowStyle())
        .toggleStyle(SettingsToggleStyle())
    }

    private func card(_ rows: SubviewsCollection) -> some View {
        VStack(alignment: .leading, spacing: 0) {
            ForEach(rows) { row in
                if row.id != rows.first?.id {
                    Color.primary.opacity(0.06).frame(height: 1).padding(.horizontal, 10)
                }
                row.frame(maxWidth: .infinity, alignment: .leading).padding(10)
            }
        }
        .background(Color.primary.opacity(0.03), in: RoundedRectangle(cornerRadius: 12))
    }
}

/// 行标题：第一段是名称，其余各段是说明
private struct SettingsRowLabel<Label: View>: View {
    let label: Label

    var body: some View {
        VStack(alignment: .leading, spacing: 2) {
            Group(subviews: label) { parts in
                parts.first
                ForEach(parts.dropFirst()) { $0.font(.subheadline).foregroundStyle(.secondary) }
            }
        }
    }
}

private struct SettingsRowStyle: LabeledContentStyle {
    func makeBody(configuration: Configuration) -> some View {
        HStack(alignment: .firstTextBaseline) {
            SettingsRowLabel(label: configuration.label)
            Spacer(minLength: 8)
            // 按钮等控件比文字高，收掉多出的部分，行高与纯文字行接近
            configuration.content.foregroundStyle(.secondary).padding(.vertical, -3)
        }
    }
}

private struct SettingsToggleStyle: ToggleStyle {
    func makeBody(configuration: Configuration) -> some View {
        HStack(alignment: .firstTextBaseline) {
            SettingsRowLabel(label: configuration.label)
            Spacer(minLength: 8)
            Toggle(isOn: configuration.$isOn) { configuration.label }
                .labelsHidden()
                .toggleStyle(.switch)
                .controlSize(.mini)
        }
    }
}
