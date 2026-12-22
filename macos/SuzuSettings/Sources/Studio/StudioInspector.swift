import AppKit
import SwiftUI

/// 绘境的属性栏：上面选元素，下面只显示选中元素的设置
struct StudioInspector: View {
    @ObservedObject var store: SettingsStore
    let studio: SceneStudio

    var body: some View {
        let items = studio.structure
        VStack(spacing: 0) {
            Picker("正在设置的元素", selection: Binding(get: { studio.selected }, set: { studio.select($0) })) {
                ForEach(items) { item in
                    Label(item.name, systemImage: item.symbol).tag(item.target)
                }
            }
            .labelsHidden()
            .frame(maxWidth: .infinity, alignment: .leading)
            .padding(.horizontal, 14)
            .padding(.vertical, 9)
            Divider()
            AppearanceForm(store: store, studio: studio, options: AppearanceOptions(store.appearance), selected: studio.selected)
                .id(studio.selected)     // 换了元素就从头显示
        }
    }
}

struct AppearanceForm: View {
    @ObservedObject var store: SettingsStore
    let studio: SceneStudio
    let options: AppearanceOptions
    let selected: CanvasTarget
    @State var selectedPiece: FramePiece?
    @State private var confirmDelete = false

    /// 个性装饰关闭时只锁住各项设置，仍可查看
    var locked: Bool { !options.decorationsEnabled }
    private var sceneOff: Bool { !studio.sceneActive }

    var body: some View {
        SettingsForm {
            switch selected {
            case .overall: overall
            case .panel: panel
            case .highlight: highlight
            case .text: text(\.textColorHex, highlighted: false)
            case .highlightText: text(\.highlightTextColorHex, highlighted: true)
            case .label: label
            case .comment: comment
            case .pager: pager
            case .scene: scene
            case .part: part.disabled(!studio.editable)
            case .decor: decorSwitch
            case .background:
                decorSwitch
                if studio.sceneActive { note("使用场景时，底板由场景绘制，不显示背景图片。") }
                backgroundSection
            case .widget: decorSwitch; widgetSection
            case .frame: decorSwitch; frameSection
            }
            if studio.recolored, [.panel, .highlight, .text, .highlightText, .label, .comment].contains(selected) {
                Section { Button("恢复场景配色") { studio.resetColors() } }
            }
        }
    }

    private func note(_ text: LocalizedStringKey) -> some View {
        Text(text).font(.callout).foregroundStyle(.secondary)
    }

    // MARK: 候选窗

    @ViewBuilder
    private var overall: some View {
        Section {
            fontPicker
            valueRow(String(localized: "候选字号"), \.fontSize, range: 12...24, step: 0.5)
            valueRow(String(localized: "圆角半径"), \.cornerRadius, range: 0...14)
        } footer: {
            Text("在画布上点选任意元素，可以单独设置它的颜色、大小和样式。")
        }
    }

    private var fontPicker: some View {
        Picker("字体", selection: Binding(
            get: { options.fontFamily },
            set: { val in store.updateAppearance { $0.fontFamily = val } }
        )) {
            Text("系统默认").tag("")
            ForEach(store.availableFonts, id: \.self) { Text($0).tag($0) }
            if !options.fontFamily.isEmpty, !store.availableFonts.contains(options.fontFamily) {
                Text(options.fontFamily).tag(options.fontFamily)
            }
        }
    }

    @ViewBuilder
    private var panel: some View {
        Section {
            colorRow(String(localized: "背景颜色"), hex: \.panelBackgroundHex)
            valueRow(String(localized: "圆角半径"), \.cornerRadius, range: 0...14)
            valueRow(String(localized: "左右留白"), \.panelPaddingX, range: 0...24)
            valueRow(String(localized: "上下留白"), \.panelPaddingY, range: 0...20)
        }
        material
        if sceneOff {
            borderSection
            panelShadowSection
        }
    }

    @ViewBuilder
    private var highlight: some View {
        Section {
            colorRow(String(localized: "背景颜色"), hex: \.highlightBackgroundHex)
            valueRow(String(localized: "行高"), \.itemHeight, range: 18...38)
            valueRow(String(localized: "左右留白"), \.itemPaddingX, range: 4...24)
            valueRow(String(localized: "候选间距"), \.itemSpacing, range: 0...12)
        }
        material
        if sceneOff { highlightShadowSection }
    }

