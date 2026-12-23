import AppKit
import SwiftUI

/// 绘境的属性栏：上面选元素，下面只显示选中元素的设置
struct StudioInspector: View {
    @ObservedObject var store: SettingsStore
    let studio: SceneStudio

    var body: some View {
        let items = studio.structure
        VStack(spacing: 0) {
            Picker("当前图层", selection: Binding(get: { studio.selected }, set: { studio.select($0) })) {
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
    @State private var task: SceneTask?

    /// 个性装饰关闭时只锁住各项设置，仍可查看
    var locked: Bool { !options.decorationsEnabled }
    private var sceneOff: Bool { !studio.sceneActive }

    var body: some View {
        SettingsForm {
            if let notice = studio.lightNotice {
                Section {
                    HStack {
                        Text(notice).font(.callout)
                        Spacer()
                        Button("撤销") { studio.removeAddedLight() }.controlSize(.small)
                    }
                }
            }
            switch selected {
            case .overall: overall
            case .panel: panel
            case .highlight: highlight
            case .text: text(\.textColorHex, highlighted: false)
            case .highlightText: text(\.highlightTextColorHex, highlighted: true)
            case .label: label
            case .comment: comment
            case .marker: marker
            case .pager: pager
            case .scene: scene
            case .part: part.disabled(!studio.editable)
            case .decor: decorSwitch
            case .background:
                decorSwitch
                if studio.sceneActive { note("使用场景时，背景由场景绘制，不显示背景图片。") }
                backgroundSection
            case .widget: decorSwitch; widgetSection
            case .frame: decorSwitch; frameSection
            }
            if let k = selected.offsetKeys { placement(k.x, k.y) }
            if !selected.ownNumbers.isEmpty { OwnReset(store: store, target: selected, sceneOff: sceneOff) }
            if studio.recolored, [.panel, .highlight, .text, .highlightText, .label, .comment, .marker, .pager].contains(selected) {
                Section { Button("重置为场景配色") { studio.resetColors() } }
            }
        }
    }

    /// 各种文字与前一项的间距和平移
    private func placement(_ x: WritableKeyPath<AppearanceSettings, Double?>, _ y: WritableKeyPath<AppearanceSettings, Double?>) -> some View {
        Section("间距与位置") {
            switch selected {
            case .label:
                ownRow(String(localized: "与候选文字间距"), \.labelSpacing, AppearanceSettings.ownSpacingRange, step: 0.5) { Self.space($0.resolvedLabelFont()) }
            case .comment:
                ownRow(String(localized: "与候选文字间距"), \.commentSpacing, AppearanceSettings.ownSpacingRange, step: 0.5) { Self.space($0.resolvedCommentFont()) }
            case .marker: valueRow(String(localized: "间距微调"), \.badgeOffsetX, range: AppearanceSettings.badgeOffsetRange, step: 0.5)
            case .pager: valueRow(String(localized: "箭头间距"), \.pagerSpacing, range: AppearanceSettings.pagerSpacingRange)
            default: EmptyView()
            }
            ownRow(String(localized: "X 偏移"), x, AppearanceSettings.textOffsetRange, step: 0.5) { _ in 0 }
            ownRow(String(localized: "Y 偏移"), y, selected == .marker ? AppearanceSettings.badgeOffsetRange : AppearanceSettings.textOffsetRange, step: 0.5) { _ in 0 }
        }
    }

    /// 没有单独设时的间距，取到半格
    private static func space(_ font: NSFont) -> Double { (CandidateStyle.space(font) * 2).rounded() / 2 }

    /// 可以不设的一项：没设时显示跟随的值，一拖就成了单独的值
    private func ownRow(_ title: String, _ kp: WritableKeyPath<AppearanceSettings, Double?>, _ range: ClosedRange<Double>, step: Double = 1,
                        unit: String = "pt", follow: @escaping (AppearanceSettings) -> Double) -> some View {
        sliderRow(title: title,
                  value: Binding(get: { store.appearance[keyPath: kp] ?? follow(store.appearance) },
                                 set: { v in store.updateAppearance { $0[keyPath: kp] = v } }),
                  range: range, step: step, unit: unit)
    }

    private func ownColor(_ title: String, _ kp: SceneStudio.OwnColorKey, follow: @escaping () -> String) -> some View {
        OwnColorRow(studio: studio, title: title, keyPath: kp, follow: follow)
    }

    /// 选中颜色没设时同选中文字
    private func selectedColor(_ kp: SceneStudio.OwnColorKey) -> some View {
        ownColor(String(localized: "选中颜色"), kp) { studio.color(\.highlightTextColorHex) }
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
        }
        Section("排版与间距") {
            // 场景指定了版式时以场景的为准
            if sceneOff || studio.layoutTemplate.isEmpty {
                Picker("版式", selection: Binding(
                    get: { store.appearance.renderTemplate ?? CandidateTemplate.classic.rawValue },
                    set: { v in store.updateAppearance { $0.renderTemplate = v == CandidateTemplate.classic.rawValue ? nil : v } }
                )) {
                    Text("常规").tag(CandidateTemplate.classic.rawValue)
                    Text("胶囊").tag(CandidateTemplate.pill.rawValue)
                    Text("独立卡片").tag(CandidateTemplate.cardGrid.rawValue)
                    Text("极简").tag(CandidateTemplate.minimalInline.rawValue)
                }
            }
            valueRow(String(localized: "行高"), \.itemHeight, range: 18...38)
            valueRow(String(localized: "候选间距"), \.itemSpacing, range: 0...12)
            valueRow(String(localized: "条目水平内边距"), \.itemPaddingX, range: 4...24)
            fold(String(localized: "独立左右内边距"), changed([\.itemPaddingLeft, \.itemPaddingRight])) {
                paddingSides([(.left, String(localized: "左"), \.itemPaddingLeft, { $0.itemPaddingX / 2 }),
                              (.right, String(localized: "右"), \.itemPaddingRight, { $0.itemPaddingX / 2 })])
            }
        }
    }

    /// 折叠着的几项里有单独设过的，在标题右边写明
    private func changed(_ keys: [KeyPath<AppearanceSettings, Double?>]) -> String {
        keys.contains { store.appearance[keyPath: $0] != nil } ? String(localized: "已修改") : ""
    }

    private typealias PaddingSide = (cell: StrokeModel.Cell, title: String, key: WritableKeyPath<AppearanceSettings, Double?>,
                                     follow: (AppearanceSettings) -> Double)

    /// 独立内边距：图标选边，单独设过的边带小圆点
    private func paddingSides(_ sides: [PaddingSide]) -> some View {
        SideSliders(sides: {
            let a = store.appearance
            return sides.map { s in
                SideSliders.Side(cell: s.cell, title: s.title, on: a[keyPath: s.key] != nil,
                                 value: "\(NumericField.format(a[keyPath: s.key] ?? s.follow(a), step: 1)) pt")
            }
        }) { side in
            guard let s = sides.first(where: { $0.cell == side.cell }) else { return AnyView(EmptyView()) }
            return AnyView(ownRow(s.title, s.key, AppearanceSettings.ownPaddingRange, follow: s.follow))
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
            fold(String(localized: "内边距")) {
                valueRow(String(localized: "水平内边距"), \.panelPaddingX, range: 0...24)
                valueRow(String(localized: "垂直内边距"), \.panelPaddingY, range: 0...20)
            }
            fold(String(localized: "独立四边内边距"),
                 changed([\.panelPaddingLeft, \.panelPaddingTop, \.panelPaddingRight, \.panelPaddingBottom])) {
                paddingSides([(.top, String(localized: "上"), \.panelPaddingTop, { $0.panelPaddingY }),
                              (.right, String(localized: "右"), \.panelPaddingRight, { $0.panelPaddingX }),
                              (.bottom, String(localized: "下"), \.panelPaddingBottom, { $0.panelPaddingY }),
                              (.left, String(localized: "左"), \.panelPaddingLeft, { $0.panelPaddingX })])
            }
            fold(String(localized: "尺寸")) {
                ownRow(String(localized: "最小宽度"), \.panelMinWidth, AppearanceSettings.panelMinWidthRange, step: 10) { _ in 60 }
                ownRow(String(localized: "最大宽度"), \.panelMaxWidth, AppearanceSettings.panelMaxWidthRange, step: 10) { _ in AppearanceSettings.panelMaxWidthRange.upperBound }
            }
            if sceneOff {
                Toggle("玻璃高光", isOn: Binding(get: { store.appearance.glassSheen == true },
                                             set: { v in store.updateAppearance { $0.glassSheen = v ? true : nil } }))
                gradientGroup(\.panelBackgroundHex, end: \.panelGradientEndHex, angle: \.panelGradientAngle,
                              default: AppearanceSettings.panelGradientAngleDefault)
                borderGroup
                panelShadowGroup
            }
            if studio.boardsEditable { boards }
        }
        material
    }

    /// 有哪几块底板。输入码底板只衬在输入码下面，Mac 的输入码显示在光标处，所以只有场景里已经有时才列出
    private var boards: some View {
        fold(String(localized: "背景层"), studio.boardsSummary) {
            board(.panel)
            board(.item)
            if studio.hasBoard(.header) { board(.header) }
        }
    }

    private func board(_ s: SceneSlot) -> some View {
        Toggle(isOn: Binding(get: { studio.hasBoard(s) }, set: { studio.setBoard(s, $0) })) {
            Text(SceneStudio.title(s))
            if s == .item { Text("布局会切换为独立卡片。") }
        }
    }

    @ViewBuilder
    private var highlight: some View {
        Section {
            colorRow(String(localized: "背景颜色"), hex: \.highlightBackgroundHex)
            ownRow(String(localized: "高度"), \.highlightHeight, AppearanceSettings.highlightHeightRange) { $0.itemHeight }
            ownRow(String(localized: "圆角半径"), \.highlightCornerRadius, AppearanceSettings.ownSpacingRange) { $0.cornerRadius }
            if sceneOff {
                gradientGroup(\.highlightBackgroundHex, end: \.highlightGradientEndHex, angle: \.highlightGradientAngle, default: 0)
                highlightBorderGroup
                highlightShadowGroup
            }
        }
        material
    }

    private func text(_ color: WritableKeyPath<AppearanceSettings, String>, highlighted: Bool) -> some View {
        Group {
            Section {
                colorRow(String(localized: "颜色"), hex: color)
                if highlighted {
                    ownRow(String(localized: "字号"), \.highlightFontSize, AppearanceSettings.ownSizeRange, step: 0.5) { $0.fontSize }
                    // 显示实际用的字重（跟随时按“加粗”展开），一拖就成了单独的值；旧开关同步为“是否 ≥ 600”
                    weightRow(\.highlightWeight) { $0.highlightFontWeight = $1; $0.boldHighlight = $1 >= 600 }
                } else {
                    weightRow(\.fontWeight) { $0.fontWeight = $1 }
                }
            }
            Section("全部候选") {
                fontPicker
                valueRow(String(localized: "候选字号"), \.fontSize, range: 12...24, step: 0.5)
            }
        }
    }

    private func weightRow(_ get: KeyPath<AppearanceSettings, Double>,
                           _ set: @escaping (inout AppearanceSettings, Double) -> Void) -> some View {
        sliderRow(title: String(localized: "字重"),
                  value: Binding(get: { store.appearance[keyPath: get] }, set: { v in store.updateAppearance { set(&$0, v) } }),
                  range: 100...900, step: 50, unit: "")
    }

    private var label: some View {
        Section {
            OwnFont(store: store, keyPath: \.labelFontFamily, follow: "跟随候选文字")
            valueRow(String(localized: "字号"), \.labelFontSize, range: 9...18, step: 0.5)
            weightRow(\.labelWeight) { $0.labelFontWeight = $1 }
            colorRow(String(localized: "颜色"), hex: \.labelColorHex)
            selectedColor(\.highlightLabelColorHex)
        }
    }

    private var comment: some View {
        Section {
            Toggle("显示", isOn: Binding(get: { options.showCommentText },
                                         set: { v in store.updateAppearance { $0.showCommentText = v } }))
            Group {
                OwnFont(store: store, keyPath: \.commentFontFamily, follow: "跟随候选文字")
                ownRow(String(localized: "字号"), \.commentFontSize, AppearanceSettings.ownSizeRange, step: 0.5) { $0.labelFontSize }
                ownRow(String(localized: "字重"), \.commentFontWeight, 100...900, step: 50, unit: "") { $0.labelWeight }
                colorRow(String(localized: "颜色"), hex: \.commentColorHex)
                selectedColor(\.highlightCommentColorHex)
            }
            .disabled(!options.showCommentText)
        }
    }

    /// AI 标记（◇、❖）
    private var marker: some View {
        Section {
            Toggle("显示", isOn: Binding(get: { options.showModelBadge },
                                         set: { v in store.updateAppearance { $0.showModelBadge = v } }))
            Group {
                sliderRow(title: String(localized: "大小"),
                          value: Binding(get: { (store.appearance.badgeScale * 100).rounded() },
                                         set: { v in store.updateAppearance { $0.badgeScale = v / 100 } }),
                          range: 50...200, step: 5, unit: "%")
                sliderRow(title: String(localized: "线宽"),
                          value: Binding(get: { ((store.appearance.badgeStroke ?? 1) * 100).rounded() },
                                         set: { v in store.updateAppearance { $0.badgeStroke = v == 100 ? nil : v / 100 } }),
                          range: 50...300, step: 5, unit: "%")
                if sceneOff {
                    ownColor(String(localized: "颜色"), \.markerColorHex) { studio.color(\.commentColorHex) }
                } else if studio.editable {
                    ColorRow(title: String(localized: "颜色"), hex: studio.markerColor, opacity: false) { studio.setMarkerColor($0) }
                }
                selectedColor(\.highlightMarkerColorHex)
            }
            .disabled(!options.showModelBadge)
        } footer: {
            Text("◇ 表示 AI 模型参与，❖ 表示语法模型参与。")
        }
    }

    private var pager: some View {
        Section {
            Toggle("显示翻页箭头", isOn: Binding(get: { options.showPagination },
                                                 set: { v in store.updateAppearance { $0.showPagination = v } }))
            Group {
                OwnFont(store: store, keyPath: \.pagerFontFamily, follow: "系统默认")
                valueRow(String(localized: "字号"), \.pagerFontSize, range: AppearanceSettings.pagerSizeRange, step: 0.5)
                weightRow(\.pagerFontWeight) { $0.pagerFontWeight = $1 }
                colorRow(String(localized: "颜色"), hex: \.pagerColorHex)
            }
            .disabled(!options.showPagination)
        }
    }

    /// 从背景颜色渐变到结束颜色，没设结束颜色就是纯色
    private func gradientGroup(_ from: WritableKeyPath<AppearanceSettings, String>, end: SceneStudio.OwnColorKey,
                               angle: WritableKeyPath<AppearanceSettings, Double?>, default standard: Double) -> some View {
        fold(String(localized: "渐变"), store.appearance[keyPath: end] == nil ? "" : String(localized: "已修改")) {
            ownColor(String(localized: "结束颜色"), end) { studio.color(from) }
            if store.appearance[keyPath: end] != nil {
                sliderRow(title: String(localized: "渐变角度"),
                          value: Binding(get: { let v = store.appearance[keyPath: angle] ?? standard; return v < 0 ? v + 360 : v },
                                         set: { v in store.updateAppearance { $0[keyPath: angle] = v == standard ? nil : v } }),
                          range: 0...360, step: 5, unit: "°")
            }
        }
    }

    /// 描边：整圈一样粗，或者四边、四角分别设置
    private var borderGroup: some View {
        fold(String(localized: "描边"), studio.borderSummary) {
            colorRow(String(localized: "描边颜色"), hex: \.borderColorHex)
            // 旧样式只分四边粗细，这里只让已有的外观还能调
            if options.borderPerSide, !options.borderSegmented {
                borderSides
            } else if !options.borderSegmented {
                borderRow(String(localized: "粗细"), \.borderWidth)
            }
            strokeEditor(studio.stroke(.panel))
        }
    }

    private var borderSides: some View {
        let keys: [(cell: StrokeModel.Cell, key: WritableKeyPath<AppearanceSettings, Double>)] =
            [(.top, \.borderTop), (.right, \.borderRight), (.bottom, \.borderBottom), (.left, \.borderLeft)]
        return SideSliders(sides: {
            let a = store.appearance
            return keys.map { k in
                let v = a[keyPath: k.key]
                return SideSliders.Side(cell: k.cell, title: k.cell.title, on: v > 0,
                                        value: v > 0 ? "\(NumericField.format(v, step: 0.5)) pt" : String(localized: "不画"))
            }
        }) { side in
            guard let k = keys.first(where: { $0.cell == side.cell }) else { return AnyView(EmptyView()) }
            return AnyView(borderRow(side.title, k.key))
        }
    }

    private var highlightBorderGroup: some View {
        fold(String(localized: "描边"), studio.highlightBorderSummary) {
            colorRow(String(localized: "描边颜色"), hex: \.highlightStrokeHex)
            if !options.highlightBorderSegmented { borderRow(String(localized: "粗细"), \.highlightStrokeWidth) }
            strokeEditor(studio.stroke(.highlight))
        }
    }

    private func strokeEditor(_ model: StrokeModel) -> StrokeEditor {
        StrokeEditor(model: model) { title, value, range, step, unit in
            AnyView(sliderRow(title: title, value: value, range: range, step: step, unit: unit))
        }
    }

    private func borderRow(_ title: String, _ kp: WritableKeyPath<AppearanceSettings, Double>) -> some View {
        valueRow(title, kp, range: AppearanceSettings.borderRange, step: 0.5)
    }

    // MARK: 材质

    @ViewBuilder
    private var material: some View {
        if studio.materialShown {
            Section("材质") {
                let slots = studio.panelSlotsHere
                if selected == .panel, slots.count > 1 {
                    Picker("编辑对象", selection: Binding(get: { studio.slot }, set: { studio.slot = $0 })) {
                        ForEach(slots, id: \.self) { Text(SceneStudio.title($0)).tag($0) }
                    }
                }
                MaterialPicker(studio: studio)
                if studio.hasMaterial {
                    if studio.needsLight {
                        HStack {
                            note("没有灯光，看不出质感。")
                            Spacer()
                            Button("添加主灯") { studio.addMainLight() }.controlSize(.small)
                        }
                    }
                    if studio.hasOwnColor {
                        ColorRow(title: String(localized: "颜色"), hex: studio.materialColor, opacity: false) { studio.setMaterialColor($0) }
                    }
                    materialRow(String(localized: "不透明度"), .opacity, 0...100, unit: "%")
                    surfaceGroup
                    textureGroup
                    shapeGroup
                    outlineGroup
                }
            }
            .disabled(!studio.materialEditable)
        }
    }

    private var surfaceGroup: some View {
        fold(String(localized: "质感")) {
            materialRow(String(localized: "光滑度"), .smooth, 0...100, unit: "%")
            materialRow(String(localized: "厚度"), .thickness, 0...20, step: 0.5, unit: "pt")
            materialRow(String(localized: "颗粒"), .grain, 0...100, unit: "%")
            materialRow(String(localized: "金属度"), .metal, 0...100, unit: "%")
            materialRow(String(localized: "自发光"), .glow, 0...300, step: 5, unit: "%")
            if let glowColor = studio.glowColor {
                ColorRow(title: String(localized: "自发光颜色"), hex: glowColor, opacity: false) { studio.setGlowColor($0) }
            }
        }
    }

    private var textureGroup: some View {
        fold(String(localized: "渐变与纹理"), studio.textureSummary) {
            if studio.canGradient {
                Toggle("渐变", isOn: Binding(get: { studio.gradientEnabled }, set: { studio.gradientEnabled = $0 }))
                if let end = studio.gradient?.color {
                    ColorRow(title: String(localized: "结束颜色"), hex: end, opacity: false) { studio.setGradientColor($0) }
                    materialRow(String(localized: "渐变角度"), .gradientAngle, 0...360, step: 5, unit: "°")
                }
            }
            Toggle("点阵纹理", isOn: Binding(get: { studio.hasDots }, set: { studio.hasDots = $0 }))
            if studio.hasDots {
                materialRow(String(localized: "圆点间距"), .dotSpacing, 4...64, unit: "pt")
                materialRow(String(localized: "圆点半径"), .dotRadius, 0.25...4, step: 0.25, unit: "pt")
                materialRow(String(localized: "圆点强度"), .dotStrength, 0...100, unit: "%")
            }
        }
    }

    private var shapeGroup: some View {
        fold(String(localized: "形状与投影")) {
            Toggle("切角", isOn: Binding(get: { studio.chamfer }, set: { studio.chamfer = $0 }))
            materialRow(String(localized: "投影"), .elevation, 0...24, step: 0.5, unit: "pt")
            if studio.canLift { materialRow(String(localized: "抬升"), .lift, 0...12, step: 0.5, unit: "pt") }
        }
    }

    private var outlineGroup: some View {
        fold(String(localized: "描边"), studio.outlineSummary) {
            let stroke = studio.sceneStroke
            if !stroke.parts.segmented { materialRow(String(localized: "粗细"), .outlineWidth, 0...8, step: 0.25, unit: "pt") }
            strokeEditor(stroke)
            if let outline = studio.outline {
                ColorRow(title: String(localized: "起始颜色"), hex: outline.from, opacity: false) { studio.setOutlineColor(end: false, $0) }
                let middle = studio.outlineMiddle
                ForEach(middle.indices, id: \.self) { i in
                    ColorRow(title: i == 0 ? String(localized: "中间色标") : String(localized: "中间色标 \(i + 1)"), hex: middle[i], opacity: false) {
                        studio.setOutlineMiddle(at: i, $0)
                    }
                }
                ColorRow(title: String(localized: "结束颜色"), hex: outline.to, opacity: false) { studio.setOutlineColor(end: true, $0) }
                HStack(spacing: 6) {
                    Spacer()
                    Button("添加色标") { studio.addOutlineMiddle() }.disabled(!studio.canAddOutlineMiddle)
                    Button("移除色标") { studio.removeOutlineMiddle() }.disabled(middle.isEmpty)
                }
                .controlSize(.small)
                materialRow(String(localized: "不透明度"), .outlineOpacity, 0...100, unit: "%")
                if studio.outlineCanFlow {
                    materialRow(String(localized: "渐变角度"), .outlineAngle, 0...360, step: 5, unit: "°")
                    materialRow(String(localized: "流动速度"), .outlineSpeed, -180...180, step: 5, unit: "°/s")
                }
            }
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
            HStack {
                Picker("场景主题", selection: Binding(get: { studio.entry?.id ?? "" }, set: { id in
                    if let e = studio.entries.first(where: { $0.id == id }) { studio.selectScene(e.target) }
                })) {
                    ForEach(studio.entries) { Text($0.title).tag($0.id) }
                }
                if let entry = studio.entry, !entry.target.isEmpty {
                    Menu { SceneMenuItems(studio: studio, entry: entry, task: $task) } label: { Label("场景操作", systemImage: "ellipsis") }
                        .labelStyle(.iconOnly)
                        .menuIndicator(.hidden)
                        .fixedSize()
                        .help("场景操作")
                }
            }
            .sceneTasks(studio, $task)
            if studio.sceneFailed, !store.appearance.sceneTheme.isEmpty {
                Label("场景文件缺失或有误，已按普通样式显示。", systemImage: "exclamationmark.triangle")
                    .foregroundStyle(.red)
            }
            if studio.sceneActive {
                scaleRow(String(localized: "灯光强度"), \.sceneLight)
                scaleRow(String(localized: "投影强度"), \.sceneShadow)
                if studio.sceneMoves { scaleRow(String(localized: "动画速度"), \.sceneSpeed) }
            }
        }
        if studio.sceneActive {
            Section {
                Picker("布局", selection: Binding(get: { studio.layoutTemplate }, set: { studio.layoutTemplate = $0 })) {
                    Text("默认").tag("")
                    Text("常规").tag("classic")
                    Text("胶囊").tag("pill")
                    Text("独立卡片").tag(SceneStudio.cardGrid)
                    Text("极简").tag("minimal_inline")
                }
                fold(String(localized: "环境光与泛光")) {
                    ColorRow(title: String(localized: "环境光颜色"), hex: studio.ambientColor, opacity: false) { studio.setAmbientColor($0) }
                    sliderRow(title: String(localized: "环境光强度"),
                              value: Binding(get: { studio.ambientIntensity }, set: { studio.ambientIntensity = $0 }),
                              range: 0...200, step: 5, unit: "%")
                    sliderRow(title: String(localized: "泛光"),
                              value: Binding(get: { studio.glare }, set: { studio.glare = $0 }),
                              range: 0...100, step: 1, unit: "%")
                }
            }
            .disabled(!studio.editable)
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
                        Text("联动重合部件")
                        Text(studio.linkSummary)
                    }
                }
            }
            Section {
                if p.kind != .model {
                    ColorRow(title: String(localized: "颜色"), hex: studio.partColor(p), opacity: false) { studio.setPartColor($0) }
                }
                partBasics(p.kind)
                Picker("锚点", selection: Binding(get: { studio.followsSelected }, set: { studio.followsSelected = $0 })) {
                    Text("候选框").tag(false)
                    Text("选中项").tag(true)
                }
                LabeledContent("对齐") {
                    HStack(spacing: 6) {
                        Button("水平居中") { studio.centerPart(axis: 0) }
                        Button("垂直居中") { studio.centerPart(axis: 1) }
                    }
                    .controlSize(.small)
                }
                partDetails(p.kind)
                if p.kind != .ring { motionGroup(p.kind) }
            }
            Section {
                HStack {
                    Button("复制") { studio.duplicatePart() }.help("复制（⌘D）")
                    Button("删除", role: .destructive) { studio.deletePart() }.help("删除（⌫）")
                }
            }
        }
    }

    /// 每种部件常用的几项
    @ViewBuilder
    private func partBasics(_ kind: ScenePartKind) -> some View {
        switch kind {
        case .light:
            partRow(String(localized: "亮度"), .strength, 0...300, step: 5, unit: "%")
            partRow(String(localized: "Z 轴高度"), .height, 5...500, step: 5, unit: "pt")
        case .model:
            partRow(String(localized: "大小"), .size, 8...128, unit: "pt")
            Picker("层级", selection: Binding(get: { studio.behind }, set: { studio.behind = $0 })) {
                Text("候选框前").tag(false)
                Text("候选框后").tag(true)
            }
            partRow(String(localized: "旋转速度"), .turn, -180...180, unit: "°/s")
        case .ring:
            scaleRows
            partRow(String(localized: "线宽"), .line, 0.25...12, step: 0.25, unit: "pt")
            partRow(String(localized: "旋转角度"), .tilt, -90...90, unit: "°")
            partRow(String(localized: "旋转速度"), .turn, -180...180, unit: "°/s")
        case .halo:
            if studio.fixedSize { partRow(String(localized: "大小"), .diameter, 10...300, step: 2, unit: "pt") } else { scaleRows }
            partRow(String(localized: "不透明度"), .opacity, 0...100, unit: "%")
            Toggle(isOn: Binding(get: { studio.fixedSize }, set: { studio.fixedSize = $0 })) {
                Text("固定尺寸")
                Text("关闭时随候选框缩放。")
            }
        }
    }

    @ViewBuilder
    private func partDetails(_ kind: ScenePartKind) -> some View {
        switch kind {
        case .light:
            fold(String(localized: "光源尺寸")) {
                partRow(String(localized: "光源宽度"), .lightWidth, 0...400, step: 10, unit: "pt")
                partRow(String(localized: "光源高度"), .lightHeight, 0...400, step: 10, unit: "pt")
            }
        case .model:
            fold(String(localized: "旋转")) {
                partRow(String(localized: "Y 轴旋转"), .yaw, -180...180, step: 5, unit: "°")
                partRow(String(localized: "Z 轴旋转"), .roll, -180...180, step: 5, unit: "°")
                partRow(String(localized: "X 轴旋转"), .tilt, -90...90, unit: "°")
            }
        case .ring:
            fold(String(localized: "线条样式")) {
                partRow(String(localized: "前侧不透明度"), .front, 0...100, unit: "%")
                partRow(String(localized: "后侧不透明度"), .back, 0...100, unit: "%")
                partRow(String(localized: "外发光"), .ringGlow, 0...24, step: 0.5, unit: "pt")
                if studio.hasArc {
                    partRow(String(localized: "弧长"), .arc, 10...360, step: 5, unit: "°")
                    Toggle("拖尾", isOn: Binding(get: { studio.trail }, set: { studio.trail = $0 }))
                }
                partRow(String(localized: "分段数"), .ringCount, 1...36, unit: "")
                partRow(String(localized: "起始角度"), .ringStart, -180...360, step: 5, unit: "°")
                partRow(String(localized: "刻度长度（0 为线条）"), .ringTicks, 0...20, step: 0.5, unit: "pt")
            }
        case .halo:
            EmptyView()
        }
    }

    private func motionGroup(_ kind: ScenePartKind) -> some View {
        fold(String(localized: "动画"), studio.motionSummary) {
            if kind != .model {
                Toggle("呼吸", isOn: Binding(get: { studio.pulseEnabled }, set: { studio.pulseEnabled = $0 }))
                if studio.pulseEnabled {
                    partRow(String(localized: "呼吸幅度"), .pulseAmount, 5...100, step: 5, unit: "%")
                    partRow(String(localized: "呼吸周期"), .pulsePeriod, 0.5...20, step: 0.5, unit: "s")
                    partRow(String(localized: "呼吸相位"), .pulsePhase, -180...360, step: 5, unit: "°")
                }
            }
            Toggle("摆动", isOn: Binding(get: { studio.motionEnabled }, set: { studio.motionEnabled = $0 }))
            if studio.motionEnabled {
                let light = kind == .light
                let reach: ClosedRange<Double> = light ? -100...100 : -40...40
                partRow(String(localized: "X 振幅"), .motionX, reach, step: light ? 5 : 1, unit: light ? "%" : "pt")
                partRow(String(localized: "Y 振幅"), .motionY, reach, step: light ? 5 : 1, unit: light ? "%" : "pt")
                partRow(String(localized: "摆动周期"), .motionPeriod, 0.5...20, step: 0.5, unit: "s")
                partRow(String(localized: "X 相位"), .motionPhaseX, -180...360, step: 5, unit: "°")
                partRow(String(localized: "Y 相位"), .motionPhaseY, -180...360, step: 5, unit: "°")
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
            Toggle("启用装饰", isOn: Binding(get: { options.decorationsEnabled }, set: { studio.setShown(.decor, $0) }))
                .disabled(store.skinBusy)
        } footer: {
            Text("关闭后图片和参数都会保留。")
        }
    }

    // MARK: 行

    /// 可折叠的一组细节，标题右边写现状
    func fold<Rows: View>(_ title: String, _ summary: String = "", @ViewBuilder rows: @escaping () -> Rows) -> some View {
        FoldGroup(studio: studio, title: title, summary: summary, rows: rows)
    }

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

/// 属性栏里可折叠的一组细节，默认收起。换选别的元素再回来，展开与否保持不变
private struct FoldGroup<Rows: View>: View {
    let studio: SceneStudio
    let title: String
    let summary: String
    @ViewBuilder let rows: () -> Rows

    var body: some View {
        let open = studio.openGroups.contains(title)
        DisclosureGroup(isExpanded: Binding(get: { open }, set: { studio.setOpen(title, $0) })) {
            rows()
        } label: {
            HStack(spacing: 8) {
                Text(title)
                Spacer(minLength: 8)
                Text(summary).foregroundStyle(.secondary).lineLimit(1)
            }
            .contentShape(Rectangle())
            .onTapGesture { withAnimation(.easeInOut(duration: 0.18)) { studio.setOpen(title, !open) } }
        }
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

private struct OwnColorRow: View {
    let studio: SceneStudio
    let title: String
    let keyPath: SceneStudio.OwnColorKey
    let follow: () -> String

    var body: some View {
        let hex = studio.ownColor(keyPath) ?? follow()
        ColorRow(title: title, hex: hex, opacity: true) { studio.setOwnColor(keyPath, $0, shown: hex) }
    }
}

/// 可以单独选的字体，第一项是不单独选
private struct OwnFont: View {
    @ObservedObject var store: SettingsStore
    let keyPath: WritableKeyPath<AppearanceSettings, String?>
    let follow: LocalizedStringKey

    var body: some View {
        let now = store.appearance[keyPath: keyPath] ?? ""
        Picker("字体", selection: Binding(get: { now }, set: { v in store.updateAppearance { $0[keyPath: keyPath] = v.isEmpty ? nil : v } })) {
            Text(follow).tag("")
            ForEach(store.availableFonts, id: \.self) { Text($0).tag($0) }
            if !now.isEmpty, !store.availableFonts.contains(now) { Text(now).tag(now) }
        }
    }
}

/// 选中元素这一页全部回到默认或跟随
private struct OwnReset: View {
    @ObservedObject var store: SettingsStore
    let target: CanvasTarget
    let sceneOff: Bool

    var body: some View {
        if reset(store.appearance) != store.appearance {
            Section {
                Button("全部重置") { store.updateAppearance { $0 = reset($0) } }
            }
        }
    }

    /// 背景颜色没有默认值可回，保留。使用场景时描边和阴影由场景决定，不动
    private func reset(_ a: AppearanceSettings) -> AppearanceSettings {
        var s = a
        for k in target.ownNumbers { s[keyPath: k] = nil }
        for k in target.ownStrings { s[keyPath: k] = nil }
        let d = AppearanceSettings()
        if target == .panel { s.cornerRadius = d.cornerRadius }
        guard sceneOff else { return s }
        if target == .panel {
            s.glassSheen = nil
            s.borderColorHex = d.borderColorHex; s.borderPerSide = false
            for k in [\AppearanceSettings.borderWidth, \.borderTop, \.borderRight, \.borderBottom, \.borderLeft] { s[keyPath: k] = 0 }
            s.borderSegmented = nil; s.borderRoundCaps = nil
            for k in [\AppearanceSettings.borderCornerTopLeft, \.borderCornerTopRight, \.borderCornerBottomRight, \.borderCornerBottomLeft,
                      \.borderSpanTop, \.borderSpanRight, \.borderSpanBottom, \.borderSpanLeft] { s[keyPath: k] = nil }
            s.shadowMode = d.shadowMode; s.shadowColorHex = d.shadowColorHex; s.shadowRadius = d.shadowRadius; s.shadowSpread = d.shadowSpread
            s.shadowOffsetX = d.shadowOffsetX; s.shadowOffsetY = d.shadowOffsetY
        } else if target == .highlight {
            s.highlightBorderColorHex = nil; s.highlightBorderSegmented = nil; s.highlightBorderRoundCaps = nil
            for k in [\AppearanceSettings.highlightBorderWidth, \.highlightBorderTop, \.highlightBorderRight, \.highlightBorderBottom, \.highlightBorderLeft,
                      \.highlightBorderCornerTopLeft, \.highlightBorderCornerTopRight, \.highlightBorderCornerBottomRight, \.highlightBorderCornerBottomLeft,
                      \.highlightBorderSpanTop, \.highlightBorderSpanRight, \.highlightBorderSpanBottom, \.highlightBorderSpanLeft] { s[keyPath: k] = nil }
            s.highlightShadow = d.highlightShadow; s.highlightShadowColorHex = d.highlightShadowColorHex
            s.highlightShadowRadius = d.highlightShadowRadius; s.highlightShadowSpread = d.highlightShadowSpread
            s.highlightShadowOffsetX = d.highlightShadowOffsetX; s.highlightShadowOffsetY = d.highlightShadowOffsetY
        }
        return s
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
