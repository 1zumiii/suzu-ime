import AppKit
import SwiftUI

// MARK: - 外观设置（实时热生效）

enum PreviewBackdrop: String, CaseIterable, Identifiable {
    case system = "跟随系统"
    case light = "浅色"
    case dark = "深色"
    var id: String { rawValue }

    var title: String {
        switch self {
        case .system: return String(localized: "跟随系统")
        case .light: return String(localized: "浅色")
        case .dark: return String(localized: "深色")
        }
    }
}

/// 外观页分两页：基础样式（配色、字体、尺寸）和个性装饰（背景图片、小挂件）
enum AppearancePage: String, CaseIterable, Identifiable {
    case basic, decoration
    var id: String { rawValue }
    var title: String {
        switch self {
        case .basic: return String(localized: "基础样式")
        case .decoration: return String(localized: "个性装饰")
        }
    }
}

struct AppearanceView: View {
    @ObservedObject var store: SettingsStore
    @State private var backdrop: PreviewBackdrop = .system
    @State private var page: AppearancePage = .basic

    var body: some View {
        VStack(spacing: 0) {
            VStack(alignment: .leading, spacing: 10) {
                CandidatePreviewBar(appearance: store.appearance, backdrop: $backdrop,
                                    backgroundImage: store.skinBackground, widget: store.skinWidget, frame: store.skinFrame,
                                    moveWidget: { a, x, y in store.updateAppearance { $0.widgetAnchor = a; $0.widgetX = x; $0.widgetY = y } })
                pageTabs
                if page == .basic {
                HStack(spacing: 8) {
                    Text("配色预设").foregroundStyle(.secondary)
                    Button("Suzu 默认") { store.applyPreset(.suzuDefault) }
                    Button("微信键盘") { store.applyPreset(.wechatDefault) }
                    Button("浅色极简") { store.applyPreset(.lightMinimal) }
                    Button("深色极简") { store.applyPreset(.darkMinimal) }
                    Spacer(minLength: 0)
                }
                }
            }
            .padding(.horizontal, 24)
            .padding(.vertical, 12)
            Divider()
            // 两页使用各自的滚动区。由窗口分配剩余空间，不按长表单的内容高度反复测量。
            Color.clear.overlay {
                ForEach(AppearancePage.allCases) { item in
                    let active = page == item
                    AppearanceForm(store: store, page: item, options: AppearanceOptions(store.appearance),
                                   locked: item == .decoration && !store.appearance.decorationsEnabled)
                        .opacity(active ? 1 : 0)
                        .allowsHitTesting(active)
                        .accessibilityHidden(!active)
                }
            }
        }
        .disabled(store.themeBusy)
    }

    /// 预览下方的页面切换：选中的一页用胶囊底色标出
    private var pageTabs: some View {
        HStack(spacing: 6) {
            ForEach(AppearancePage.allCases) { item in
                let selected = item == page
                Button {
                    page = item
                } label: {
                    Text(item.title)
                        .font(.body.weight(selected ? .semibold : .regular))
                        .foregroundStyle(selected ? Color.primary : Color.secondary)
                        .padding(.horizontal, 14)
                        .padding(.vertical, 6)
                        .background(Capsule().fill(selected ? Color.primary.opacity(0.1) : Color.clear))
                        .animation(.easeOut(duration: 0.15), value: selected)
                        .contentShape(Capsule())
                }
                .buttonStyle(.plain)
                .accessibilityAddTraits(selected ? .isSelected : [])
            }
            Spacer(minLength: 0)
            Toggle("启用个性装饰", isOn: Binding(
                get: { store.appearance.decorationsEnabled },
                set: { store.setDecorationsEnabled($0) }
            ))
            .toggleStyle(.switch)
            .controlSize(.mini)
            .disabled(store.skinBusy)
            .help("开启和关闭时各用一套基础样式。关闭后隐藏背景图片、挂件和边缘装饰，换回开启前的基础样式，已设置的图片和参数仍然保留。")
        }
    }
}