    private func text(_ color: WritableKeyPath<AppearanceSettings, String>, highlighted: Bool) -> some View {
        Group {
            Section {
                colorRow(String(localized: "颜色"), hex: color)
                if highlighted {
                    // 显示实际用的字重（跟随时按“加粗”展开），一拖就成了单独的值；旧开关同步为“是否 ≥ 600”
                    weightRow(\.highlightWeight) { $0.highlightFontWeight = $1; $0.boldHighlight = $1 >= 600 }
                } else {
                    weightRow(\.fontWeight) { $0.fontWeight = $1 }
                }
            }
            Section("全部候选") {
                fontPicker
                valueRow(String(localized: "字号"), \.fontSize, range: 12...24, step: 0.5)
            }
        }
    }

    private func weightRow(_ get: KeyPath<AppearanceSettings, Double>,
                           _ set: @escaping (inout AppearanceSettings, Double) -> Void) -> some View {
        sliderRow(title: String(localized: "粗细"),
                  value: Binding(get: { store.appearance[keyPath: get] }, set: { v in store.updateAppearance { set(&$0, v) } }),
                  range: 100...900, step: 50, unit: "")
    }

    private var label: some View {
        Section {
            colorRow(String(localized: "颜色"), hex: \.labelColorHex)
            colorRow(String(localized: "选中时（同高亮文字）"), hex: \.highlightTextColorHex)
            valueRow(String(localized: "字号"), \.labelFontSize, range: 9...18, step: 0.5)
            weightRow(\.labelWeight) { $0.labelFontWeight = $1 }
        } footer: {
            Text("注释和 AI 标志的字号、粗细与序号相同。")
        }
    }

    @ViewBuilder
    private var comment: some View {
        Section {
            Toggle("拼音等注释", isOn: Binding(get: { options.showCommentText },
                                               set: { v in store.updateAppearance { $0.showCommentText = v } }))
            Toggle("AI 标志 ◇ ❖", isOn: Binding(get: { options.showModelBadge },
                                                set: { v in store.updateAppearance { $0.showModelBadge = v } }))
            colorRow(String(localized: "颜色"), hex: \.commentColorHex)
            colorRow(String(localized: "选中时（同高亮文字）"), hex: \.highlightTextColorHex)
        }
        badgeSection
    }

    private var pager: some View {
        Section {
            Toggle("显示翻页箭头", isOn: Binding(get: { options.showPagination },
                                                 set: { v in store.updateAppearance { $0.showPagination = v } }))
            Group {
                colorRow(String(localized: "颜色"), hex: \.pagerColorHex)
                valueRow(String(localized: "大小"), \.pagerFontSize, range: AppearanceSettings.pagerSizeRange, step: 0.5)
                weightRow(\.pagerFontWeight) { $0.pagerFontWeight = $1 }
                valueRow(String(localized: "间距"), \.pagerSpacing, range: AppearanceSettings.pagerSpacingRange)
            }
            .disabled(!options.showPagination)
        } footer: {
            Text("已经到第一页或最后一页时，对应的箭头会变淡。")
        }
    }

    /// 边框：统一粗细，或打开“分别设置四边粗细”后逐边调
    private var borderSection: some View {
        Section("描边") {
            colorRow(String(localized: "描边颜色"), hex: \.borderColorHex)
            Toggle("分别设置四边粗细", isOn: Binding(
                get: { options.borderPerSide },
                set: { on in
                    store.updateAppearance {
                        if on {
                            let w = $0.borderWidth
                            ($0.borderTop, $0.borderRight, $0.borderBottom, $0.borderLeft) = (w, w, w, w)
                        } else {
                            $0.borderWidth = max($0.borderTop, $0.borderRight, $0.borderBottom, $0.borderLeft)
                        }
                        $0.borderPerSide = on
                    }
                }
            ))
            if options.borderPerSide {
                borderRow(String(localized: "上边"), \.borderTop)
                borderRow(String(localized: "右边"), \.borderRight)
                borderRow(String(localized: "下边"), \.borderBottom)
                borderRow(String(localized: "左边"), \.borderLeft)
            } else {
                borderRow(String(localized: "粗细"), \.borderWidth)
            }
        }
    }

    private func borderRow(_ title: String, _ kp: WritableKeyPath<AppearanceSettings, Double>) -> some View {
        valueRow(title, kp, range: AppearanceSettings.borderRange, step: 0.5)
    }

