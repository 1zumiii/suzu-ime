import SwiftUI

// 候选词、翻页和边框的属性栏。每一项分三层：
// 基础（颜色、不透明度）始终显示；类型（字体、圆角等）按元素显示；效果由用户用“添加效果”加上，移除才消失，与强度是不是 0 无关。

/// 一种已经加上的效果：标题、来源，右边是移除
struct EffectGroup<Rows: View>: View {
    let studio: SceneStudio
    let title: String
    var note = ""
    let remove: () -> Void
    @ViewBuilder let rows: () -> Rows

    var body: some View {
        let open = studio.opensAll || !studio.openGroups.contains("-" + title)   // 加上就是要调，默认展开
        HStack(spacing: 6) {
            Button { studio.setOpen("-" + title, open) } label: {
                HStack(spacing: 0) {
                    Image(systemName: "chevron.right")
                        .font(.caption.weight(.semibold))
                        .rotationEffect(.degrees(open ? 90 : 0))
                        .frame(width: 16, alignment: .leading)
                    Text(title)
                    Spacer(minLength: 8)
                    Text(note).font(.callout).foregroundStyle(.secondary).lineLimit(1)
                }
                .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .accessibilityLabel(title)
            .accessibilityValue([open ? String(localized: "已展开") : String(localized: "已收起"), note].filter { !$0.isEmpty }.joined(separator: "，"))
            Button(action: remove) { Label("移除 \(title)", systemImage: "minus.circle").labelStyle(.iconOnly).frame(width: 22, height: 22).contentShape(Rectangle()) }
                .buttonStyle(.borderless)
                .help("移除 \(title)")
        }
        if open { Group { rows() }.padding(.leading, 16) }
    }
}

/// 组里的元素看哪个状态。切换时画布和图层一起换
struct StateRow: View {
    let studio: SceneStudio

    var body: some View {
        switch studio.selected {
        case .pager:
            picker(Binding(get: { studio.pagerDisabled }, set: { studio.pagerDisabled = $0 }), String(localized: "可用"), String(localized: "禁用"))
        default:
            picker(Binding(get: { studio.itemActive }, set: { studio.setItemActive($0) }), String(localized: "默认"), String(localized: "选中"))
        }
    }

    private func picker(_ on: Binding<Bool>, _ off: String, _ active: String) -> some View {
        Picker("状态", selection: on) {
            Text(off).tag(false)
            Text(active).tag(true)
        }
        .pickerStyle(.segmented)
    }
}

/// 五种文字共用的面板，内容全部由 NodeTable 决定
struct TextNodeRows: View {
    @ObservedObject var store: SettingsStore
    let studio: SceneStudio

    var body: some View {
        if let node = studio.textNode {
            let plain = NodeTable.text[node.id]?["normal"] ?? [:], here = NodeTable.text[node.id]?[node.state] ?? [:]
            let modules = NodeTable.modules
            let fixed = modules.filter { $0.tier != .extra }.flatMap(\.params), extra = modules.filter { $0.tier == .extra }
            Section {
                ForEach(fixed.compactMap { here[$0] }, id: \.key) { row($0) }
                if fixed.contains(where: { id in here[id].map { $0.follow != nil && studio.own($0) != nil && !$0.isColor } ?? false }) {
                    Button("恢复跟随") { for p in fixed.compactMap({ here[$0] }) where p.follow != nil && !p.isColor { studio.set(p, nil) } }
                }
            }
            if extra.contains(where: { !studio.params($0).isEmpty && studio.effect($0) != .none }) {
                Section("效果") { ForEach(extra.filter { studio.params($0).count > 0 }, id: \.id) { effect($0) } }
            }
            // 选中时没有单独一份的，改的是两个状态共用的
            let shared = fixed.filter { here[$0] == nil }.compactMap { plain[$0] }
            if !shared.isEmpty { Section("所有状态共用") { ForEach(shared, id: \.key) { row($0) } } }
        }
    }

    @ViewBuilder private func effect(_ m: NodeModule) -> some View {
        let title = SceneStudio.effectTitle(m.id)
        switch studio.effect(m) {
        case .none: EmptyView()
        case .off:
            LabeledContent(title) {
                Button("恢复跟随") { studio.followEffect(m) }.controlSize(.small)
                Text("已关闭").foregroundStyle(.secondary)
            }
        case .own:
            EffectGroup(studio: studio, title: title, note: studio.isShared(m) ? String(localized: "所有状态共用") : "", remove: { studio.removeEffect(m) }) {
                ForEach(studio.params(m), id: \.key) { row($0) }
                if studio.inherits(m) { Button("恢复跟随") { studio.followEffect(m) } }
            }
        case .inherited:
            EffectGroup(studio: studio, title: title, note: studio.followName(m), remove: { studio.removeEffect(m) }) {
                ForEach(studio.params(m), id: \.key) { row($0) }
            }
        }
    }

    @ViewBuilder private func row(_ p: NodeParam) -> some View {
        if p.id == "color" {
            ColorRow(title: Self.title(p.id), hex: studio.textColor, opacity: true) { studio.setTextColor($0) }
            if let follows = studio.colorFollowsText {
                Toggle("跟随候选文字", isOn: Binding(get: { follows }, set: { studio.setColorFollowsText($0) }))
            }
        } else if p.isColor {
            ColorRow(title: Self.title(p.id), hex: studio.resolved(p).string ?? "#FFFFFF", opacity: false) { studio.set(p, .string($0)) }
        } else if p.id == "font" {
            NodeFont(store: store, studio: studio, param: p)
        } else {
            let k = p.unit == "%" ? 100.0 : 1.0
            AppearanceSlider(title: Self.title(p.id),
                             binding: { Binding(get: { (studio.number(p) * k * 100).rounded() / 100 }, set: { studio.set(p, .number($0 / k)) }) },
                             range: p.range.lowerBound * k...p.range.upperBound * k, step: p.step * k, unit: p.unit, compact: false)
        }
    }

