import SwiftUI

// 属性栏的布局约定，新增设置时照着做，InspectorLayoutCheck 会逐个面板检查：
//
// 1. 一项设置占一行，直接放在 Section 里。行高、内边距和分隔线都由表单给，不自己写 VStack、Divider 或 padding。
// 2. 常用的直接平铺；不常用的精细控制收进 advanced，默认收起，没有可用项时不显示。展开后里面每一项仍各占一行。
//    能单独加上、移除的是效果，放在“＋”里，没加时不占地方。效果里不常用的几项也收进 advanced。
// 3. 顺序是常用、高级、各种效果。同一个 Section 里折叠组排在最后，免得组后面的行看着像组里的。
// 4. 开关带出的设置紧跟在开关下面，关掉时不显示。
// 5. 标题写得下一行。放不下就换短的说法，不缩小字号，也不挤掉数字框。
// 6. 数值一律用 sliderRow，颜色用 ColorRow，说明文字用 note。一排按钮或图标自成一行。

/// 可折叠的一组细节，默认收起。选别的元素再回来，展开与否保持不变。
/// 不用 DisclosureGroup：它把里面的控件全塞进同一行，行距和分隔线都没有
struct FoldGroup<Rows: View>: View {
    let studio: SceneStudio
    let title: String
    let summary: String
    var key: String?      // 记住展开与否用的名字，不给就用标题
    @ViewBuilder let rows: () -> Rows

    @Environment(\.accessibilityReduceMotion) private var still
    static var inset: CGFloat { 16 }

    var body: some View {
        let open = studio.opensAll || studio.openGroups.contains(key ?? title)
        Button {
            withAnimation(still ? nil : .easeInOut(duration: 0.18)) { studio.setOpen(key ?? title, !open) }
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

extension SceneStudio {
    /// 同一个元素的两种状态共用展开与否
    var foldKey: String {
        switch selected {
        case .text, .highlightText: "text"
        case .card, .highlight: "plate"
        case .part(let p): "\(p.kind)"
        default: "\(selected)"
        }
    }
}

extension AppearanceForm {
    /// 不常用的精细控制，默认收起。写在效果里时给出是哪种效果
    func advanced<Rows: View>(_ summary: String = "", in effect: String = "", @ViewBuilder rows: @escaping () -> Rows) -> some View {
        FoldGroup(studio: studio, title: String(localized: "高级"), summary: summary, key: "高级|\(studio.foldKey)|\(effect)", rows: rows)
    }

    /// 选中元素已经加上的效果；filter 可用于拆分为属性/动态两页
    @ViewBuilder func addOnSection<Rows: View>(
        title: LocalizedStringKey = "效果",
        filter: (AddOn) -> Bool = { _ in true },
        play: ((String) -> (() -> Void)?)? = nil,
        @ViewBuilder _ rows: @escaping (String) -> Rows
    ) -> some View {
        let on = studio.addOns.filter { studio.hasAddOn($0) && filter($0) }
        if !on.isEmpty {
            Section(title) {
                ForEach(on) { e in
                    EffectGroup(
                        studio: studio,
                        title: SceneStudio.effectTitle(e.id),
                        bare: e.bare,
                        keep: EffectKeeper(id: e.id) { [id = e.id] in studio.addOns.first { $0.id == id }.map(studio.keepAddOn) },
                        play: play?(e.id),
                        remove: { studio.setAddOn(e, false) }
                    ) { rows(e.id) }
                }
            }
            .disabled(!studio.addOnsEditable)
        }
    }

    /// 带透明度的颜色分成颜色和不透明度两行
    @ViewBuilder func colorRows(_ title: String, _ hex: String, _ set: @escaping (String) -> Void) -> some View {
        ColorRow(title: title, hex: SceneHex.opaque(hex) ?? "#FFFFFF", opacity: false) { set(SceneHex.recolor(hex, $0)) }
        opacityRow(hex, set)
    }

    func opacityRow(_ hex: String, _ set: @escaping (String) -> Void) -> some View {
        sliderRow(title: String(localized: "不透明度"), value: Binding(get: { (SceneHex.alpha(hex) * 100).rounded() }, set: { set(SceneHex.withOpacity(hex, $0)) }),
                  range: 0...100, step: 1, unit: "%")
    }
}