    // MARK: 材质

    @ViewBuilder
    private var material: some View {
        if studio.materialShown {
            Group {
                Section("材质") {
                    let slots = studio.panelSlotsHere
                    if selected == .panel, slots.count > 1 {
                        Picker("部位", selection: Binding(get: { studio.slot }, set: { studio.slot = $0 })) {
                            ForEach(slots, id: \.self) { Text(SceneStudio.title($0)).tag($0) }
                        }
                    }
                    MaterialPicker(studio: studio)
                    if studio.hasMaterial {
                        materialRow(String(localized: "光滑"), .smooth, 0...100, unit: "%")
                        materialRow(String(localized: "厚度"), .thickness, 0...20, step: 0.5, unit: "pt")
                        materialRow(String(localized: "颗粒感"), .grain, 0...100, unit: "%")
                        materialRow(String(localized: "金属感"), .metal, 0...100, unit: "%")
                        materialRow(String(localized: "发光"), .glow, 0...300, step: 5, unit: "%")
                        if let glowColor = studio.glowColor {
                            ColorRow(title: String(localized: "发光颜色"), hex: glowColor, opacity: false) { studio.setGlowColor($0) }
                        }
                        materialRow(String(localized: "不透明度"), .opacity, 0...100, unit: "%")
                        Toggle("材质渐变", isOn: Binding(get: { studio.gradientEnabled }, set: { studio.gradientEnabled = $0 }))
                        if let grad = studio.gradient {
                            ColorRow(title: String(localized: "渐变到"), hex: grad.base, opacity: false) { studio.setGradientBase($0) }
                            materialRow(String(localized: "渐变方向"), .gradientAngle, 0...360, step: 5, unit: "°")
                        }
                    }
                }
                if studio.hasMaterial {
                    Section("形状") {
                        Toggle("切角", isOn: Binding(get: { studio.chamfer }, set: { studio.chamfer = $0 }))
                        materialRow(String(localized: "投影"), .elevation, 0...24, step: 0.5, unit: "pt")
                        if studio.canLift { materialRow(String(localized: "上浮"), .lift, 0...12, step: 0.5, unit: "pt") }
                    }
                    Section("描边") {
                        materialRow(String(localized: "粗细"), .outlineWidth, 0...8, step: 0.25, unit: "pt")
                        if let outline = studio.outline {
                            ColorRow(title: String(localized: "颜色"), hex: outline.from, opacity: false) { studio.setOutlineColor(end: false, $0) }
                            ColorRow(title: String(localized: "渐变到"), hex: outline.to, opacity: false) { studio.setOutlineColor(end: true, $0) }
                            materialRow(String(localized: "不透明度"), .outlineOpacity, 0...100, unit: "%")
                            if studio.outlineCanFlow {
                                materialRow(String(localized: "每秒流动"), .outlineSpeed, -180...180, step: 5, unit: "°")
                            }
                        }
                    }
                }
            }
            .disabled(!studio.materialEditable)
        }
    }

    private func materialRow(_ title: String, _ f: SceneStudio.MaterialField, _ range: ClosedRange<Double>, step: Double = 1,
                             unit: String) -> some View {
        sliderRow(title: title, value: Binding(get: { studio.value(f) }, set: { studio.set(f, $0) }), range: range, step: step, unit: unit)
    }

    // MARK: 场景