    private static func title(_ id: String) -> String {
        switch id {
        case "color", "glow_color": String(localized: "颜色")
        case "size": String(localized: "字号")
        case "weight": String(localized: "字重")
        case "scale", "glow_size": String(localized: "大小")
        case "stroke": String(localized: "线宽")
        case "spacing": String(localized: "间距")
        case "glow_strength": String(localized: "强度")
        case "offset_x": String(localized: "X 轴偏移")
        case "offset_y": String(localized: "Y 轴偏移")
        default: id
        }
    }
}

private struct NodeFont: View {
    @ObservedObject var store: SettingsStore
    let studio: SceneStudio
    let param: NodeParam

    var body: some View {
        let now = studio.own(param)?.string ?? ""
        Picker("字体", selection: Binding(get: { now }, set: { studio.set(param, .string($0)) })) {
            Text(param.follow == nil ? "系统默认" : "跟随候选字体").tag("")
            ForEach(store.availableFonts, id: \.self) { Text($0).tag($0) }
            if !now.isEmpty, !store.availableFonts.contains(now) { Text(now).tag(now) }
        }
    }
}

// MARK: 组

extension AppearanceForm {
    /// 候选词整组：大小、间距和切换动画。底板与文字各有一行图层
    @ViewBuilder var item: some View {
        Section {
            valueRow(String(localized: "行高"), \.itemHeight, range: 18...38)
            valueRow(String(localized: "候选间距"), \.itemSpacing, range: 0...12)
            valueRow(String(localized: "条目水平内边距"), \.itemPaddingX, range: 4...24)
            itemPaddings
        }
        selectTransitionGroup
    }

    var pages: some View {
        Section {
            Toggle("显示翻页箭头", isOn: Binding(get: { options.showPagination }, set: { studio.setShown(.pages, $0) }))
        }
    }

    @ViewBuilder var textNode: some View {
        if selected == .comment || selected == .marker {
            Section {
                Toggle("显示", isOn: Binding(get: { selected == .comment ? options.showCommentText : options.showModelBadge }, set: { studio.setShown(selected, $0) }))
            } footer: {
                if selected == .marker { Text("◈ 表示 AI 模型参与，❖ 表示语法模型参与。") }
            }
        }
        TextNodeRows(store: store, studio: studio)
    }

    /// 平时的底板、翻页的底板：可以没有
    @ViewBuilder func plate(_ s: SceneSlot) -> some View {
        Section {
            Toggle(isOn: Binding(get: { studio.hasBoard(s) }, set: { studio.setBoard(s, $0) })) {
                Text(s == .base ? "启用实体边框" : "显示底板")
                if s == .item { Text("布局会切换为独立卡片。") }
            }
            .disabled(!studio.editable)
            if s == .base, studio.sceneActive, studio.hasBoard(.base), studio.hasBoard(.item) {
                Toggle("填充候选间隙", isOn: Binding(get: { studio.frameFills }, set: { studio.frameFills = $0 })).disabled(!studio.editable)
            }
            if studio.sceneID.isEmpty { Button("添加场景") { studio.newScene() }.disabled(!studio.canChange) }
        }
        if studio.sceneActive, studio.hasBoard(s) {
            if s == .base { sides }
            material
        }
    }

    // MARK: 边框

    var borderKindRow: some View {
        Section {
            Picker("类型", selection: Binding(get: { studio.border }, set: { kind in
                studio.select(kind == .image ? .frame : .base)
                studio.border = kind
            })) {
                Text("线条").tag(BorderKind.line)
                Text("实体").tag(BorderKind.solid)
                Text("贴图").tag(BorderKind.image)
            }
            .pickerStyle(.segmented)
        }
    }

    /// 描边画在边的哪一侧
    func alignRow(_ value: Binding<String>) -> some View {
        Picker("描边方式", selection: value) {
            Text("内侧").tag("inside")
            Text("居中").tag("center")
            Text("外侧").tag("outside")
        }
        .pickerStyle(.segmented)
    }

    private var sides: some View {
        Section("边框宽度") {
            alignRow(Binding(get: { studio.frameAlign }, set: { studio.frameAlign = $0 }))
            ForEach(0..<4, id: \.self) { i in
                sliderRow(title: [String(localized: "上"), String(localized: "右"), String(localized: "下"), String(localized: "左")][i],
                          value: Binding(get: { studio.side(i) }, set: { studio.setSide(i, $0) }), range: 0...24, step: 0.5, unit: "pt")
            }
            if studio.side(1) > 0 {
                Toggle("右侧边框包含翻页箭头", isOn: Binding(get: { studio.frameHoldsPager }, set: { studio.frameHoldsPager = $0 }))
            }
        }
        .disabled(!studio.editable)
    }

    @ViewBuilder var border: some View {
        borderKindRow
        if studio.border == .solid {
            plate(.base)
        } else if studio.sceneActive {
            Section { sceneOutline }.disabled(!studio.editable)
        } else {
            Section { plainOutline(.panel) }
        }
    }
}
