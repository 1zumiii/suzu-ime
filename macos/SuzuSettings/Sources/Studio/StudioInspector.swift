import AppKit
import SwiftUI

/// 绘境的组件式属性检视器：顶部实体标题 + 双态切换 + 自适应双页签，下面按组件堆叠
struct StudioInspector: View {
    @ObservedObject var store: SettingsStore
    let studio: SceneStudio
    var showLayerPicker = false
    @State private var tab: InspectorTab = .primary
    @State private var lastFoldKey = ""

    private var currentItem: StructureItem? {
        studio.structure.first { $0.target == studio.selected }
    }

    var body: some View {
        let items = studio.structure
        let tabs = studio.inspectorTabs
        let activeTab: InspectorTab = tabs == nil ? .primary : tab
        VStack(spacing: 0) {
            // 顶部实体标题与操作
            HStack(spacing: 8) {
                Image(systemName: currentItem?.symbol ?? "cursorarrow")
                    .font(.system(size: 12.5, weight: .semibold))
                    .foregroundStyle(SyzygyTheme.accent)
                    .frame(width: 26, height: 26)
                    .background(SyzygyTheme.accent.opacity(0.15), in: RoundedRectangle(cornerRadius: 7))
                    .overlay(RoundedRectangle(cornerRadius: 7).strokeBorder(SyzygyTheme.accent.opacity(0.35), lineWidth: 1))

                if showLayerPicker {
                    Picker("当前图层", selection: Binding(get: { studio.selected }, set: { studio.select($0) })) {
                        if currentItem == nil { Text("未选中").tag(studio.selected) }
                        ForEach(items) { item in
                            Label(item.name, systemImage: item.symbol).tag(item.target)
                        }
                    }
                    .labelsHidden()
                    .frame(maxWidth: .infinity, alignment: .leading)
                } else {
                    VStack(alignment: .leading, spacing: 1) {
                        Group {
                            if studio.part != nil, studio.editable {     // 部件的名字点一下就能改
                                NameField(title: "名称", value: studio.partName) { studio.partName = $0 }
                                    .textFieldStyle(.plain)
                                    .help("点按可改名")
                            } else {
                                Text(currentItem?.name ?? String(localized: "未选中")).lineLimit(1)
                            }
                        }
                        .font(.system(size: 13.5, weight: .semibold))
                        Text(studio.inspectorBreadcrumb)
                            .font(.system(size: 10.5))
                            .foregroundStyle(.secondary)
                            .lineLimit(1)
                    }
                    .frame(maxWidth: .infinity, alignment: .leading)
                }

                if let item = currentItem, let shown = item.shown {
                    Button { studio.setShown(item.target, !shown) } label: {
                        Image(systemName: shown ? "eye" : "eye.slash")
                            .font(.system(size: 12))
                            .foregroundStyle(shown ? AnyShapeStyle(.secondary) : AnyShapeStyle(SyzygyTheme.accent))
                            .frame(width: 24, height: 24)
                            .contentShape(Rectangle())
                    }
                    .buttonStyle(.borderless)
                    .help(shown ? "隐藏当前元素" : "显示当前元素")
                    .disabled(item.target.part != nil && !studio.editable)
                }

                InspectorResetButton(store: store, studio: studio)
            }
            .padding(.horizontal, 12)
            .padding(.vertical, 9)

            // 仅双态元素展示状态切换条
            if studio.hasStateSwitch {
                StateRow(studio: studio)
                    .labelsHidden()
                    .controlSize(.small)
                    .padding(.horizontal, 12)
                    .padding(.bottom, 8)
            }

            // 自适应双页签（无空页）
            if let tabs {
                HStack(spacing: 2) {
                    inspectorTabButton(tabs.first, count: tabs.firstCount, selected: activeTab == .primary) { tab = .primary }
                    inspectorTabButton(tabs.second, count: tabs.secondCount, selected: activeTab == .secondary) { tab = .secondary }
                }
                .padding(2)
                .background(StudioLook.field, in: RoundedRectangle(cornerRadius: 7))
                .overlay(RoundedRectangle(cornerRadius: 7).strokeBorder(StudioLook.line, lineWidth: 1))
                .padding(.horizontal, 12)
                .padding(.bottom, 8)
            }

            Divider().opacity(0.6)

            AppearanceForm(store: store, studio: studio, options: AppearanceOptions(store.appearance), selected: studio.selected, tab: activeTab)
                .id("\(studio.selected)|\(activeTab.rawValue)")
        }
        .background(StudioLook.panel)
        .onChange(of: studio.selected, initial: true) { _, _ in
            let fk = studio.foldKey
            if fk != lastFoldKey {
                lastFoldKey = fk
                tab = .primary
            }
        }
    }