    @ViewBuilder
    private var scene: some View {
        Section {
            Picker("场景主题", selection: Binding(get: { store.appearance.sceneTheme }, set: { studio.selectScene($0) })) {
                Text("无").tag("")
                ForEach(studio.themes) { Text($0.name).tag($0.id) }
            }
            if studio.sceneFailed, !store.appearance.sceneTheme.isEmpty {
                Label("场景文件缺失或有误，已按普通样式显示。", systemImage: "exclamationmark.triangle")
                    .foregroundStyle(.red)
            }
            if studio.sceneActive {
                scaleRow(String(localized: "灯光强度"), \.sceneLight)
                scaleRow(String(localized: "投影大小"), \.sceneShadow)
                if studio.sceneMoves { scaleRow(String(localized: "动画速度"), \.sceneSpeed) }
            }
        } footer: {
            Text("场景用光影、材质和立体装饰绘制候选框。改动内置场景时会自动另存一份，原来的不变。")
        }
        if studio.sceneActive {
            Section("场景氛围与排版") {
                Picker("排版样式", selection: Binding(get: { studio.layoutTemplate }, set: { studio.layoutTemplate = $0 })) {
                    Text("默认").tag("")
                    Text("常规").tag("classic")
                    Text("胶囊").tag("pill")
                    Text("独立卡片").tag("card_grid")
                    Text("极简").tag("minimal_inline")
                }
                ColorRow(title: String(localized: "环境光颜色"), hex: studio.ambientColor, opacity: false) { studio.setAmbientColor($0) }
                sliderRow(title: String(localized: "环境光强度"),
                          value: Binding(get: { studio.ambientIntensity }, set: { studio.ambientIntensity = $0 }),
                          range: 0...200, step: 5, unit: "%")
                sliderRow(title: String(localized: "泛光"),
                          value: Binding(get: { studio.glare }, set: { studio.glare = $0 }),
                          range: 0...100, step: 5, unit: "%")
            }
            .disabled(!studio.editable)
        }
        if studio.isOwn {
            Section {
                NameField(title: "场景名称", value: studio.sceneName) { studio.renameScene($0) }
                Button("删除这个场景…", role: .destructive) { confirmDelete = true }
                    .confirmationDialog("删除场景“\(studio.sceneName)”？", isPresented: $confirmDelete) {
                        Button("删除", role: .destructive) { studio.deleteScene() }
                        Button("取消", role: .cancel) {}
                    } message: {
                        Text("删除后无法撤销。")
                    }
            }
        }
    }

    private func scaleRow(_ title: String, _ kp: WritableKeyPath<AppearanceSettings, Double>) -> some View {
        sliderRow(title: title,
                  value: Binding(get: { (store.appearance[keyPath: kp] * 100).rounded() },
                                 set: { v in store.updateAppearance { $0[keyPath: kp] = v / 100 } }),
                  range: 0...200, step: 5, unit: "%")
    }