/// 只把影响表单结构和选项的值传给表单。连续变化的数值、颜色由行视图读取。
struct AppearanceOptions: Equatable {
    let fontFamily: String
    let backgroundImage: String
    let backgroundSource: String
    let backgroundFit: String
    let widgetSource: String
    let widgetImage: String
    let boldHighlight: Bool
    let borderPerSide: Bool
    let showPagination: Bool
    let backgroundRestorePixels: Bool
    let backgroundPixelated: Bool
    let backgroundRepeat: Bool
    let backgroundScroll: Bool
    let widgetPixelated: Bool
    let widgetFlipped: Bool
    let widgetRemoveBackground: Bool
    let widgetRestorePixels: Bool
    let backgroundAlign: Double
    let widgetAnchor: Double
    let frameMode: String
    let frameImage: String
    let frameSource: String
    let framePieces: [String: String]
    let partOptions: [String: FramePart]
    let framePixelated: Bool
    let frameRemoveBackground: Bool
    let frameRestorePixels: Bool
    let frameEdge: String
    let shadowMode: String
    let highlightShadow: Bool

    init(_ a: AppearanceSettings) {
        fontFamily = a.fontFamily
        backgroundImage = a.backgroundImage
        backgroundSource = a.backgroundSource
        backgroundFit = a.backgroundFit
        widgetSource = a.widgetSource
        widgetImage = a.widgetImage
        boldHighlight = a.boldHighlight
        borderPerSide = a.borderPerSide
        showPagination = a.showPagination
        backgroundRestorePixels = a.backgroundRestorePixels
        backgroundPixelated = a.backgroundPixelated
        backgroundRepeat = a.backgroundRepeat
        backgroundScroll = a.backgroundScroll
        widgetPixelated = a.widgetPixelated
        widgetFlipped = a.widgetFlipped
        widgetRemoveBackground = a.widgetRemoveBackground
        widgetRestorePixels = a.widgetRestorePixels
        backgroundAlign = a.backgroundAlign
        widgetAnchor = a.widgetAnchor
        frameMode = a.frameMode
        frameImage = a.frameImage
        frameSource = a.frameSource
        framePieces = a.framePieces
        // 连续变化的偏移和缩放只由滑块、预览订阅。
        partOptions = a.frameParts.mapValues {
            FramePart(edge: $0.edge, pixelated: $0.pixelated, removeBackground: $0.removeBackground,
                      restorePixels: $0.restorePixels)
        }
        framePixelated = a.framePixelated
        frameRemoveBackground = a.frameRemoveBackground
        frameRestorePixels = a.frameRestorePixels
        frameEdge = a.frameEdge
        shadowMode = a.shadowMode
        highlightShadow = a.highlightShadow
    }
}

struct AppearanceForm: View {
    @ObservedObject var store: SettingsStore
    let page: AppearancePage
    let options: AppearanceOptions
    /// 个性装饰关闭时只锁住各项设置，表单仍可滚动查看
    var locked = false
    @State var selectedPiece: FramePiece?

