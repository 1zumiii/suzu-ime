import SwiftUI

// 属性栏的布局约定，新增设置时照着做，InspectorLayoutCheck 会逐个面板检查：
//
// 1. 一项设置占一行，直接放在 Section 里。行高、内边距和分隔线都由表单给，不自己写 VStack、Divider 或 padding。
// 2. 细节收进 fold。折叠组只套一层，展开后里面每一项仍各占一行，文字与组标题对齐。
// 3. 同一个 Section 里先放常用项，折叠组排在最后，免得组后面的行看着像组里的。
// 4. 开关带出的设置紧跟在开关下面，关掉时不显示。
// 5. 标题写得下一行。放不下就换短的说法，不缩小字号，也不挤掉数字框。
// 6. 数值一律用 sliderRow，颜色用 ColorRow，说明文字用 note。一排按钮或图标自成一行。

/// 可折叠的一组细节，默认收起。选别的元素再回来，展开与否保持不变。
/// 不用 DisclosureGroup：它把里面的控件全塞进同一行，行距和分隔线都没有
struct FoldGroup<Rows: View>: View {
    let studio: SceneStudio
    let title: String
    let summary: String
    @ViewBuilder let rows: () -> Rows

    @Environment(\.accessibilityReduceMotion) private var still
    static var inset: CGFloat { 16 }

    var body: some View {
        let open = studio.opensAll || studio.openGroups.contains(title)
        Button {
            withAnimation(still ? nil : .easeInOut(duration: 0.18)) { studio.setOpen(title, !open) }
        } label: {
            HStack(spacing: 0) {
                Image(systemName: "chevron.right")
                    .font(.caption.weight(.semibold))
                    .rotationEffect(.degrees(open ? 90 : 0))
                    .frame(width: Self.inset, alignment: .leading)
                Text(title)
                Spacer(minLength: 8)
                Text(summary).foregroundStyle(.secondary).lineLimit(1)
            }
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityLabel(title)
        .accessibilityValue([open ? String(localized: "已展开") : String(localized: "已收起"), summary].filter { !$0.isEmpty }.joined(separator: "，"))
        if open {
            Group { rows() }.padding(.leading, Self.inset)
        }
    }
}