    @ViewBuilder
    private var part: some View {
        if let p = studio.part {
            Section {
                NameField(title: "名称", value: studio.partName) { studio.partName = $0 }
                Toggle("显示", isOn: Binding(get: { studio.isShown(p) }, set: { studio.setShown(p, $0) }))
                if !studio.linkedParts.isEmpty {
                    Toggle(isOn: Binding(get: { studio.linked }, set: { studio.linked = $0 })) {
                        Text("和重合的部件一起调整")
                        Text(studio.linkSummary)
                    }
                }
            }
            Section {
                if p.kind != .model {
                    ColorRow(title: String(localized: "颜色"), hex: studio.partColor(p), opacity: false) { studio.setPartColor($0) }
                }
                switch p.kind {
                case .light:
                    partRow(String(localized: "亮度"), .strength, 0...300, step: 5, unit: "%")
                    partRow(String(localized: "离候选框的高度"), .height, 5...500, step: 5, unit: "pt")
                case .model:
                    partRow(String(localized: "大小"), .size, 8...128, unit: "pt")
                    Picker("位置", selection: Binding(get: { studio.behind }, set: { studio.behind = $0 })) {
                        Text("候选框前面").tag(false)
                        Text("候选框后面").tag(true)
                    }
                    partRow(String(localized: "水平朝向"), .yaw, -180...180, step: 5, unit: "°")
                    partRow(String(localized: "平面旋转"), .roll, -180...180, step: 5, unit: "°")
                case .ring:
                    scaleRows
                    partRow(String(localized: "线条粗细"), .line, 0.25...12, step: 0.25, unit: "pt")
                    partRow(String(localized: "前半圈不透明度"), .front, 0...100, unit: "%")
                    partRow(String(localized: "后半圈不透明度"), .back, 0...100, unit: "%")
                    partRow(String(localized: "发光"), .ringGlow, 0...24, step: 0.5, unit: "pt")
                    partRow(String(localized: "分段数"), .ringCount, 1...36, unit: "")
                    partRow(String(localized: "起始角度"), .ringStart, 0...360, step: 5, unit: "°")
                    partRow(String(localized: "刻度长度"), .ringTicks, 0...20, step: 0.5, unit: "pt")
                    if studio.hasArc {
                        partRow(String(localized: "弧长（360 为整圈）"), .arc, 10...360, step: 5, unit: "°")
                        Toggle("拖尾", isOn: Binding(get: { studio.trail }, set: { studio.trail = $0 }))
                    }
                case .halo:
                    if studio.fixedSize { partRow(String(localized: "大小"), .diameter, 10...300, step: 2, unit: "pt") } else { scaleRows }
                    partRow(String(localized: "不透明度"), .opacity, 0...100, unit: "%")
                }
                if p.kind == .model || p.kind == .ring {
                    partRow(String(localized: "倾斜"), .tilt, -90...90, unit: "°")
                    partRow(String(localized: "每秒转动"), .turn, -180...180, unit: "°")
                }
                Picker("跟随", selection: Binding(get: { studio.followsSelected }, set: { studio.followsSelected = $0 })) {
                    Text("候选框").tag(false)
                    Text("选中的候选").tag(true)
                }
                LabeledContent("快速对齐") {
                    HStack(spacing: 6) {
                        Button("水平居中") { studio.centerPart(axis: 0) }
                        Button("垂直居中") { studio.centerPart(axis: 1) }
                    }
                    .controlSize(.small)
                }
            } footer: {
                Text("在画布上拖动可以调整位置。")
            }
            if p.kind == .light || p.kind == .halo || p.kind == .model {
                Section("动态效果") {
                    if p.kind == .light || p.kind == .halo {
                        Toggle("明暗呼吸", isOn: Binding(get: { studio.pulseEnabled }, set: { studio.pulseEnabled = $0 }))
                        if studio.pulseEnabled {
                            partRow(String(localized: "呼吸幅度"), .pulseAmount, 5...100, step: 5, unit: "%")
                            partRow(String(localized: "呼吸周期"), .pulsePeriod, 0.5...12, step: 0.5, unit: "s")
                        }
                    }
                    Toggle("漂浮摆动", isOn: Binding(get: { studio.motionEnabled }, set: { studio.motionEnabled = $0 }))
                    if studio.motionEnabled {
                        let light = p.kind == .light
                        partRow(String(localized: "水平摆幅"), .motionX, light ? -100...100 : -40...40, step: light ? 5 : 1, unit: light ? "%" : "pt")
                        partRow(String(localized: "垂直摆幅"), .motionY, light ? -100...100 : -40...40, step: light ? 5 : 1, unit: light ? "%" : "pt")
                        partRow(String(localized: "摆动周期"), .motionPeriod, 0.5...12, step: 0.5, unit: "s")
                    }
                }
            }
            Section {
                HStack {
                    Button("复制") { studio.duplicatePart() }.help("复制（⌘D）")
                    Button("删除", role: .destructive) { studio.deletePart() }.help("删除（⌫）")
                }
            }
        }
    }

    @ViewBuilder
    private var scaleRows: some View {
        partRow(String(localized: "宽度"), .scaleX, 20...250, unit: "%")
        partRow(String(localized: "高度"), .scaleY, 20...250, unit: "%")
    }

    private func partRow(_ title: String, _ f: SceneStudio.PartField, _ range: ClosedRange<Double>, step: Double = 1, unit: String) -> some View {
        sliderRow(title: title, value: Binding(get: { studio.value(f) }, set: { studio.set(f, $0) }), range: range, step: step, unit: unit)
    }

    // MARK: 个性装饰

    private var decorSwitch: some View {
        Section {
            Toggle("启用个性装饰", isOn: Binding(get: { options.decorationsEnabled }, set: { studio.setShown(.decor, $0) }))
                .disabled(store.skinBusy)
        } footer: {
            Text("开启和关闭时各用一套基础样式，图片和参数都会保留。")
        }
    }

    // MARK: 行

    func valueRow(_ title: String, _ kp: WritableKeyPath<AppearanceSettings, Double>, range: ClosedRange<Double>, step: Double = 1) -> some View {
        sliderRow(title: title,
                  value: Binding(get: { store.appearance[keyPath: kp] }, set: { v in store.updateAppearance { $0[keyPath: kp] = v } }),
                  range: range, step: step, unit: "pt")
    }

    // Binding 初始化会读取当前值，延后到行内创建，避免整张 Form 订阅外观草稿。
    func sliderRow(
        title: String,
        value: @autoclosure @escaping () -> Binding<Double>,
        range: ClosedRange<Double>,
        step: Double,
        unit: String,
        compact: Bool = false
    ) -> some View {
        AppearanceSlider(title: title, binding: value, range: range, step: step, unit: unit, compact: compact)
    }

