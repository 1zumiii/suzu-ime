import AppKit
import SwiftUI

/// 属性检视器的两个页签：第一页偏常规/外观，第二页偏动态/效果（单页元素不展示切换条）
enum InspectorTab: String, CaseIterable {
    case primary, secondary
}

extension SceneStudio {
    /// 当前选中元素有没有双页签，以及页签标题和右侧徽标计数
    var inspectorTabs: (first: String, firstCount: Int, second: String, secondCount: Int)? {
        switch selected {
        case .part:
            let on = addOns.filter(hasAddOn)
            let renderCount = on.filter { !Self.isMotionAddOn($0.id) }.count
            let motionCount = on.filter { Self.isMotionAddOn($0.id) }.count
            return (String(localized: "属性"), renderCount, String(localized: "动画"), motionCount)
        case .panel:
            return (String(localized: "基础"), 0, String(localized: "效果"), activeSurfaceEffectCount)
        case .highlight:
            guard highlightShown else { return nil }
            return (String(localized: "基础"), 0, String(localized: "效果"), activeSurfaceEffectCount)
        case .card:
            guard sceneActive, hasBoard(.item) else { return nil }
            return (String(localized: "基础"), 0, String(localized: "效果"), activeSurfaceEffectCount)
        case .pagerPlate:
            guard sceneActive, hasBoard(.pager) else { return nil }
            return (String(localized: "基础"), 0, String(localized: "效果"), activeSurfaceEffectCount)
        case .base:
            guard borderShown == .solid, sceneActive, hasBoard(.base) else { return nil }
            return (String(localized: "基础"), 0, String(localized: "效果"), activeSurfaceEffectCount)
        case .text, .highlightText, .label, .comment, .marker, .pager:
            let count = NodeTable.modules.filter { $0.tier == .extra && !params($0).isEmpty && effect($0) != .none }.count
            return (String(localized: "排版"), 0, String(localized: "效果"), count)
        case .scene:
            guard sceneActive else { return nil }
            let count = addOns.filter(hasAddOn).count
            return (String(localized: "环境"), 0, String(localized: "后期"), count)
        case .item:
            guard sceneActive, !pours, scene != nil else { return nil }
            let count = addOns.filter(hasAddOn).count
            return (String(localized: "布局"), 0, String(localized: "动画"), count)
        default:
            return nil
        }
    }

    private var activeSurfaceEffectCount: Int {
        if sceneActive {
            return boxEffects.filter { $0 != "gradient" && !(selected == .panel && $0 == "outline") }.count
        }
        guard selected == .panel || selected == .highlight else { return 0 }
        let owner: StrokeOwner = selected == .panel ? .panel : .highlight
        return Self.plainEffects(owner).filter { hasPlainEffect(owner, $0) }.count
    }

    /// 部件的 addOn 哪些归进“动态”页，其余归进“属性”页（材质/光影/变形）
    static func isMotionAddOn(_ id: String) -> Bool {
        ["turn", "react", "trail", "breathe", "sway", "on_appear", "on_select", "on_page", "states", "route", "selected_look"].contains(id)
    }

    /// 当前选中元素是不是需要顶部 [默认 | 选中] 或 [可用 | 禁用] 双态切换
    var hasStateSwitch: Bool {
        [.card, .highlight, .text, .highlightText, .label, .comment, .marker, .pager].contains(selected)
    }

    /// 右侧检视器顶部面包屑副标题
    var inspectorBreadcrumb: String {
        switch selected {
        case .overall: return String(localized: "候选框 › 整体")
        case .panel: return String(localized: "候选框 › 背景")
        case .base, .frame: return String(localized: "候选框 › 边框")
        case .item: return String(localized: "候选词 › 整体")
        case .card, .highlight: return String(localized: "候选词 › 底板")
        case .text, .highlightText: return String(localized: "候选词 › 文字")
        case .label: return String(localized: "候选词 › 序号")
        case .comment: return String(localized: "候选词 › 注释")
        case .marker: return String(localized: "候选词 › AI 标记")
        case .pages: return String(localized: "翻页 › 整体")
        case .pagerPlate: return String(localized: "翻页 › 底板")
        case .pager: return String(localized: "翻页 › 箭头")
        case .scene: return String(localized: "环境与后期 › 场景")
        case .part(let p): return String(localized: "场景部件 › \(p.kind.title)")
        case .decor: return String(localized: "装饰图片 › 总开关")
        case .background: return String(localized: "装饰图片 › 背景图片")
        case .widget: return String(localized: "装饰图片 › 挂件")
        case .nothing: return String(localized: "点击画布或大纲中的元素进行编辑")
        }
    }

