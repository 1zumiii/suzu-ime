import AppKit
import SwiftUI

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
            return colorScheme == .dark ? Color(nsColor: .underPageBackgroundColor) : SyzygyTheme.lightPreviewWell
        case .light:
            return SyzygyTheme.lightPreviewWell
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
            && a.showModelBadge == b.showModelBadge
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
                    if let comment = item.comment, appearance.showModelBadge {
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