    var body: some View {
        SettingsForm {
            if page == .decoration {
                skinSections
                frameSection
            } else {
                FoldSection("字体与字号", id: "appearance.font",
                            summary: options.fontFamily.isEmpty ? String(localized: "系统默认") : options.fontFamily,
                            expanded: true) {
                    Picker("字体", selection: Binding(
                        get: { options.fontFamily },
                        set: { val in store.updateAppearance { $0.fontFamily = val } }
                    )) {
                        Text("系统默认").tag("")
                        ForEach(store.availableFonts, id: \.self) { fontName in
                            Text(fontName).tag(fontName)
                        }
                        if !options.fontFamily.isEmpty,
                           !store.availableFonts.contains(options.fontFamily) {
                            Text(options.fontFamily).tag(options.fontFamily)
                        }
                    }

                    sliderRow(
                        title: String(localized: "候选字号"),
                        value: Binding(
                            get: { store.appearance.fontSize },
                            set: { v in store.updateAppearance { $0.fontSize = v } }
                        ),
                        range: 12...24,
                        step: 0.5,
                        unit: "pt"
                    )

                    sliderRow(
                        title: String(localized: "序号与标志字号"),
                        value: Binding(
                            get: { store.appearance.labelFontSize },
                            set: { v in store.updateAppearance { $0.labelFontSize = v } }
                        ),
                        range: 9...18,
                        step: 0.5,
                        unit: "pt"
                    )

                    sliderRow(
                        title: String(localized: "候选文字粗细"),
                        value: Binding(
                            get: { store.appearance.fontWeight },
                            set: { v in store.updateAppearance { $0.fontWeight = v } }
                        ),
                        range: 100...900,
                        step: 50,
                        unit: ""
                    )

                    // 显示实际用的字重（跟随时按“加粗”展开），一拖就成了单独的值；旧开关同步为“是否 ≥ 600”
                    sliderRow(
                        title: String(localized: "高亮候选词粗细"),
                        value: Binding(
                            get: { store.appearance.highlightWeight },
                            set: { v in store.updateAppearance { $0.highlightFontWeight = v; $0.boldHighlight = v >= 600 } }
                        ),
                        range: 100...900,
                        step: 50,
                        unit: ""
                    )

                    sliderRow(
                        title: String(localized: "序号与标志粗细"),
                        value: Binding(
                            get: { store.appearance.labelWeight },
                            set: { v in store.updateAppearance { $0.labelFontWeight = v } }
                        ),
                        range: 100...900,
                        step: 50,
                        unit: ""
                    )
                }

                FoldSection("颜色", id: "appearance.colors") {
                    colorRow(String(localized: "候选框背景"), hex: \.panelBackgroundHex)
                    colorRow(String(localized: "高亮背景"), hex: \.highlightBackgroundHex)
                    colorRow(String(localized: "候选文字"), hex: \.textColorHex)
                    colorRow(String(localized: "高亮文字"), hex: \.highlightTextColorHex)
                    colorRow(String(localized: "序号颜色"), hex: \.labelColorHex)
                    colorRow(String(localized: "注释与 ◇ 标志"), hex: \.commentColorHex)
                }

                borderSection
                shadowSection

                FoldSection("尺寸与间距", id: "appearance.layout") {
                    sliderRow(
                        title: String(localized: "圆角半径"),
                        value: Binding(
                            get: { store.appearance.cornerRadius },
                            set: { v in store.updateAppearance { $0.cornerRadius = v } }
                        ),
                        range: 0...14,
                        step: 1,
                        unit: "pt"
                    )
                    sliderRow(
                        title: String(localized: "候选行高"),
                        value: Binding(
                            get: { store.appearance.itemHeight },
                            set: { v in store.updateAppearance { $0.itemHeight = v } }
                        ),
                        range: 18...38,
                        step: 1,
                        unit: "pt"
                    )
                    sliderRow(
                        title: String(localized: "候选左右留白"),
                        value: Binding(
                            get: { store.appearance.itemPaddingX },
                            set: { v in store.updateAppearance { $0.itemPaddingX = v } }
                        ),
                        range: 4...24,
                        step: 1,
                        unit: "pt"
                    )
                    sliderRow(
                        title: String(localized: "候选间距"),
                        value: Binding(
                            get: { store.appearance.itemSpacing },
                            set: { v in store.updateAppearance { $0.itemSpacing = v } }
                        ),
                        range: 0...12,
                        step: 1,
                        unit: "pt"
                    )
                    sliderRow(
                        title: String(localized: "候选框左右留白"),
                        value: Binding(
                            get: { store.appearance.panelPaddingX },
                            set: { v in store.updateAppearance { $0.panelPaddingX = v } }
                        ),
                        range: 0...24,
                        step: 1,
                        unit: "pt"
                    )
                    sliderRow(
                        title: String(localized: "候选框上下留白"),
                        value: Binding(
                            get: { store.appearance.panelPaddingY },
                            set: { v in store.updateAppearance { $0.panelPaddingY = v } }
                        ),
                        range: 0...20,
                        step: 1,
                        unit: "pt"
                    )
                    Toggle("显示右侧翻页箭头", isOn: Binding(
                        get: { options.showPagination },
                        set: { v in store.updateAppearance { $0.showPagination = v } }
                    ))
                }

                badgeSection
            }
        }
    }

    /// 边框：统一粗细，或打开“四边分别设置”后逐边调
    @ViewBuilder
    private var borderSection: some View {
        FoldSection("候选框描边", id: "appearance.border") {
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
        sliderRow(title: title,
                  value: Binding(get: { store.appearance[keyPath: kp] },
                                 set: { v in store.updateAppearance { $0[keyPath: kp] = v } }),
                  range: AppearanceSettings.borderRange, step: 0.5, unit: "pt")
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
        AppearanceColor(store: store, title: title, keyPath: keyPath)
    }
}

private struct AppearanceSlider: View {
    let title: String
    let binding: () -> Binding<Double>
    let range: ClosedRange<Double>
    let step: Double
    let unit: String
    let compact: Bool