    /// 供添加效果按钮使用的分组列表
    struct EffectMenuGroup: Identifiable {
        let id: String
        let title: String
        let items: [(id: String, title: String, add: () -> Void)]
    }

    func groupedEffectsToAdd(tab: InspectorTab?) -> [EffectMenuGroup] {
        let all = effectsToAdd.filter { item in
            guard selected.part != nil, let tab else { return true }
            return tab == .secondary ? Self.isMotionAddOn(item.id) : !Self.isMotionAddOn(item.id)
        }
        guard !all.isEmpty else { return [] }
        let isText = textNode != nil
        func bucket(_ id: String) -> (order: Int, title: String) {
            if isText { return (0, String(localized: "文字效果")) }
            switch id {
            case "refract", "soft_shadow", "bloom", "ring_glow", "light", "glow", "reflect", "glass", "shadow", "contact", "environment", "hdr":
                return (1, String(localized: "光影"))
            case "texture", "outline", "scanlines", "noise", "sweep", "lift", "gradient", "sheen", "pixelate", "stretch", "tint":
                return (2, String(localized: "表面与形状"))
            case "turn", "breathe", "sway", "route", "trail", "scroll":
                return (3, String(localized: "持续动画"))
            case "on_appear", "on_select", "on_page", "react", "selected_look", "emphasis", "tremble":
                return (4, String(localized: "触发动画"))
            case "states":
                return (5, String(localized: "状态机"))
            default:
                return (6, String(localized: "其他效果"))
            }
        }
        var grouped: [String: (order: Int, items: [(id: String, title: String, add: () -> Void)])] = [:]
        for e in all {
            let b = bucket(e.id)
            let label = Self.effectTitle(e.id, text: isText)
            grouped[b.title, default: (b.order, [])].items.append((e.id, label, e.add))
        }
        return grouped.sorted { $0.value.order < $1.value.order }.map { EffectMenuGroup(id: $0.key, title: $0.key, items: $0.value.items) }
    }
}

// MARK: - 紧凑多轴向量行（按住轴标签左右拖、按住数字上下拖都能改值）

struct VectorAxis {
    enum Tone { case x, y, z, neutral }
    let label: String
    let tone: Tone
    let value: () -> Binding<Double>
    let range: ClosedRange<Double>
    let step: Double
    let unit: String
}

/// 引擎风多轴紧凑行：一行放下 2~3 个同组数值，带红/绿/蓝极细底标与拖拽标签改值
struct VectorRow: View {
    let title: String
    let axes: [VectorAxis]

    var body: some View {
        HStack(spacing: 8) {
            Text(title).studioLabel()
            HStack(spacing: 5) {
                ForEach(axes.indices, id: \.self) { i in
                    VectorCell(axis: axes[i], showsUnit: axes.count < 3 || axes[i].unit.count < 2)     // 三格并排时放不下 pt
                }
            }
        }
    }
}

private struct VectorCell: View {
    let axis: VectorAxis
    let showsUnit: Bool
    @Environment(\.keepEffect) private var keepEffect
    @State private var drag: (axis: VectorAxis, from: Double)?     // 拖动时一直用按下时的那份，单位中途变了也不跳
    @State private var text = ""
    @FocusState private var focused: Bool

    private var accentColor: Color {
        switch axis.tone {
        case .x: return Color(red: 0.94, green: 0.42, blue: 0.42)
        case .y: return Color(red: 0.34, green: 0.76, blue: 0.44)
        case .z: return Color(red: 0.36, green: 0.61, blue: 0.96)
        case .neutral: return Color.secondary
        }
    }

