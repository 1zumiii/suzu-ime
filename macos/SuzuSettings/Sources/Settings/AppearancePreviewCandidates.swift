import AppKit
import SwiftUI

/// 背景、边框或挂件变化时，复用各个可用宽度下的候选文字布局。
struct PreviewCandidates: View, Equatable {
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