    var body: some View {
        let value = binding()
        let controls = HStack(spacing: compact ? 6 : 10) {
            // 大范围滑块不逐个绘制刻度，写回时仍按原步长对齐。
            Group {
                if (range.upperBound - range.lowerBound) / step > 40 {
                    Slider(value: Binding(get: { value.wrappedValue }, set: { raw in
                        let snapped = range.lowerBound + ((raw - range.lowerBound) / step).rounded() * step
                        if snapped != value.wrappedValue { value.wrappedValue = snapped.clamped(to: range) }
                    }), in: range)
                    .accessibilityAdjustableAction { direction in
                        let delta = direction == .increment ? step : -step
                        value.wrappedValue = (value.wrappedValue + delta).clamped(to: range)
                    }
                } else {
                    Slider(value: value, in: range, step: step)
                }
            }
            .frame(minWidth: compact ? 70 : 160, maxWidth: compact ? .infinity : 160)
            .accessibilityLabel(title)
            NumericField(title: title, value: value.wrappedValue, range: range, step: step) {
                value.wrappedValue = $0
            }
            Text(unit)
                .foregroundStyle(.secondary)
                .frame(minWidth: 16, alignment: .leading)
        }
        if compact {
            HStack(spacing: 10) {
                Text(title).frame(width: 60, alignment: .leading)
                controls
            }
        } else {
            LabeledContent(title) { controls }
        }
    }
}

private struct AppearanceColor: View {
    let store: SettingsStore
    let title: String
    let keyPath: WritableKeyPath<AppearanceSettings, String>

    var body: some View {
        let hex = store.appearance[keyPath: keyPath]
        return LabeledContent(title) {
            HStack(spacing: 8) {
                Text(hex.uppercased())
                    .font(.caption.monospaced())
                    .foregroundStyle(.secondary)
                ColorPicker(title, selection: Binding(
                    get: {
                        Color(nsColor: AppearanceSettings.nsColor(hex: hex, fallback: .white))
                    },
                    set: { newColor in
                        let newHex = AppearanceSettings.hexString(from: NSColor(newColor))
                        store.updateAppearance { $0[keyPath: keyPath] = newHex }
                    }
                ), supportsOpacity: true)
                .labelsHidden()
            }
        }
    }
}

struct CandidatePreviewBar: View {
    @Environment(\.colorScheme) private var colorScheme
    let appearance: AppearanceSettings
    @Binding var backdrop: PreviewBackdrop
    var backgroundImage: CGImage?
    var widget: SkinAnimation?
    var frame: SkinFrame.Pieces = [:]
    var moveWidget: ((Double, Double, Double) -> Void)? = nil

    private var isDarkCanvas: Bool {
        switch backdrop {
        case .system: return colorScheme == .dark
        case .light: return false
        case .dark: return true
        }
    }

    private var canvasBackground: Color {
        switch backdrop {
        case .system:
            return Color(nsColor: .underPageBackgroundColor)
        case .light:
            return Color(white: 0.94)
        case .dark:
            return Color(white: 0.14)
        }
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            HStack {
                Text("实时预览")
                    .font(.caption.weight(.medium))
                    .foregroundStyle(.secondary)
                Spacer()
                Picker("预览背景", selection: $backdrop) {
                    ForEach(PreviewBackdrop.allCases) { mode in
                        Text(mode.title).tag(mode)
                    }
                }
                .labelsHidden()
                .pickerStyle(.segmented)
                .frame(width: 190)
                .controlSize(.small)
            }

            let space = decorationSpace
            ViewThatFits(in: .horizontal) {
                previewPanel(candidateCount: 5)
                previewPanel(candidateCount: 4)
                previewPanel(candidateCount: 3)
                previewPanel(candidateCount: 2)
                previewPanel(candidateCount: 1)
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 16)
            .padding(.top, max(widgetReserve, space.top))
            .padding(.bottom, space.bottom)
            .frame(maxWidth: .infinity)
            .background(canvasBackground, in: RoundedRectangle(cornerRadius: 10))
            .overlay(
                RoundedRectangle(cornerRadius: 10)
                    .strokeBorder(Color(nsColor: .separatorColor).opacity(0.6), lineWidth: 0.5)
            )
        }
    }

