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

struct AppearanceView: View {
    @ObservedObject var store: SettingsStore
    @State private var backdrop: PreviewBackdrop = .system

    var body: some View {
        VStack(spacing: 0) {
            VStack(alignment: .leading, spacing: 10) {
                CandidatePreviewBar(appearance: store.appearance, backdrop: $backdrop,
                                    backgroundImage: store.skinBackground, widget: store.skinWidget,
                                    moveWidget: { dx, dy in store.updateAppearance { $0.widgetOffsetX = dx; $0.widgetOffsetY = dy } })
                HStack(spacing: 8) {
                    Text("配色预设").foregroundStyle(.secondary)
                    Button("Suzu 默认") { store.applyPreset(.suzuDefault) }
                    Button("微信键盘") { store.applyPreset(.wechatDefault) }
                    Button("浅色极简") { store.applyPreset(.lightMinimal) }
                    Button("深色极简") { store.applyPreset(.darkMinimal) }
                    Spacer(minLength: 0)
                }
                if let toast = store.appearanceToast {
                    Text(toast).font(.caption).foregroundStyle(.secondary)
                }
            }
            .padding(.horizontal, 24)
            .padding(.vertical, 12)
            Divider()
            SettingsForm {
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

                skinSections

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
    var moveWidget: ((Double, Double) -> Void)? = nil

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
            .frame(maxWidth: .infinity)
            .background(canvasBackground, in: RoundedRectangle(cornerRadius: 10))
            .overlay(
                RoundedRectangle(cornerRadius: 10)
                    .strokeBorder(Color(nsColor: .separatorColor).opacity(0.6), lineWidth: 0.5)
            )
        }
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
            let image = Image(decorative: backgroundImage, scale: 2)
            switch SkinFit(rawValue: appearance.backgroundFit) ?? .fill {
            case .fill: image.resizable().scaledToFill().opacity(appearance.backgroundOpacity)
            case .fit: image.resizable().scaledToFit().opacity(appearance.backgroundOpacity)
            case .tile: image.resizable(resizingMode: .tile).opacity(appearance.backgroundOpacity)
            }
        }
    }

    private func color(_ hex: String, fallback: Color) -> Color {
        Color(nsColor: AppearanceSettings.nsColor(hex: hex, fallback: NSColor(fallback)))
    }
}

/// 预览里的挂件：位置与候选框一致（SwiftUI 的 y 向下，偏移量按 AppKit 的 y 向上换算），并留出挂件伸出的空间。
/// 可以直接拖动挂件，松手时写回水平、垂直偏移；拖动中只移动挂件，留白按松手后的位置更新，避免候选框跟着跳。
private struct PreviewWidget: ViewModifier {
    let appearance: AppearanceSettings
    let widget: SkinAnimation?
    let move: ((Double, Double) -> Void)?
    @GestureState private var drag: CGSize = .zero

    func body(content: Content) -> some View {
        if let widget {
            let size = SkinImages.widgetSize(widget, height: appearance.widgetSize)
            let w = size.width, h = size.height
            let dx = appearance.widgetOffsetX, dy = appearance.widgetOffsetY
            let (liveX, liveY) = Self.clamp(dx + drag.width, dy - drag.height)
            let position = SkinWidgetPosition(rawValue: appearance.widgetPosition) ?? .topRight
            let (align, x, y): (Alignment, CGFloat, CGFloat) = switch position {
            case .topLeft: (.topLeading, 8 + liveX, -h - liveY)
            case .topRight: (.topTrailing, -8 + liveX, -h - liveY)
            case .left: (.leading, -w + liveX, -liveY)
            case .right: (.trailing, w + liveX, -liveY)
            }
            content
                .overlay(alignment: align) {
                    SkinWidgetPreview(anim: widget, pixelated: appearance.widgetPixelated)
                        .frame(width: w, height: h)
                        .overlay {
                            Color.clear
                                .contentShape(Rectangle())
                                .onHover { inside in
                                    guard move != nil else { return }
                                    if inside { NSCursor.openHand.push() } else { NSCursor.pop() }
                                }
                                .gesture(dragGesture(dx: dx, dy: dy))
                                .help("拖动调整挂件位置")
                        }
                        .offset(x: x, y: y)
                }
                .padding(.top, position == .topLeft || position == .topRight ? max(0, h + dy) : 0)
                .padding(.leading, max(0, (position == .left ? w : 0) - dx))
                .padding(.trailing, max(0, (position == .right ? w : 0) + dx))
        } else {
            content
        }
    }

    private func dragGesture(dx: Double, dy: Double) -> some Gesture {
        DragGesture(minimumDistance: 1)
            .updating($drag) { value, state, _ in state = value.translation }
            .onEnded { value in
                let (x, y) = Self.clamp(dx + value.translation.width, dy - value.translation.height)
                move?(x.rounded(), y.rounded())
            }
    }

    static func clamp(_ x: Double, _ y: Double) -> (Double, Double) {
        (min(max(x, -AppearanceSettings.widgetOffsetXRange), AppearanceSettings.widgetOffsetXRange),
         min(max(y, -AppearanceSettings.widgetOffsetYRange), AppearanceSettings.widgetOffsetYRange))
    }
}
