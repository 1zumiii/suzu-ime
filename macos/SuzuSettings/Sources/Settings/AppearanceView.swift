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
                                    backgroundImage: store.skinBackground, widget: store.skinWidget,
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
                if let toast = store.appearanceToast {
                    Text(toast).font(.caption).foregroundStyle(.secondary)
                }
            }
            .padding(.horizontal, 24)
            .padding(.vertical, 12)
            Divider()
            SettingsForm {
                if page == .decoration {
                    skinSections
                } else {
                Section("字体与字号") {
                    Picker("字体", selection: Binding(
                        get: { store.appearance.fontFamily },
                        set: { val in store.updateAppearance { $0.fontFamily = val } }
                    )) {
                        Text("系统默认").tag("")
                        ForEach(store.availableFonts, id: \.self) { fontName in
                            Text(fontName).tag(fontName)
                        }
                        if !store.appearance.fontFamily.isEmpty,
                           !store.availableFonts.contains(store.appearance.fontFamily) {
                            Text(store.appearance.fontFamily).tag(store.appearance.fontFamily)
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

                    Toggle("加粗高亮候选词", isOn: Binding(
                        get: { store.appearance.boldHighlight },
                        set: { v in store.updateAppearance { $0.boldHighlight = v } }
                    ))
                }

                Section("颜色") {
                    colorRow(String(localized: "候选框背景"), hex: \.panelBackgroundHex)
                    colorRow(String(localized: "高亮背景"), hex: \.highlightBackgroundHex)
                    colorRow(String(localized: "候选文字"), hex: \.textColorHex)
                    colorRow(String(localized: "高亮文字"), hex: \.highlightTextColorHex)
                    colorRow(String(localized: "序号颜色"), hex: \.labelColorHex)
                    colorRow(String(localized: "注释与 ◇ 标志"), hex: \.commentColorHex)
                }

                borderSection


                Section("尺寸与间距") {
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
                        title: String(localized: "面板水平边距"),
                        value: Binding(
                            get: { store.appearance.panelPaddingX },
                            set: { v in store.updateAppearance { $0.panelPaddingX = v } }
                        ),
                        range: 0...14,
                        step: 1,
                        unit: "pt"
                    )
                    sliderRow(
                        title: String(localized: "面板垂直边距"),
                        value: Binding(
                            get: { store.appearance.panelPaddingY },
                            set: { v in store.updateAppearance { $0.panelPaddingY = v } }
                        ),
                        range: 0...10,
                        step: 1,
                        unit: "pt"
                    )
                    Toggle("显示右侧翻页箭头", isOn: Binding(
                        get: { store.appearance.showPagination },
                        set: { v in store.updateAppearance { $0.showPagination = v } }
                    ))
                }
                }
            }
        }
    }

    /// 边框：统一粗细，或打开“四边分别设置”后逐边调
    @ViewBuilder
    private var borderSection: some View {
        Section("边框") {
            colorRow(String(localized: "边框颜色"), hex: \.borderColorHex)
            Toggle("四边分别设置", isOn: Binding(
                get: { store.appearance.borderPerSide },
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
            if store.appearance.borderPerSide {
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

    /// 预览下方的页面切换：选中的一页用胶囊底色标出
    private var pageTabs: some View {
        HStack(spacing: 6) {
            ForEach(AppearancePage.allCases) { item in
                let selected = item == page
                Button {
                    withAnimation(.easeOut(duration: 0.15)) { page = item }
                } label: {
                    Text(item.title)
                        .font(.body.weight(selected ? .semibold : .regular))
                        .foregroundStyle(selected ? Color.primary : Color.secondary)
                        .padding(.horizontal, 14)
                        .padding(.vertical, 6)
                        .background(Capsule().fill(selected ? Color.primary.opacity(0.1) : Color.clear))
                        .contentShape(Capsule())
                }
                .buttonStyle(.plain)
                .accessibilityAddTraits(selected ? .isSelected : [])
            }
            Spacer(minLength: 0)
        }
    }

    func sliderRow(
        title: String,
        value: Binding<Double>,
        range: ClosedRange<Double>,
        step: Double,
        unit: String
    ) -> some View {
        LabeledContent(title) {
            HStack(spacing: 10) {
                Slider(value: value, in: range, step: step)
                    .frame(width: 160)
                    .accessibilityLabel(title)
                NumericField(title: title, value: value.wrappedValue, range: range, step: step) {
                    value.wrappedValue = $0
                }
                Text(unit)
                    .foregroundStyle(.secondary)
                    .frame(minWidth: 16, alignment: .leading)
            }
        }
    }

    private func colorRow(_ title: String, hex keyPath: WritableKeyPath<AppearanceSettings, String>) -> some View {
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
                ), supportsOpacity: false)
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
    var moveWidget: ((Double, Double, Double) -> Void)? = nil

    private let samples: [(label: String, text: String, comment: String?)] = [
        ("1", "输入法", "◇"),
        ("2", "输入", nil),
        ("3", "宿儒", nil),
        ("4", "酥乳", nil),
        ("5", "苏茹", nil),
    ]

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

            ViewThatFits(in: .horizontal) {
                previewPanel(candidateCount: 5)
                previewPanel(candidateCount: 4)
                previewPanel(candidateCount: 3)
                previewPanel(candidateCount: 2)
                previewPanel(candidateCount: 1)
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 16)
            .padding(.top, widgetReserve)
            .frame(maxWidth: .infinity)
            .background(canvasBackground, in: RoundedRectangle(cornerRadius: 10))
            .overlay(
                RoundedRectangle(cornerRadius: 10)
                    .strokeBorder(Color(nsColor: .separatorColor).opacity(0.6), lineWidth: 0.5)
            )
        }
    }

    /// 给挂件预留的高度只随挂件大小变，不随拖动变，候选框在预览里的位置保持不动
    private var widgetReserve: CGFloat {
        guard let widget else { return 0 }
        return SkinImages.widgetSize(widget, height: appearance.widgetSize).height
    }

    private func previewPanel(candidateCount: Int) -> some View {
        HStack(spacing: appearance.itemSpacing) {
        ForEach(Array(samples.prefix(candidateCount).enumerated()), id: \.offset) { idx, item in
            let selected = idx == 0
            HStack(alignment: .firstTextBaseline, spacing: 3) {
                Text(item.label)
                    .font(Font(appearance.resolvedLabelFont()))
                    .foregroundStyle(selected
                        ? color(appearance.highlightTextColorHex, fallback: .white).opacity(0.85)
                        : color(appearance.labelColorHex, fallback: .gray))
                Text(item.text)
                    .font(Font(appearance.resolvedTextFont(bold: selected && appearance.boldHighlight)))
                    .foregroundStyle(selected
                        ? color(appearance.highlightTextColorHex, fallback: .white)
                        : color(appearance.textColorHex, fallback: .primary))
                if let comment = item.comment {
                    Text(comment)
                        .font(Font(appearance.resolvedLabelFont()))
                        .foregroundStyle(selected
                            ? color(appearance.highlightTextColorHex, fallback: .white).opacity(0.85)
                            : color(appearance.commentColorHex, fallback: .secondary))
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
        .padding(.horizontal, appearance.panelPaddingX)
        .padding(.vertical, appearance.panelPaddingY)
        .background {
            RoundedRectangle(cornerRadius: appearance.cornerRadius, style: .continuous)
                .fill(color(appearance.panelBackgroundHex, fallback: .white))
                .overlay { previewBackgroundImage }
                .overlay { PreviewBorder(appearance: appearance) }
                .clipShape(RoundedRectangle(cornerRadius: appearance.cornerRadius, style: .continuous))
                .shadow(color: .black.opacity(isDarkCanvas ? 0.35 : 0.12), radius: 8, y: 3)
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
                SkinWidgetPreview(anim: widget, pixelated: appearance.widgetPixelated)
                    .frame(width: size.width, height: size.height)
                    .overlay {
                        Color.clear
                            .contentShape(Rectangle())
                            .pointerStyle(move == nil ? .default : .grabIdle)
                            .gesture(dragGesture(width: size.width))
                            .help("拖动调整挂件位置")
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