    /// 系统默认阴影在预览里模仿窗口阴影
    private var systemShadow: Color {
        PanelShadowMode(rawValue: appearance.shadowMode) == .system ? .black.opacity(isDarkCanvas ? 0.35 : 0.12) : .clear
    }

    @ViewBuilder
    private var customShadow: some View {
        if PanelShadowMode(rawValue: appearance.shadowMode) == .custom {
            ShadowShape(color: color(appearance.shadowColorHex, fallback: .black.opacity(0.35)),
                        cornerRadius: appearance.cornerRadius, spread: appearance.shadowSpread,
                        blur: appearance.shadowRadius, x: appearance.shadowOffsetX, y: appearance.shadowOffsetY)
        }
    }

    // 只给预览画布留白，不让装饰改变候选数或背景尺寸。
    private var decorationSpace: (top: CGFloat, bottom: CGFloat) {
        guard !frame.isEmpty else { return (0, 0) }
        let box = CGRect(x: 0, y: 0, width: 100, height: appearance.itemHeight + 2 * appearance.panelPaddingY)
        let area = SkinFrame.Style(appearance).canvas(frame, box: box)
        return (min(80, max(0, area.maxY - box.maxY - 12)), min(80, max(0, -area.minY - 12)))
    }

    /// 给挂件预留的高度只随挂件大小变，不随拖动变，候选框在预览里的位置保持不动
    private var widgetReserve: CGFloat {
        guard let widget else { return 0 }
        return SkinImages.widgetSize(widget, height: appearance.widgetSize).height
    }

    private func previewPanel(candidateCount: Int) -> some View {
        PreviewCandidates(appearance: appearance, candidateCount: candidateCount)
            .equatable()
            .padding(.horizontal, appearance.panelPaddingX)
            .padding(.vertical, appearance.panelPaddingY)
            .background {
                // 底色用直角矩形、整体只裁一次圆角：分别裁圆角时两层的半透明边缘叠在一起，角上会透出一圈底色
                Rectangle()
                    .fill(color(appearance.panelBackgroundHex, fallback: .white))
                    .overlay { previewBackgroundImage }
                    .overlay { PreviewBorder(appearance: appearance) }
                    .clipShape(RoundedRectangle(cornerRadius: appearance.cornerRadius, style: .continuous))
                    .shadow(color: systemShadow, radius: 8, y: 3)
            }
            .background { customShadow }
            .overlay {
                if !frame.isEmpty {
                    GeometryReader { proxy in
                        let style = SkinFrame.Style(appearance)
                        let box = CGRect(origin: .zero, size: proxy.size)
                        let canvas = style.canvas(frame, box: box).integral
                        PreviewFrame(pieces: frame, style: style,
                                     panelRect: box.offsetBy(dx: -canvas.minX, dy: -canvas.minY))
                            .frame(width: canvas.width, height: canvas.height)
                            .offset(x: canvas.minX, y: box.height - canvas.maxY)
                    }
                    .allowsHitTesting(false)
                }
            }
            .fixedSize()
            .modifier(PreviewWidget(appearance: appearance, widget: widget, move: moveWidget))
            .accessibilityElement(children: .ignore)
            .accessibilityLabel("候选栏预览")
    }

    @ViewBuilder
    private var previewBackgroundImage: some View {
        if let backgroundImage {
            PreviewBackground(image: backgroundImage, style: SkinBackground.Style(appearance))
        }
    }

    private func color(_ hex: String, fallback: Color) -> Color {
        Color(nsColor: AppearanceSettings.nsColor(hex: hex, fallback: NSColor(fallback)))
    }
}

/// 背景、边框或挂件变化时，复用各个可用宽度下的候选文字布局。
private struct PreviewCandidates: View, Equatable {
    let appearance: AppearanceSettings
    let candidateCount: Int