    private func inspectorTabButton(_ title: String, count: Int, selected: Bool, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            HStack(spacing: 5) {
                Text(title)
                    .font(.system(size: 12, weight: selected ? .semibold : .regular))
                if count > 0 {
                    Text("\(count)")
                        .font(.system(size: 10).monospacedDigit())
                        .padding(.horizontal, 5)
                        .background(selected ? Color.white.opacity(0.22) : Color.primary.opacity(0.09), in: Capsule())
                }
            }
            .foregroundStyle(selected ? Color.white : Color.secondary)
            .frame(maxWidth: .infinity, minHeight: 24)
            .background(selected ? AnyShapeStyle(SyzygyTheme.accent) : AnyShapeStyle(.clear), in: RoundedRectangle(cornerRadius: 5))
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
    }
}

/// 仅保留顶部重置按钮，“+ 添加效果”已移至表单底部的分组虚线按钮
private struct InspectorResetButton: View {
    @ObservedObject var store: SettingsStore
    let studio: SceneStudio

    var body: some View {
        let fresh = InspectorActions.reset(store.appearance, studio.selected, sceneOff: !studio.sceneActive)
        Button {
            store.updateAppearance { $0 = fresh }
            studio.keptEffects = []
        } label: {
            Label("重置当前元素", systemImage: "arrow.counterclockwise")
                .labelStyle(.iconOnly)
                .frame(width: 24, height: 24)
                .contentShape(Rectangle())
        }
        .buttonStyle(.borderless)
        .disabled(fresh == store.appearance)
        .help("重置当前元素")
    }
}

struct AppearanceForm: View {
    @ObservedObject var store: SettingsStore
    let studio: SceneStudio
    let options: AppearanceOptions
    let selected: CanvasTarget
    var tab: InspectorTab = .primary
    @State var selectedPiece: FramePiece?
    @State var task: SceneTask?

    /// 个性装饰关闭时只锁住各项设置，仍可查看
    var locked: Bool { !options.decorationsEnabled }
    var sceneOff: Bool { !studio.sceneActive }

