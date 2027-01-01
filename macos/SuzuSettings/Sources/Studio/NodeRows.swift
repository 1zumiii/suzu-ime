import SwiftUI

// 候选词、翻页和边框的属性栏。常用的直接显示，不常用的收在“高级”里，效果用“添加效果”加上，移除才消失，与强度是不是 0 无关。

/// 效果里的滑块写值之前调用：拖到 0 不算移除，可以接着往回拖或拖到另一个方向。按 id 比较，免得滑块跟着每次刷新重画
struct EffectKeeper: Equatable, Sendable {
    var id = ""
    var run: @MainActor @Sendable () -> Void = {}
    static func == (a: Self, b: Self) -> Bool { a.id == b.id }
}

extension EnvironmentValues {
    @Entry var keepEffect = EffectKeeper()
}

/// 一种已经加上的效果：标题、来源，右边是移除
struct EffectGroup<Rows: View>: View {
    let studio: SceneStudio
    let title: String
    var note = ""
    var bare = false      // 没有参数，只有一行名字
    var keep = EffectKeeper()
    var play: (() -> Void)? = nil
    let remove: () -> Void
    @ViewBuilder let rows: () -> Rows

    var body: some View {
        let open = studio.opensAll || !studio.openGroups.contains("-" + title)   // 加上就是要调，默认展开
        HStack(spacing: 4) {
            Button { studio.setOpen("-" + title, open) } label: {
                HStack(spacing: 0) {
                    Image(systemName: "chevron.right")
                        .font(.caption.weight(.semibold))
                        .rotationEffect(.degrees(open ? 90 : 0))
                        .frame(width: 16, alignment: .leading)
                        .opacity(bare ? 0 : 1)
                    Text(title)
                    Spacer(minLength: 8)
                    Text(note).font(.callout).foregroundStyle(.secondary).lineLimit(1)
                }
                .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .allowsHitTesting(!bare)
            .accessibilityLabel(title)
            .accessibilityValue(bare ? note : [open ? String(localized: "已展开") : String(localized: "已收起"), note].filter { !$0.isEmpty }.joined(separator: "，"))
            if let play {
                Button(action: play) { Label("试播 \(title)", systemImage: "play.fill").labelStyle(.iconOnly).font(.system(size: 10)).foregroundStyle(SyzygyTheme.accent).frame(width: 20, height: 22).contentShape(Rectangle()) }
                    .buttonStyle(.borderless)
                    .help("试播 \(title)")
            }
            Button(action: remove) { Label("移除 \(title)", systemImage: "minus.circle").labelStyle(.iconOnly).frame(width: 22, height: 22).contentShape(Rectangle()) }
                .buttonStyle(.borderless)
                .help("移除 \(title)")
        }
        if open, !bare { Group { rows() }.padding(.leading, 16).environment(\.keepEffect, keep) }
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

/// 五种文字共用的面板，有哪些属性由 NodeTable 决定
struct TextNodeRows: View {
    @ObservedObject var store: SettingsStore
    let studio: SceneStudio
    let form: AppearanceForm
    let tab: InspectorTab

    private static let fine: Set<String> = ["letter_spacing", "offset_x", "offset_y"]

    var body: some View {
        if let node = studio.textNode {
            if tab == .primary {
                let plain = NodeTable.text[node.id]?["normal"] ?? [:], here = NodeTable.text[node.id]?[node.state] ?? [:]
                let type = NodeTable.modules.filter { $0.tier == .type }.flatMap(\.params)
                let own = type.compactMap { here[$0] }, shared = type.filter { here[$0] == nil }.compactMap { plain[$0] }
                Section("排版与填充") {
                    ForEach(own.filter { !Self.fine.contains($0.id) }, id: \.key) { row($0) }
                    if own.contains(where: { $0.follow != nil && studio.own($0) != nil }) {
                        Button("恢复跟随") { studio.set(own.filter { $0.follow != nil }.map { ($0, nil) }) }
                    }
                    fill
                }
                let common = shared.filter { !Self.fine.contains($0.id) }
                if !common.isEmpty { Section("所有状态共用") { ForEach(common, id: \.key) { row($0) } } }
                let fine = (own + shared).filter { Self.fine.contains($0.id) }
                if !fine.isEmpty {
                    let ox = fine.first { $0.id == "offset_x" }, oy = fine.first { $0.id == "offset_y" }
                    let others = fine.filter { $0.id != "offset_x" && $0.id != "offset_y" }
                    Section {
                        form.advanced(!shared.isEmpty ? String(localized: "所有状态共用") : fine.contains { studio.number($0) != 0 } ? String(localized: "已修改") : "") {
                            ForEach(others, id: \.key) { row($0) }
                            if let ox, let oy {
                                VectorRow(title: String(localized: "位置偏移"), axes: [
                                    nodeAxis(ox, label: "X", tone: .x),
                                    nodeAxis(oy, label: "Y", tone: .y),
                                ])
                            } else {
                                if let ox { row(ox) }
                                if let oy { row(oy) }
                            }
                        }
                    }
                }
            } else {
                let extra = NodeTable.modules.filter { $0.tier == .extra && !studio.params($0).isEmpty && studio.effect($0) != .none }
                if !extra.isEmpty {
                    Section("文字效果") { ForEach(extra, id: \.id) { effect($0) } }
                } else {
                    form.emptyEffectHint(true, text: "尚未添加文字效果（如描边、外发光、投影等）。")
                }
                AddEffectButton(studio: studio, title: "添加文字效果", tab: .secondary)
            }
        }
    }

    private func nodeAxis(_ p: NodeParam, label: String, tone: VectorAxis.Tone) -> VectorAxis {
        let k = p.unit == "%" ? 100.0 : 1.0
        return VectorAxis(
            label: label,
            tone: tone,
            value: { Binding(get: { (studio.number(p) * k * 100).rounded() / 100 }, set: { studio.set(p, .number($0 / k)) }) },
            range: p.range.lowerBound * k...p.range.upperBound * k,
            step: p.step * k,
            unit: p.unit
        )
    }

    // MARK: 填充

    @ViewBuilder private var fill: some View {
        let kind = studio.textFill, ramp = kind == "linear" || kind == "radial"
        if studio.param("fill") != nil {
            Picker("填充", selection: Binding(get: { kind }, set: { studio.setTextFill($0) })) {
                Text("纯色").tag("solid")
                Text("线性渐变").tag("linear")
                Text("径向渐变").tag("radial")
                Text("图片").tag("image")
            }
        }
        let hex = studio.textColor
        if !ramp {
            ColorRow(title: String(localized: "颜色"), hex: SceneHex.opaque(hex) ?? "#FFFFFF", opacity: false) { studio.setTextColor(SceneHex.recolor(hex, $0)) }
            if let follows = studio.colorFollowsText {
                Toggle("跟随候选文字", isOn: Binding(get: { follows }, set: { studio.setColorFollowsText($0) }))
            }
        }
        // 场景里标记的颜色没有透明度
        if !(studio.selected == .marker && !studio.itemActive && studio.sceneActive) { form.opacityRow(hex) { studio.setTextColor($0) } }
        if ramp { RampRows(stops: studio.textStops, owner: studio.rampOwner) { studio.textStops = $0 } }
        if kind == "linear", let angle = studio.param("fill_angle") { row(angle, title: String(localized: "渐变角度")) }
        if kind == "image", let image = studio.param("fill_image") { FillImageRow(store: store, studio: studio, param: image) }
    }

    // MARK: 效果

    @ViewBuilder private func effect(_ m: NodeModule) -> some View {
        let title = SceneStudio.effectTitle(m.id, text: true)
        switch studio.effect(m) {
        case .none: EmptyView()
        case .off:
            LabeledContent(title) {
                Button("恢复跟随") { studio.followEffect(m) }.controlSize(.small)
                Text("已关闭").foregroundStyle(.secondary)
            }
        case .own:
            EffectGroup(studio: studio, title: title, remove: { studio.removeEffect(m) }) {
                effectRows(m)
                if studio.inherits(m) { Button("恢复跟随") { studio.followEffect(m) } }
            }
        case .inherited:
            EffectGroup(studio: studio, title: title, note: studio.followName(m), remove: { studio.removeEffect(m) }) { effectRows(m) }
        }
    }

    @ViewBuilder private func effectRows(_ m: NodeModule) -> some View {
        switch m.id {
        case "outline": outline(m)
        case "glow", "inner_glow":
            tint(m)
            number(m, "size", String(localized: "大小"))
            number(m, "strength", String(localized: "强度"))
        case "blur": number(m, "blur", String(localized: "大小"))
        default:
            form.colorRows(String(localized: "颜色"), studio.effectColor(m)) { studio.setEffect(m, "color", .string($0)) }
            if let px = studio.params(m).first(where: { $0.id == "x" || $0.id == "\(m.id)_x" }),
               let py = studio.params(m).first(where: { $0.id == "y" || $0.id == "\(m.id)_y" }) {
                VectorRow(title: String(localized: "偏移"), axes: [
                    VectorAxis(label: "X", tone: .x, value: { Binding(get: { studio.effectNumber(m, "x") }, set: { studio.setEffect(m, "x", .number($0)) }) }, range: px.range, step: px.step, unit: px.unit),
                    VectorAxis(label: "Y", tone: .y, value: { Binding(get: { studio.effectNumber(m, "y") }, set: { studio.setEffect(m, "y", .number($0)) }) }, range: py.range, step: py.step, unit: py.unit),
                ])
            } else {
                number(m, "x", String(localized: "X 轴偏移"))
                number(m, "y", String(localized: "Y 轴偏移"))
            }
            number(m, "blur", String(localized: "模糊"))
        }
    }

    @ViewBuilder private func outline(_ m: NodeModule) -> some View {
        let stops = studio.strokeStops, ramp = stops.count > 1, hex = studio.effectColor(m)
        number(m, "width", String(localized: "描边宽度"))
        if ramp {
            ColorRow(title: String(localized: "起始颜色"), hex: stops[0].hex, opacity: false) { c in
                var next = stops
                next[0].hex = c
                setStroke(m, next)
            }
        } else {
            tint(m)
        }
        form.opacityRow(hex) { studio.setEffect(m, "color", .string($0)) }
        form.advanced(in: m.id) {
            Picker("描边位置", selection: Binding(get: { studio.effectValue(m, "position").string ?? "outside" }, set: { studio.setEffect(m, "position", .string($0)) })) {
                Text("外部").tag("outside")
                Text("居中").tag("center")
                Text("内部").tag("inside")
            }
            .pickerStyle(.segmented)
            Picker("填充", selection: Binding(get: { ramp }, set: { on in
                let from = SceneHex.opaque(hex) ?? "#FFFFFF"
                setStroke(m, on ? [RampStop(hex: from, at: 0), RampStop(hex: SceneHex.contrast(from), at: 1)] : [])
            })) {
                Text("纯色").tag(false)
                Text("渐变").tag(true)
            }
            .pickerStyle(.segmented)
            if ramp {
                RampRows(stops: stops, owner: studio.rampOwner) { setStroke(m, $0) }
                number(m, "angle", String(localized: "渐变角度"))
            }
        }
    }

    private func setStroke(_ m: NodeModule, _ stops: [RampStop]) { studio.setEffect(m, "ramp", .string(RampStop.write(RampStop.clean(stops) ?? []))) }

    private func tint(_ m: NodeModule) -> some View {
        let hex = studio.effectColor(m)
        return ColorRow(title: String(localized: "颜色"), hex: SceneHex.opaque(hex) ?? "#FFFFFF", opacity: false) { studio.setEffect(m, "color", .string(SceneHex.recolor(hex, $0))) }
    }

    @ViewBuilder private func number(_ m: NodeModule, _ name: String, _ title: String) -> some View {
        if let p = studio.params(m).first(where: { $0.id == name || $0.id == "\(m.id)_\(name)" }) {
            slider(p, title) { studio.effectNumber(m, name) } set: { studio.setEffect(m, name, .number($0)) }
        }
    }

    // MARK: 一项

    @ViewBuilder private func row(_ p: NodeParam, title: String? = nil) -> some View {
        if p.id == "font" {
            NodeFont(store: store, studio: studio, param: p)
        } else if p.kind == "bool" {
            Toggle(title ?? Self.title(p.id), isOn: Binding(get: { studio.resolved(p).bool ?? false }, set: { studio.set(p, $0 ? .bool(true) : nil) }))
        } else {
            slider(p, title ?? Self.title(p.id)) { studio.number(p) } set: { studio.set(p, .number($0)) }
        }
    }

    private func slider(_ p: NodeParam, _ title: String, get: @escaping () -> Double, set: @escaping (Double) -> Void) -> some View {
        let k = p.unit == "%" ? 100.0 : 1.0
        return AppearanceSlider(title: title, binding: { Binding(get: { (get() * k * 100).rounded() / 100 }, set: { set($0 / k) }) },
                                range: p.range.lowerBound * k...p.range.upperBound * k, step: p.step * k, unit: p.unit, compact: false)
    }

    private static func title(_ id: String) -> String {
        switch id {
        case "size": String(localized: "字号")
        case "weight": String(localized: "字重")
        case "scale": String(localized: "大小")
        case "stroke": String(localized: "线宽")
        case "spacing": String(localized: "间距")
        case "letter_spacing": String(localized: "字间距")
        case "italic": String(localized: "斜体")
        case "offset_x": String(localized: "X 轴偏移")
        case "offset_y": String(localized: "Y 轴偏移")
        default: id
        }
    }
}

/// 填充文字用的图片
private struct FillImageRow: View {
    @ObservedObject var store: SettingsStore
    let studio: SceneStudio
    let param: NodeParam

    var body: some View {
        let name = studio.own(param)?.string ?? "", image = name.isEmpty ? nil : FillImage.load(name, in: store.userDataDir)
        LabeledContent {
            if store.skinBusy { ProgressView().controlSize(.small) }
            Button("选择图片…") { store.chooseSkinImage { store.importFill($0, key: param.key) } }.controlSize(.small).disabled(store.skinBusy)
        } label: {
            Text("图片")
            Text(image.map { "\($0.width)×\($0.height)" } ?? String(localized: "未选择图片"))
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
        if tab == .primary {
            Section("布局与切换") {
                valueRow(String(localized: "行高"), \.itemHeight, range: 18...38)
                valueRow(String(localized: "候选间距"), \.itemSpacing, range: 0...12)
                valueRow(String(localized: "条目水平内边距"), \.itemPaddingX, range: 4...24)
                if studio.sceneActive, !studio.pours, studio.scene != nil { transitionStyle.disabled(!studio.editable) }
                advanced(changed([\.itemPaddingLeft, \.itemPaddingRight])) {
                    Text("单独左右内边距").font(.caption).foregroundStyle(.secondary)
                    paddingSides([(.left, String(localized: "左内边距"), \.itemPaddingLeft, { $0.itemPaddingX / 2 }),
                                  (.right, String(localized: "右内边距"), \.itemPaddingRight, { $0.itemPaddingX / 2 })])
                    if studio.sceneActive { transitionDetails.disabled(!studio.editable) }
                }
            }
        } else {
            addOnSection(title: "切换动效") { transitionEffect($0) }
            emptyEffectHint(!studio.addOns.contains(where: studio.hasAddOn), text: "尚未添加切换动效（强调效果、震颤）。")
            AddEffectButton(studio: studio, title: "添加切换动效", tab: .secondary)
        }
    }

    var pages: some View {
        Section {
            Toggle("显示翻页箭头", isOn: Binding(get: { options.showPagination }, set: { studio.setShown(.pages, $0) }))
        }
    }

    @ViewBuilder var textNode: some View {
        if tab == .primary, selected == .comment || selected == .marker {
            Section {
                Toggle("显示", isOn: Binding(get: { selected == .comment ? options.showCommentText : options.showModelBadge }, set: { studio.setShown(selected, $0) }))
            }
        }
        TextNodeRows(store: store, studio: studio, form: self, tab: tab)
        if tab == .primary, selected == .marker { Section {} footer: { Text("◈ 表示 AI 模型参与，❖ 表示语法模型参与。") } }
    }

    /// 平时的底板、翻页的底板、实体边框：可以没有
    @ViewBuilder func plate(_ s: SceneSlot) -> some View {
        let shown = studio.sceneActive && studio.hasBoard(s)
        if tab == .primary {
            Section {
                Toggle(isOn: Binding(get: { studio.hasBoard(s) }, set: { studio.setBoard(s, $0) })) {
                    Text(s == .base ? "启用实体边框" : "显示底板")
                    if s == .item { Text("布局会切换为独立卡片。") }
                }
                .disabled(!studio.editable)
                if s == .base, shown {
                    if studio.hasBoard(.item) {
                        Toggle("填充候选间隙", isOn: Binding(get: { studio.frameFills }, set: { studio.frameFills = $0 })).disabled(!studio.editable)
                    }
                    sliderRow(title: String(localized: "边框宽度"), value: Binding(get: { studio.frameWidth }, set: { studio.frameWidth = $0 }), range: 0...24, step: 0.5, unit: "pt")
                        .disabled(!studio.editable)
                }
                if studio.sceneID.isEmpty { Button("添加场景") { studio.newScene() }.disabled(!studio.canChange) }
            }
            if shown { material }
        } else if shown {
            materialEffects
            emptyEffectHint(studio.boxEffects.filter { $0 != "gradient" }.isEmpty)
            AddEffectButton(studio: studio, title: "添加底板效果", tab: .secondary)
        }
    }

    // MARK: 边框

    var borderKindRow: some View {
        Section {
            Picker("类型", selection: Binding(get: { studio.borderShown }, set: { studio.pickBorder($0) })) {
                Text("线条").tag(BorderKind.line)
                Text("实体").tag(BorderKind.solid)
                Text("贴图").tag(BorderKind.image)
                Text("无").tag(BorderKind.none)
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

    /// 实体边框不常用的几项，和材质的一起收在“高级”里
    @ViewBuilder var frameDetails: some View {
        alignRow(Binding(get: { studio.frameAlign }, set: { studio.frameAlign = $0 }))
        SideSliders(sides: {
            [StrokeModel.Cell.top, .right, .bottom, .left].map { c in
                let v = studio.side(c.side!)
                return SideSliders.Side(cell: c, title: String(localized: "\(c.title)宽度"), on: v > 0, value: "\(NumericField.format(v, step: 0.5)) pt")
            }
        }) { side in
            let i = side.cell.side!
            return AnyView(sliderRow(title: side.title, value: Binding(get: { studio.side(i) }, set: { studio.setSide(i, $0) }), range: 0...24, step: 0.5, unit: "pt"))
        }
        if studio.side(1) > 0 {
            Toggle("右侧边框包含翻页箭头", isOn: Binding(get: { studio.frameHoldsPager }, set: { studio.frameHoldsPager = $0 }))
        }
    }

    @ViewBuilder var border: some View {
        if tab == .primary {
            borderKindRow
            switch studio.borderShown {
            case .solid: plate(.base)
            case .image: decorSwitch; frameSection
            case .none: EmptyView()
            case .line:
                Section { if studio.sceneActive { sceneOutline } else { plainOutline(.panel) } }.disabled(studio.sceneActive && !studio.editable)
            }
        } else if studio.borderShown == .solid {
            plate(.base)
        }
    }
}