    nonisolated static func == (lhs: Self, rhs: Self) -> Bool {
        let a = lhs.appearance, b = rhs.appearance
        return lhs.candidateCount == rhs.candidateCount
            && a.fontFamily == b.fontFamily
            && a.fontSize == b.fontSize
            && a.labelFontSize == b.labelFontSize
            && a.boldHighlight == b.boldHighlight
            && a.fontWeight == b.fontWeight
            && a.highlightFontWeight == b.highlightFontWeight
            && a.labelFontWeight == b.labelFontWeight
            && a.highlightBackgroundHex == b.highlightBackgroundHex
            && a.textColorHex == b.textColorHex
            && a.highlightTextColorHex == b.highlightTextColorHex
            && a.labelColorHex == b.labelColorHex
            && a.commentColorHex == b.commentColorHex
            && a.cornerRadius == b.cornerRadius
            && a.itemHeight == b.itemHeight
            && a.itemPaddingX == b.itemPaddingX
            && a.itemSpacing == b.itemSpacing
            && a.showPagination == b.showPagination
            && a.badgeOffsetX == b.badgeOffsetX && a.badgeOffsetY == b.badgeOffsetY && a.badgeScale == b.badgeScale
            && a.highlightShadowSpread == b.highlightShadowSpread
            && a.highlightShadow == b.highlightShadow && a.highlightShadowColorHex == b.highlightShadowColorHex
            && a.highlightShadowRadius == b.highlightShadowRadius
            && a.highlightShadowOffsetX == b.highlightShadowOffsetX && a.highlightShadowOffsetY == b.highlightShadowOffsetY
    }

    private static let samples: [(label: String, text: String, comment: String?)] = [
        ("1", "输入法", "◇"),
        ("2", "输入", nil),
        ("3", "宿儒", nil),
        ("4", "酥乳", nil),
        ("5", "苏茹", nil),
    ]

    var body: some View {
        HStack(spacing: appearance.itemSpacing) {
            ForEach(Array(Self.samples.prefix(candidateCount).enumerated()), id: \.offset) { idx, item in
                let selected = idx == 0
                HStack(alignment: .firstTextBaseline, spacing: 3) {
                    Text(item.label)
                        .font(Font(appearance.resolvedLabelFont()))
                        .foregroundStyle(selected
                            ? color(appearance.highlightTextColorHex, fallback: .white).opacity(0.85)
                            : color(appearance.labelColorHex, fallback: .gray))
                    Text(item.text)
                        .font(Font(appearance.resolvedTextFont(weight: selected ? appearance.highlightWeight : nil)))
                        .foregroundStyle(selected
                            ? color(appearance.highlightTextColorHex, fallback: .white)
                            : color(appearance.textColorHex, fallback: .primary))
                    if let comment = item.comment {
                        // 字体只设一次：Text 自己的 font 优先，后面再设不生效
                        Text(comment)
                            .font(Font(appearance.resolvedLabelFont().withSize(appearance.labelFontSize * appearance.badgeScale)))
                            .foregroundStyle(selected
                                ? color(appearance.highlightTextColorHex, fallback: .white).opacity(0.85)
                                : color(appearance.commentColorHex, fallback: .secondary))
                            .baselineOffset(appearance.badgeOffsetY
                                            + appearance.resolvedLabelFont().capHeight / 2 * (1 - appearance.badgeScale))
                            .padding(.leading, appearance.badgeOffsetX)
                    }
                }
                .padding(.horizontal, appearance.itemPaddingX / 2)
                .frame(height: appearance.itemHeight)
                .background(
                    RoundedRectangle(cornerRadius: appearance.cornerRadius, style: .continuous)
                        .fill(selected
                            ? color(appearance.highlightBackgroundHex, fallback: .green)
                            : Color.clear)
                )
                .background {
                    if selected && appearance.highlightShadow {
                        ShadowShape(color: color(appearance.highlightShadowColorHex, fallback: .black.opacity(0.25)),
                                    cornerRadius: appearance.cornerRadius, spread: appearance.highlightShadowSpread,
                                    blur: appearance.highlightShadowRadius,
                                    x: appearance.highlightShadowOffsetX, y: appearance.highlightShadowOffsetY)
                    }
                }
            }
            if appearance.showPagination {
                HStack(spacing: 4) {
                    Text("‹")
                    Text("›")
                }
                .font(.system(size: 13, weight: .medium))
                .foregroundStyle(color(appearance.labelColorHex, fallback: .gray))
                .padding(.horizontal, 6)
            }
        }
    }