    var body: some View {
        InspectorForm {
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
            case .nothing: EmptyView()
            case .overall: overall
            case .panel: panel
            case .base: border
            case .item: item
            case .card: plate(.item)
            case .highlight: highlight
            case .text, .highlightText, .label, .comment, .marker, .pager: textNode
            case .pages: pages
            case .pagerPlate: plate(.pager)
            case .scene: scene
            case .part: part.disabled(!studio.editable)
            case .decor: decorSwitch
            case .background:
                decorSwitch
                if studio.sceneActive { note("启用场景后，背景由场景绘制，背景图片将隐藏。") }
                backgroundSection
            case .widget: decorSwitch; widgetSection
            case .frame: borderKindRow; decorSwitch; frameSection
            }
        }
    }

    /// 可以不设的一项：没设时显示跟随的值，一拖就成了单独的值
    private func ownRow(_ title: String, _ kp: WritableKeyPath<AppearanceSettings, Double?>, _ range: ClosedRange<Double>, step: Double = 1,
                        unit: String = "pt", follow: @escaping (AppearanceSettings) -> Double) -> some View {
        sliderRow(title: title,
                  value: Binding(get: { store.appearance[keyPath: kp] ?? follow(store.appearance) },
                                 set: { v in store.updateAppearance { $0[keyPath: kp] = v } }),
                  range: range, step: step, unit: unit)
    }

    func ownColor(_ title: String, _ kp: SceneStudio.OwnColorKey, follow: @escaping () -> String) -> some View {
        OwnColorRow(studio: studio, title: title, keyPath: kp, follow: follow)
    }

    func note(_ text: LocalizedStringKey) -> some View {
        Text(text).font(.callout).foregroundStyle(.secondary)
    }

    // MARK: 候选窗

    @ViewBuilder
    private var overall: some View {
        Section {
            valueRow(String(localized: "候选字号"), \.fontSize, range: 12...24, step: 0.5)
            valueRow(String(localized: "圆角半径"), \.cornerRadius, range: 0...AppearanceSettings.mostCorner)
            // 场景指定了版式时以场景的为准
            if sceneOff || studio.layoutTemplate.isEmpty {
                Picker("布局", selection: Binding(
                    get: { store.appearance.renderTemplate ?? CandidateTemplate.classic.rawValue },
                    set: { v in store.updateAppearance { $0.renderTemplate = v == CandidateTemplate.classic.rawValue ? nil : v } }
                )) {
                    Text("常规").tag(CandidateTemplate.classic.rawValue)
                    Text("胶囊").tag(CandidateTemplate.pill.rawValue)
                    Text("独立卡片").tag(CandidateTemplate.cardGrid.rawValue)
                    Text("极简").tag(CandidateTemplate.minimalInline.rawValue)
                }
            }
        }
        presets
    }

    private var presets: some View {
        Section {
            Grid(horizontalSpacing: 8, verticalSpacing: 8) {
                GridRow { preset("Suzu 默认", .suzuDefault); preset("微信键盘", .wechatDefault) }
                GridRow { preset("浅色极简", .lightMinimal); preset("深色极简", .darkMinimal) }
            }
        } header: {
            Text("配色预设")
        } footer: {
            Text(studio.ownsColors ? "将更改配色、圆角和间距，并移除场景效果。" : "将更改配色、圆角和间距。")
        }
        .disabled(!studio.canChange)
    }

    private func preset(_ title: LocalizedStringKey, _ look: AppearanceSettings) -> some View {
        Button { studio.applyPreset(look) } label: { Text(title).frame(maxWidth: .infinity) }
    }

    /// 折叠着的几项里有单独设过的，在标题右边写明
    func changed(_ keys: [KeyPath<AppearanceSettings, Double?>]) -> String {
        keys.contains { store.appearance[keyPath: $0] != nil } ? String(localized: "已修改") : ""
    }

    typealias PaddingSide = (cell: StrokeModel.Cell, title: String, key: WritableKeyPath<AppearanceSettings, Double?>,
                                     follow: (AppearanceSettings) -> Double)

    /// 独立内边距：图标选边，单独设过的边带小圆点
    func paddingSides(_ sides: [PaddingSide]) -> some View {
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

    @ViewBuilder
    private var panel: some View {
        if tab == .primary {
            StudioCard(studio: studio, title: String(localized: "形状与显示"), icon: .layout) {
                if studio.sceneActive {
                    Toggle("显示背景", isOn: Binding(get: { studio.hasBoard(.panel) }, set: { studio.setBoard(.panel, $0) })).disabled(!studio.editable)
                    Toggle("显示拼音串背景", isOn: Binding(get: { studio.hasBoard(.header) }, set: { studio.setBoard(.header, $0) })).disabled(!studio.editable)
                } else {     // 有场景时归在“材质”里
                    colorRow(String(localized: "背景颜色"), hex: \.panelBackgroundHex)
                }
                valueRow(String(localized: "圆角半径"), \.cornerRadius, range: 0...AppearanceSettings.mostCorner)
                VectorRow(title: String(localized: "内边距"), axes: [
                    VectorAxis(label: "横", tone: .x, value: { Binding(get: { store.appearance.panelPaddingX }, set: { v in store.updateAppearance { $0.panelPaddingX = v } }) }, range: 0...24, step: 1, unit: "pt"),
                    VectorAxis(label: "纵", tone: .y, value: { Binding(get: { store.appearance.panelPaddingY }, set: { v in store.updateAppearance { $0.panelPaddingY = v } }) }, range: 0...20, step: 1, unit: "pt"),
                ])
                advanced(store.appearance.ownCorners(.panel).contains { $0 >= 0 } ? String(localized: "已修改")
                         : changed([\.panelPaddingLeft, \.panelPaddingTop, \.panelPaddingRight, \.panelPaddingBottom, \.panelMinWidth, \.panelMaxWidth])) {
                    Text("单独圆角").font(.caption).foregroundStyle(.secondary)
                    corners(.panel) { $0.cornerRadius }
                    Text("单独内边距").font(.caption).foregroundStyle(.secondary)
                    paddingSides([(.top, String(localized: "上内边距"), \.panelPaddingTop, { $0.panelPaddingY }),
                                  (.right, String(localized: "右内边距"), \.panelPaddingRight, { $0.panelPaddingX }),
                                  (.bottom, String(localized: "下内边距"), \.panelPaddingBottom, { $0.panelPaddingY }),
                                  (.left, String(localized: "左内边距"), \.panelPaddingLeft, { $0.panelPaddingX })])
                    ownRow(String(localized: "最小宽度"), \.panelMinWidth, AppearanceSettings.panelMinWidthRange, step: 10) { _ in 60 }
                    ownRow(String(localized: "最大宽度"), \.panelMaxWidth, AppearanceSettings.panelMaxWidthRange, step: 10) { _ in AppearanceSettings.panelMaxWidthRange.upperBound }
                }
            }
            material
        } else {
            plainEffects(.panel)
            materialEffects
            emptyEffectHint(studio.sceneActive ? studio.boxEffects.filter { $0 != "gradient" && $0 != "outline" }.isEmpty : !SceneStudio.plainEffects(.panel).contains { studio.hasPlainEffect(.panel, $0) })
            AddEffectButton(studio: studio, title: "添加背景效果", tab: .secondary)
        }
    }

    /// 四角各自的圆角：图标选角，单独设过的带小圆点
    private func corners(_ owner: StrokeOwner, follow: @escaping (AppearanceSettings) -> Double) -> some View {
        let cells: [StrokeModel.Cell] = [.topLeft, .topRight, .bottomRight, .bottomLeft]
        func value(_ i: Int) -> Double { let v = store.appearance.ownCorners(owner)[i]; return v >= 0 ? v : follow(store.appearance) }
        return Group {
            SideSliders(sides: {
                let own = store.appearance.ownCorners(owner)
                return cells.map { c in
                    SideSliders.Side(cell: c, title: String(localized: "\(c.title)圆角"), on: own[c.corner!] >= 0, value: "\(NumericField.format(value(c.corner!), step: 1)) pt")
                }
            }) { side in
                let i = side.cell.corner!
                return AnyView(sliderRow(title: side.title, value: Binding(get: { value(i) }, set: { studio.setCorner(owner, i, $0) }), range: 0...AppearanceSettings.mostCorner, step: 1, unit: "pt"))
            }
            if store.appearance.ownCorners(owner).contains(where: { $0 >= 0 }) {
                Button("恢复统一圆角") { for i in 0..<4 { studio.setCorner(owner, i, nil) } }.controlSize(.small)
            }
        }
    }

    /// 每个候选都有底板
    private var cards: Bool {
        let own = studio.layoutTemplate
        return (own.isEmpty ? store.appearance.renderTemplate : own) == SceneStudio.cardGrid
    }

    @ViewBuilder
    private var highlight: some View {
        if tab == .primary {
            StudioCard(studio: studio, title: String(localized: "形状与显示"), icon: .layout) {
                Toggle("显示底板", isOn: Binding(get: { studio.highlightShown }, set: { studio.highlightShown = $0 })).disabled(studio.sceneActive && !studio.editable)
                if studio.highlightShown {
                    if !studio.hasMaterial { colorRow(String(localized: "背景颜色"), hex: \.highlightBackgroundHex) }
                    ownRow(String(localized: "高度"), \.highlightHeight, AppearanceSettings.highlightHeightRange) { max($0.itemHeight, studio.sceneActive ? studio.value(.itemHeight) : 0) }
                    ownRow(String(localized: "圆角半径"), \.highlightCornerRadius, 0...AppearanceSettings.mostCorner) { $0.cornerRadius }
                    if cards { note("所有候选卡片使用相同的圆角。") }
                    advanced(store.appearance.ownCorners(.highlight).contains { $0 >= 0 } ? String(localized: "已修改") : "") {
                        Text("单独圆角").font(.caption).foregroundStyle(.secondary)
                        corners(.highlight) { $0.highlightCornerRadius ?? $0.cornerRadius }
                    }
                }
            }
            if studio.highlightShown {
                material
            }
        } else if studio.highlightShown {
            plainEffects(.highlight)
            materialEffects
            emptyEffectHint(studio.sceneActive ? studio.boxEffects.filter { $0 != "gradient" }.isEmpty : !SceneStudio.plainEffects(.highlight).contains { studio.hasPlainEffect(.highlight, $0) })
            AddEffectButton(studio: studio, title: "添加选中底板效果", tab: .secondary)
        }
    }

    @ViewBuilder
    func emptyEffectHint(_ empty: Bool, text: LocalizedStringKey = "还没有添加效果。") -> some View {
        if empty {
            Section {
                Text(text)
                    .font(.callout)
                    .foregroundStyle(.secondary)
                    .frame(maxWidth: .infinity, alignment: .leading)
            }
        }
    }

    // MARK: 个性装饰

    var decorSwitch: some View {
        Section {
            Toggle("启用装饰", isOn: Binding(get: { options.decorationsEnabled }, set: { studio.setShown(.decor, $0) }))
                .disabled(store.skinBusy)
        } footer: {
            Text("仅控制图片的显示状态。配色、场景、图片及其参数均会保留。")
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
        unit: String
    ) -> some View {
        AppearanceSlider(title: title, binding: value, range: range, step: step, unit: unit)
    }

    func colorRow(_ title: String, hex keyPath: WritableKeyPath<AppearanceSettings, String>) -> some View {
        colorRows(title, studio.color(keyPath)) { studio.setColor(keyPath, $0) }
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

/// 能往两边拉的滑杆从 0 开始填色，看得出往哪边偏了
private struct CenteredSlider: View {
    @Binding var value: Double
    let range: ClosedRange<Double>

    var body: some View {
        if #available(macOS 26, *), range.lowerBound < 0, range.upperBound > 0 {
            Slider(value: $value, in: range, neutralValue: 0) { EmptyView() } currentValueLabel: { EmptyView() } minimumValueLabel: { EmptyView() } maximumValueLabel: { EmptyView() } ticks: {}
        } else {
            Slider(value: $value, in: range)
        }
    }
}

/// 标题、滑块、数字框排成一行
struct AppearanceSlider: View {
    let title: String
    let binding: () -> Binding<Double>
    let range: ClosedRange<Double>
    let step: Double
    let unit: String
    /// 场景文件里的值可能超出滑块原本的范围：先容得下它，拖回来之后也不缩，免得滑块在手里跳
    @State private var reach: ClosedRange<Double>?
    @Environment(\.keepEffect) private var keepEffect

    var body: some View {
        let source = binding(), v = source.wrappedValue
        let value = Binding(get: { source.wrappedValue }, set: { keepEffect.run(); source.wrappedValue = $0 })
        let known = reach ?? range
        let full = min(known.lowerBound, v)...max(known.upperBound, v)
        let slider = CenteredSlider(value: Binding(get: { v }, set: { raw in
            // 不逐个绘制刻度，写回时按步长对齐
            let snapped = (range.lowerBound + ((raw - range.lowerBound) / step).rounded() * step).clamped(to: full)
            if snapped != value.wrappedValue { value.wrappedValue = snapped }
        }), range: full)
        .labelsHidden()
        .controlSize(.mini)
        .accessibilityLabel(title)
        .accessibilityAdjustableAction { direction in
            value.wrappedValue = (value.wrappedValue + (direction == .increment ? step : -step)).clamped(to: full)
        }
        HStack(spacing: 8) {
            Text(title).studioLabel()
            slider.frame(minWidth: 48)
            NumericField(title: title, value: v, range: full, step: step, unit: unit) { value.wrappedValue = $0 }
        }
        .onChange(of: v, initial: true) { old, new in
            let next = min(known.lowerBound, old, new)...max(known.upperBound, old, new)
            if next != known { reach = next }
        }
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

struct ColorRow: View {
    let title: String
    let hex: String
    let opacity: Bool
    let set: (String) -> Void

    var body: some View {
        HStack(spacing: 8) {
            Text(title).studioLabel()
            HStack(spacing: 6) {
                Text(hex.uppercased())
                    .font(.system(size: 11, design: .monospaced))
                    .foregroundStyle(.secondary)
                    .lineLimit(1)
                Spacer(minLength: 0)
                HexColorPicker(title: title, hex: hex, opacity: opacity, set: set)
            }
            .padding(.leading, 8)
            .padding(.trailing, 5)
            .frame(height: StudioLook.row)
            .studioField()
        }
    }
}

/// 名称输入框：回车或离开时生效
struct NameField: View {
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
