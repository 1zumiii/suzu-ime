import AppKit
import CoreText

/// 组合标记：Suzu 模型（◇）和万象语法模型（❖）都参与了同一个候选时，画成 ◇ 里套一个 ❖，只占一个标记的位置。
/// Rime 侧仍输出“❖ ◇”两个字符，鼠须管、小狼毫照常显示两个字符，只有 Suzu 的候选窗换成组合标记。
enum BadgeGlyph {
    /// 注释里相邻的 ❖ 与 ◇（中间可有空格，◇ 后可跟表示“暗标记”的 U+FE0E）
    private static let pattern = try! NSRegularExpression(pattern: "❖\\s*◇\u{FE0E}?")

    /// 把注释转成带组合标记的富文本；没有组合时原样返回
    static func attributed(_ comment: String, font: NSFont, color: NSColor) -> NSAttributedString {
        let attrs: [NSAttributedString.Key: Any] = [.font: font, .foregroundColor: color]
        let ns = comment as NSString
        let matches = pattern.matches(in: comment, range: NSRange(location: 0, length: ns.length))
        guard !matches.isEmpty else { return NSAttributedString(string: comment, attributes: attrs) }
        let out = NSMutableAttributedString()
        var cursor = 0
        for m in matches {
            if m.range.location > cursor {
                let head = ns.substring(with: NSRange(location: cursor, length: m.range.location - cursor))
                out.append(NSAttributedString(string: head, attributes: attrs))
            }
            out.append(attachment(font: font, color: color))
            cursor = m.range.location + m.range.length
        }
        if cursor < ns.length {
            out.append(NSAttributedString(string: ns.substring(from: cursor), attributes: attrs))
        }
        return out
    }

    /// 与字体里的 ◇ 同大小、同位置的组合标记
    static func attachment(font: NSFont, color: NSColor) -> NSAttributedString {
        let box = diamondBox(font: font)
        let att = NSTextAttachment()
        att.image = image(size: box.size, color: color, lineWidth: max(1, font.pointSize * 0.055))
        att.bounds = box
        let s = NSMutableAttributedString(attachment: att)
        s.addAttributes([.font: font, .foregroundColor: color], range: NSRange(location: 0, length: s.length))
        return s
    }

    /// 字体里 ◇ 的步进宽度与墨迹的上下范围（相对基线）
    static func diamondBox(font: NSFont) -> NSRect {
        // 界面字体里多半没有 ◇，取系统实际用来画它的回退字体
        let ct = CTFontCreateForString(font as CTFont, "◇" as CFString, CFRange(location: 0, length: 1))
        var ch: UniChar = 0x25C7
        var glyph: CGGlyph = 0
        if CTFontGetGlyphsForCharacters(ct, &ch, &glyph, 1), glyph != 0 {
            var advance = CGSize.zero
            CTFontGetAdvancesForGlyphs(ct, .horizontal, &glyph, &advance, 1)
            var ink = CGRect.zero
            CTFontGetBoundingRectsForGlyphs(ct, .horizontal, &glyph, &ink, 1)
            if ink.height > 0, advance.width > 0 {
                return NSRect(x: 0, y: ink.minY, width: advance.width, height: ink.height)
            }
        }
        let h = font.capHeight
        return NSRect(x: 0, y: 0, width: h * 1.1, height: h)
    }

    /// 外框是空心菱形，里面是四瓣的 ❖（实心菱形去掉一个 X）
    static func image(size: NSSize, color: NSColor, lineWidth: CGFloat) -> NSImage {
        NSImage(size: size, flipped: false) { _ in
            let side = min(size.width, size.height)
            let c = NSPoint(x: size.width / 2, y: size.height / 2)
            let r = side / 2 - lineWidth / 2
            color.set()
            let outer = diamond(center: c, radius: r)
            outer.lineWidth = lineWidth
            outer.lineJoinStyle = .miter
            outer.stroke()
            // 里面的 ❖：半径约为外框的一半，四瓣各是一个小菱形，瓣间留缝
            let ri = r * 0.5
            let petal = ri / 2
            let gap = max(0.5, lineWidth * 0.45)
            for (dx, dy) in [(1.0, 0.0), (-1.0, 0.0), (0.0, 1.0), (0.0, -1.0)] {
                let pc = NSPoint(x: c.x + CGFloat(dx) * petal, y: c.y + CGFloat(dy) * petal)
                diamond(center: pc, radius: max(0.5, petal - gap / 2)).fill()
            }
            return true
        }
    }

    private static func diamond(center c: NSPoint, radius r: CGFloat) -> NSBezierPath {
        let p = NSBezierPath()
        p.move(to: NSPoint(x: c.x, y: c.y + r))
        p.line(to: NSPoint(x: c.x + r, y: c.y))
        p.line(to: NSPoint(x: c.x, y: c.y - r))
        p.line(to: NSPoint(x: c.x - r, y: c.y))
        p.close()
        return p
    }
}