    private func color(_ hex: String, fallback: Color) -> Color {
        Color(nsColor: AppearanceSettings.nsColor(hex: hex, fallback: NSColor(fallback)))
    }
}

/// 预览里的挂件：和候选框一样锚在左上角（SwiftUI 的 y 向下，按 AppKit 的 y 向上换算），不参与排版，候选框位置不受影响。
/// 可以直接拖动挂件，松手时写回位置。拖动量按全局坐标算，挂件自身移动不会反过来改变拖动量。
private struct PreviewWidget: ViewModifier {
    let appearance: AppearanceSettings
    let widget: SkinAnimation?
    let move: ((Double, Double, Double) -> Void)?
    @GestureState private var drag: CGSize = .zero
    @State private var boxWidth: Double = 0

    func body(content: Content) -> some View {
        if let widget {
            let size = SkinImages.widgetSize(widget, height: appearance.widgetSize)
            let a = appearance.widgetAnchor
            let minX = a * boxWidth - a * size.width + appearance.widgetX + drag.width
            let y = (appearance.widgetY - drag.height).clamped(to: AppearanceSettings.widgetYRange)
            content
            .onGeometryChange(for: Double.self) { $0.size.width } action: { boxWidth = $0 }
            .overlay(alignment: .topLeading) {
                SkinWidgetPreview(anim: widget, pixelated: appearance.widgetPixelated, flipped: appearance.widgetFlipped)
                    .frame(width: size.width, height: size.height)
                    .overlay {
                        Color.clear
                            .contentShape(Rectangle())
                            .pointerStyle(move == nil ? .default : .grabIdle)
                            .gesture(dragGesture(width: size.width))
                            .help("拖动挂件调整位置")
                    }
                    .offset(x: minX, y: -size.height - y)
            }
        } else {
            content
        }
    }

    private func dragGesture(width: Double) -> some Gesture {
        DragGesture(minimumDistance: 1, coordinateSpace: .global)
            .updating($drag) { value, state, _ in state = value.translation }
            .onEnded { value in
                let a = appearance.widgetAnchor
                let minX = a * boxWidth - a * width + appearance.widgetX + value.translation.width
                let snap = SkinImages.snapWidget(minX: minX, width: width, boxWidth: boxWidth)
                let y = (appearance.widgetY - value.translation.height).clamped(to: AppearanceSettings.widgetYRange)
                move?(snap.anchor, snap.x.clamped(to: AppearanceSettings.widgetXRange).rounded(), y.rounded())
            }
    }
}

/// 预览里的边框：与候选框共用 PanelBorder 的路径
private struct PreviewBorder: View {
    let appearance: AppearanceSettings

    var body: some View {
        GeometryReader { geo in
            if let path = PanelBorder.path(size: geo.size, radius: appearance.cornerRadius, insets: appearance, flipped: true) {
                Path(path).fill(Color(nsColor: AppearanceSettings.nsColor(hex: appearance.borderColorHex, fallback: .lightGray)),
                                style: FillStyle(eoFill: true))
            }
        }
        .allowsHitTesting(false)
    }
}

/// 预览里的背景图：与候选框共用 SkinBackground 的排布（裁切、对齐、重复、滚动）
private struct PreviewBackground: NSViewRepresentable {
    let image: CGImage
    let style: SkinBackground.Style

    func makeNSView(context: Context) -> SkinBackgroundView { SkinBackgroundView() }

    func updateNSView(_ view: SkinBackgroundView, context: Context) {
        if view.image !== image { view.image = image }
        if view.style != style { view.style = style }
    }
}

/// 预览里的图片边框：与候选框共用 SkinFrame 的拼法，不裁圆角
private struct PreviewFrame: NSViewRepresentable {
    let pieces: SkinFrame.Pieces
    let style: SkinFrame.Style
    let panelRect: CGRect

    func makeNSView(context: Context) -> SkinFrameView { SkinFrameView() }

    func updateNSView(_ view: SkinFrameView, context: Context) {
        view.panelRect = panelRect
        if view.style != style { view.style = style }
        if !Self.same(view.pieces, pieces) { view.pieces = pieces }
    }

    private static func same(_ a: SkinFrame.Pieces, _ b: SkinFrame.Pieces) -> Bool {
        a.count == b.count && a.allSatisfy { b[$0.key] === $0.value }
    }
}