    func colorRow(_ title: String, hex keyPath: WritableKeyPath<AppearanceSettings, String>) -> some View {
        AppearanceColor(studio: studio, title: title, keyPath: keyPath)
    }
}

/// 材质预设；对不上任何一套时显示“自定义”
struct MaterialPicker: View {
    let studio: SceneStudio

    var body: some View {
        let index = studio.materialIndex
        Picker("预设", selection: Binding(get: { index ?? -1 }, set: { studio.setMaterial($0) })) {
            ForEach(SceneStudio.materials.indices, id: \.self) { Text(SceneStudio.materials[$0].name).tag($0) }
            if index == nil { Text("自定义").tag(-1) }
        }
    }
}

/// 滑块加数字框。标题和数字在上，滑块在下，属性栏再窄也放得下；compact 时排成一行
struct AppearanceSlider: View {
    let title: String
    let binding: () -> Binding<Double>
    let range: ClosedRange<Double>
    let step: Double
    let unit: String
    let compact: Bool
    /// 场景文件里的值可能超出滑块原本的范围：先容得下它，拖回来之后也不缩，免得滑块在手里跳
    @State private var reach: ClosedRange<Double>?

    var body: some View {
        let value = binding(), v = value.wrappedValue
        let known = reach ?? range
        let full = min(known.lowerBound, v)...max(known.upperBound, v)
        let slider = Slider(value: Binding(get: { v }, set: { raw in
            // 不逐个绘制刻度，写回时按步长对齐
            let snapped = (range.lowerBound + ((raw - range.lowerBound) / step).rounded() * step).clamped(to: full)
            if snapped != value.wrappedValue { value.wrappedValue = snapped }
        }), in: full)
        .labelsHidden()
        .controlSize(.small)
        .accessibilityLabel(title)
        .accessibilityAdjustableAction { direction in
            value.wrappedValue = (value.wrappedValue + (direction == .increment ? step : -step)).clamped(to: full)
        }
        let field = HStack(spacing: 5) {
            NumericField(title: title, value: v, range: full, step: step) { value.wrappedValue = $0 }
            Text(unit).foregroundStyle(.secondary).frame(minWidth: 16, alignment: .leading)
        }
        Group {
            if compact {
                HStack(spacing: 8) {
                    Text(title).frame(width: 56, alignment: .leading)
                    slider.frame(minWidth: 60)
                    field
                }
            } else {
                VStack(alignment: .leading, spacing: 3) {
                    HStack {
                        Text(title)
                        Spacer(minLength: 8)
                        field
                    }
                    slider
                }
            }
        }
        .onChange(of: v, initial: true) { old, new in
            let next = min(known.lowerBound, old, new)...max(known.upperBound, old, new)
            if next != known { reach = next }
        }
    }
}

private struct AppearanceColor: View {
    let studio: SceneStudio
    let title: String
    let keyPath: WritableKeyPath<AppearanceSettings, String>

    var body: some View {
        ColorRow(title: title, hex: studio.color(keyPath), opacity: true) { studio.setColor(keyPath, $0) }
    }
}

struct ColorRow: View {
    let title: String
    let hex: String
    let opacity: Bool
    let set: (String) -> Void

    var body: some View {
        LabeledContent(title) {
            HStack(alignment: .firstTextBaseline, spacing: 8) {
                Text(hex.uppercased())
                    .font(.caption.monospaced())
                    .foregroundStyle(.secondary)
                HexColorPicker(title: title, hex: hex, opacity: opacity, set: set)
                    .alignmentGuide(.firstTextBaseline) { $0[VerticalAlignment.center] + 4.5 }     // 色块没有文字，按中心对齐标签
            }
        }
    }
}

/// 名称输入框：回车或离开时生效
private struct NameField: View {
    let title: LocalizedStringKey
    let value: String
    let commit: (String) -> Void
    @State private var text = ""
    @FocusState private var focused: Bool

    var body: some View {
        TextField(title, text: $text)
            .focused($focused)
            .onSubmit(apply)
            .onChange(of: focused) { if !focused { apply() } }
            .onChange(of: value, initial: true) { if !focused { text = value } }
    }

    private func apply() {
        if text != value { commit(text) }
        text = value
    }
}