    var body: some View {
        let source = axis.value()
        let v = source.wrappedValue

        HStack(spacing: 0) {
            Text(axis.label)
                .font(.system(size: 10.5, weight: .bold))
                .foregroundStyle(accentColor)
                .frame(width: 17, height: 24)
                .background(Color.primary.opacity(0.04))
                .overlay(alignment: .bottom) {
                    Rectangle().fill(accentColor.opacity(axis.tone == .neutral ? 0.25 : 0.65)).frame(height: 1.5)
                }
                .overlay(alignment: .trailing) {
                    StudioLook.line.frame(width: 1)
                }
                .contentShape(Rectangle())
                .help("左右拖动微调 \(axis.label)")
                .gesture(
                    DragGesture(minimumDistance: 2)
                        .onChanged { d in
                            let (axis, base) = drag ?? (axis, v)
                            if drag == nil { drag = (axis, base) }
                            let source = axis.value()
                            let span = axis.range.upperBound - axis.range.lowerBound
                            let delta = Double(d.translation.width) * max(axis.step, span / 220)
                            let raw = (base + delta).clamped(to: axis.range)
                            let snapped = (axis.range.lowerBound + ((raw - axis.range.lowerBound) / axis.step).rounded() * axis.step).clamped(to: axis.range)
                            if snapped != source.wrappedValue {
                                keepEffect.run()
                                source.wrappedValue = snapped
                            }
                        }
                        .onEnded { _ in drag = nil }
                )

            HStack(spacing: 0) {
                TextField(axis.label, text: $text)
                    .labelsHidden()
                    .textFieldStyle(.plain)
                    .font(.system(size: 11.5).monospacedDigit())
                    .multilineTextAlignment(.trailing)
                    .padding(.horizontal, 4)
                    .focused($focused)
                    .onSubmit { commit(source) }
                    .onChange(of: focused) { _, isFocused in if !isFocused { commit(source) } }
                    .onChange(of: v, initial: true) { _, next in text = NumericField.format(next, step: axis.step) }

                if showsUnit, !axis.unit.isEmpty {
                    Text(axis.unit)
                        .font(.system(size: 10))
                        .foregroundStyle(.tertiary)
                        .padding(.trailing, 4)
                }
            }
            .overlay {
                NumberScrub(range: axis.range, step: axis.step, editing: focused, begin: {
                    commit(source)
                    return Double(text) ?? v
                }, change: {
                    keepEffect.run()
                    source.wrappedValue = $0
                })
            }
        }
        .frame(maxWidth: .infinity, minHeight: 24, maxHeight: 24)
        .clipShape(RoundedRectangle(cornerRadius: 5))
        .studioField(focused: focused)
    }

    private func commit(_ source: Binding<Double>) {
        guard text != NumericField.format(source.wrappedValue, step: axis.step) else { return }
        let normalized = text.trimmingCharacters(in: .whitespaces).replacingOccurrences(of: "，", with: ".")
        guard let parsed = Double(normalized), parsed.isFinite else {
            text = NumericField.format(source.wrappedValue, step: axis.step)
            return
        }
        var next = parsed.clamped(to: axis.range)
        if axis.step > 0 {
            next = (axis.range.lowerBound + ((next - axis.range.lowerBound) / axis.step).rounded() * axis.step).clamped(to: axis.range)
        }
        text = NumericField.format(next, step: axis.step)
        if next != source.wrappedValue {
            keepEffect.run()
            source.wrappedValue = next
        }
    }
}

// MARK: - 底部虚线分组“+ 添加组件/效果”按钮

struct AddEffectButton: View {
    let studio: SceneStudio
    let title: LocalizedStringKey
    let tab: InspectorTab?

    var body: some View {
        let groups = studio.groupedEffectsToAdd(tab: tab)
        if !groups.isEmpty {
            Section {
                Menu {
                    ForEach(groups) { group in
                        Section(group.title) {
                            ForEach(group.items, id: \.id) { item in
                                Button(item.title) {
                                    studio.setOpen("-" + item.title, false)
                                    item.add()
                                }
                            }
                        }
                    }
                } label: {
                    HStack(spacing: 6) {
                        Image(systemName: "plus")
                            .font(.system(size: 11, weight: .semibold))
                        Text(title)
                            .font(.system(size: 12, weight: .medium))
                    }
                    .foregroundStyle(SyzygyTheme.accent)
                    .frame(maxWidth: .infinity, minHeight: 30)
                    .background(SyzygyTheme.accent.opacity(0.06), in: RoundedRectangle(cornerRadius: 8))
                    .overlay(
                        RoundedRectangle(cornerRadius: 8)
                            .strokeBorder(SyzygyTheme.accent.opacity(0.45), style: StrokeStyle(lineWidth: 1, dash: [4, 3]))
                    )
                    .contentShape(Rectangle())
                }
                .menuStyle(.button)
                .buttonStyle(.plain)
                .menuIndicator(.hidden)
                .containerValue(\.studioBare, true)
            }
        }
    }
}
