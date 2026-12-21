import AppKit
import SwiftUI

/// 卡片内的迷你候选框实时缩略预览。
struct GalleryMiniPreview: View {
    /// 预览区高度与内容缩放，本地与在线卡片共用
    static let height: CGFloat = 112
    static let contentScale: CGFloat = 1.21   // 1.1 × 1.1：在原来放大一成的基础上再放大一成

    let settings: AppearanceSettings
    let media: GalleryPreviewMedia

    private func color(_ hex: String, fallback: NSColor) -> Color {
        Color(nsColor: AppearanceSettings.nsColor(hex: hex, fallback: fallback))
    }

    var body: some View {
        let radius = CGFloat(min(12, max(2, settings.cornerRadius * 0.85)))
        let panelBG = color(settings.panelBackgroundHex, fallback: .windowBackgroundColor)
        let highlightBG = color(settings.highlightBackgroundHex, fallback: .controlAccentColor)
        let textCol = color(settings.textColorHex, fallback: .labelColor)
        let highlightText = color(settings.highlightTextColorHex, fallback: .white)
        let labelCol = color(settings.labelColorHex, fallback: .secondaryLabelColor)
        let borderCol = color(settings.borderColorHex, fallback: .separatorColor)
        // 字重跟候选框一致：文字、高亮词、序号各自的粗细
        let textFont = Font(NSFont.systemFont(ofSize: 11, weight: AppearanceSettings.nsWeight(settings.fontWeight)))
        let labelFont = Font(NSFont.systemFont(ofSize: 8.5, weight: AppearanceSettings.nsWeight(settings.labelWeight)))
        let hasBorder = settings.borderPerSide
            ? (settings.borderTop > 0 || settings.borderRight > 0 || settings.borderBottom > 0 || settings.borderLeft > 0)
            : settings.borderWidth > 0

        ZStack {
            RoundedRectangle(cornerRadius: 9)
                .fill(SyzygyTheme.previewWell)

            VStack(spacing: 0) {
                Spacer(minLength: 18)
                ZStack(alignment: .topTrailing) {
                    // 候选框主体
                    HStack(spacing: 6) {
                        HStack(spacing: 2) {
                            Text("1")
                                .font(labelFont)
                                .foregroundStyle(highlightText.opacity(0.85))
                                .fixedSize()
                            Text("方寸")
                                .font(Font(NSFont.systemFont(ofSize: 11, weight: AppearanceSettings.nsWeight(settings.highlightWeight))))
                                .foregroundStyle(highlightText)
                                .lineLimit(1)
                                .fixedSize()
                        }
                        .padding(.horizontal, 6.5)
                        .padding(.vertical, 3.5)
                        .background(RoundedRectangle(cornerRadius: max(2, radius - 2)).fill(highlightBG))

                        HStack(spacing: 2) {
                            Text("2").font(labelFont).foregroundStyle(labelCol).fixedSize()
                            Text("画廊").font(textFont).foregroundStyle(textCol)
                                .lineLimit(1)
                                .fixedSize()
                        }
                        HStack(spacing: 2) {
                            Text("3").font(labelFont).foregroundStyle(labelCol).fixedSize()
                            Text("输入").font(textFont).foregroundStyle(textCol)
                                .lineLimit(1)
                                .fixedSize()
                        }
                    }
                    .padding(.horizontal, 8)
                    .padding(.vertical, 6)
                    .fixedSize()
                    .background {
                        ZStack {
                            panelBG
                            if settings.decorationsEnabled, let bg = media.background {
                                Image(decorative: bg, scale: 1)
                                    .interpolation(settings.backgroundPixelated ? .none : .medium)
                                    .resizable()
                                    .scaledToFill()
                                if settings.backgroundMaskOpacity > 0 {
                                    color(settings.backgroundMaskHex, fallback: .black)
                                        .opacity(settings.backgroundMaskOpacity)
                                }
                            }
                        }
                    }
                    .clipShape(RoundedRectangle(cornerRadius: radius))
                    .overlay(
                        RoundedRectangle(cornerRadius: radius)
                            .strokeBorder(borderCol, lineWidth: hasBorder ? 1 : 0)
                    )
                    .overlay(alignment: .top) {
                        if settings.decorationsEnabled, let top = media.frameTop {
                            let part = settings.part(.top)
                            let h = max(4, min(14, CGFloat(top.height) * CGFloat(part.scale) * 0.9))
                            Image(decorative: top, scale: 1)
                                .interpolation(part.pixelated ? .none : .medium)
                                .resizable()
                                .frame(height: h)
                                .offset(x: CGFloat(part.x) * 0.7, y: -CGFloat(part.y) * 0.7 - h * 0.35)
                        }
                    }
                    .shadow(color: .black.opacity(0.32), radius: 6, y: 3)

                    // 挂件预览
                    if settings.decorationsEnabled, let w = media.widget {
                        let aspect = max(0.35, min(3.0, CGFloat(w.width) / max(1, CGFloat(w.height))))
                        let h: CGFloat = min(40, max(22, CGFloat(settings.widgetSize * 0.85)))
                        Image(decorative: w, scale: 1)
                            .interpolation(settings.widgetPixelated ? .none : .medium)
                            .resizable()
                            .scaledToFit()
                            .scaleEffect(x: settings.widgetFlipped ? -1 : 1, y: 1)
                            .frame(width: h * aspect, height: h)
                            .offset(x: settings.widgetAnchor == 0 ? -150 : -6, y: -h + 8)
                    }
                }
                .padding(.bottom, 16)
            }
            .padding(.horizontal, 12)
            .scaleEffect(Self.contentScale)
        }
    }
}

/// 预览还没备好时的骨架：与预览同尺寸的深色底，上面一条候选框形状的占位，缓慢明暗呼吸
struct GallerySkeleton: View {
    @Environment(\.colorScheme) private var colorScheme
    @State private var dim = false

    var body: some View {
        let isDark = colorScheme == .dark
        ZStack {
            RoundedRectangle(cornerRadius: 9)
                .fill(SyzygyTheme.previewWell)
            RoundedRectangle(cornerRadius: 7)
                .fill((isDark ? Color.white : Color.black).opacity(dim ? 0.05 : 0.10))
                .frame(width: 150, height: 30)
                .offset(y: 12)
        }
        .onAppear {
            withAnimation(.easeInOut(duration: 0.9).repeatForever(autoreverses: true)) { dim = true }
        }
        .accessibilityLabel("正在加载预览")
    }
}
