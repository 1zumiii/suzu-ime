import AppKit

/// 文字背后的一圈光
struct TextGlow {
    let color: NSColor
    let size: CGFloat       // pt
    let strength: CGFloat   // 超过 1 的部分再叠一层

    /// 没有颜色就是不发光
    init?(hex: String?, size: Double?, strength: Double?) {
        guard let hex else { return nil }
        color = AppearanceSettings.nsColor(hex: hex, fallback: .white)
        self.size = CGFloat((size ?? AppearanceSettings.glowSizeDefault).clamped(to: AppearanceSettings.glowSizeRange))
        self.strength = CGFloat((strength ?? 1).clamped(to: AppearanceSettings.glowStrengthRange))
    }

    /// 只画光，不画字：字挪到画布外，影子再挪回来，免得字叠画两遍变粗
    func draw(in ctx: CGContext, scale: CGFloat, width: CGFloat, _ text: () -> Void) {
        let away = width * 2
        for a in [min(strength, 1), strength - 1] where a > 0 {
            ctx.saveGState()
            ctx.setShadow(offset: CGSize(width: away, height: 0), blur: size * scale, color: color.withAlphaComponent(color.alphaComponent * a).cgColor)
            ctx.translateBy(x: -away / scale, y: 0)
            text()
            ctx.restoreGState()
        }
    }
}

/// nodeStyles 里的一个值
enum NodeValue: Codable, Hashable, Sendable {
    case number(Double), text(String)

    init(from decoder: Decoder) throws {
        let c = try decoder.singleValueContainer()
        if let v = try? c.decode(Double.self) { self = .number(v) } else { self = .text(try c.decode(String.self)) }
    }

    func encode(to encoder: Encoder) throws {
        var c = encoder.singleValueContainer()
        switch self {
        case .number(let v): try c.encode(v)
        case .text(let v): try c.encode(v)
        }
    }

    var number: Double? { if case .number(let v) = self { v } else { nil } }
    var text: String? { if case .text(let v) = self { v } else { nil } }
}

extension AppearanceSettings {
    /// 序号和注释的默认颜色可以跟随候选文字
    func followsText(_ node: TextNode) -> Bool { nodeStyles?[node.rawValue + "ColorFrom"]?.text == "text" }
    mutating func setFollowsText(_ node: TextNode, _ on: Bool) {
        if on { nodeStyles = (nodeStyles ?? [:]).merging([node.rawValue + "ColorFrom": .text("text")]) { $1 } }
        else { nodeStyles?[node.rawValue + "ColorFrom"] = nil }
    }
    var labelColorShown: String { followsText(.label) ? textColorHex : labelColorHex }
    var commentColorShown: String { followsText(.comment) ? textColorHex : commentColorHex }
}

/// 候选框里的几种文字。属性相同，只是名字不同
enum TextNode: String, CaseIterable, Sendable { case text, label, comment, marker, pager }

/// 每种文字在两种状态下的光，换外观时算好，画的时候直接取
struct TextGlows {
    private var plain: [TextNode: TextGlow] = [:], active: [TextNode: TextGlow] = [:]

    init(_ s: AppearanceSettings) {
        typealias Raw = (hex: String?, size: Double?, strength: Double?)
        func own(_ prefix: String, follow: Raw) -> Raw {
            let n = s.nodeStyles ?? [:], hex = n[prefix + "GlowColorHex"]?.text
            if hex == "none" { return (nil, nil, nil) }
            return (hex ?? follow.hex, n[prefix + "GlowSize"]?.number ?? follow.size, n[prefix + "GlowStrength"]?.number ?? follow.strength)
        }
        let text: Raw = (s.textGlowColorHex, s.textGlowSize, s.textGlowStrength)
        let lit: Raw = s.highlightTextGlowColorHex == "none" ? (nil, nil, nil)
            : (s.highlightTextGlowColorHex ?? text.hex, s.highlightTextGlowSize ?? text.size, s.highlightTextGlowStrength ?? text.strength)
        func set(_ node: TextNode, _ a: Raw, _ b: Raw) {
            plain[node] = TextGlow(hex: a.hex, size: a.size, strength: a.strength)
            active[node] = TextGlow(hex: b.hex, size: b.size, strength: b.strength)
        }
        set(.text, text, lit)
        for node in [TextNode.label, .comment, .marker] {
            set(node, own(node.rawValue, follow: text), own("highlight" + node.rawValue.capitalized, follow: lit))
        }
        set(.pager, own("pager", follow: (nil, nil, nil)), own("disabledPager", follow: (nil, nil, nil)))
    }

    /// active：候选是选中，箭头是翻不动
    func glow(_ node: TextNode, active on: Bool) -> TextGlow? { on ? active[node] : plain[node] }
}
