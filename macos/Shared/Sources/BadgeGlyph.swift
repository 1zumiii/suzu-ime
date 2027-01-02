import AppKit
import CoreText

/// AI 标记：自己画，线宽可调。Suzu 模型的标记在注释里写作 ◇，画成 logo 里的 ◈（空心菱形套实心小菱形）。
/// 它和万象语法模型（❖）都参与了同一个候选时，画成 ◇ 里套一个 ❖，只占一个标记的位置。
enum BadgeGlyph {
    /// 注释里相邻的 ❖ 与 ◇（中间可有空格，◇ 后可跟表示“暗标记”的 U+FE0E），或单独的一个。◈ 与 ◇ 同样处理
    private static let pattern = try! NSRegularExpression(pattern: "❖\\s*[◇◈]\u{FE0E}?|[◇◈]\u{FE0E}?|❖")

    enum Mark: Int32 { case nested, petals, combo }     // 次序同 suzu_render_pixel_mark

    /// 把注释转成带组合标记的富文本，并按外观设置移动标记：offset.x 加大标记前的间距，offset.y 为正时上移
    /// base 是标记按哪个字号画，不写就跟着注释；scale 再放大或缩小它，标记的中心高度保持不变；
    /// stroke 是线宽相对默认的倍数；badgeColor 为空时标记与文字同色
    static func attributed(_ comment: String, font: NSFont, color: NSColor, badgeColor: NSColor? = nil, base mark: NSFont? = nil,
                           offset: CGPoint = .zero, scale: CGFloat = 1, stroke: CGFloat = 1) -> NSAttributedString {
        let mark = mark ?? font
        let badgeFont = scale == 1 ? mark : mark.withSize(mark.pointSize * scale)
        var base = combined(comment, font: font, badgeFont: badgeFont, color: color, badgeColor: badgeColor ?? color, stroke: stroke)
        if let badgeColor, badgeColor != color {
            let tinted = NSMutableAttributedString(attributedString: base)
            let text = tinted.string as NSString
            let marks = markStart(string: tinted.string) ?? text.length   // 方案自定义的标记是普通文字，也用标记的颜色
            for i in 0..<text.length where isBadge(text.character(at: i)) || i >= marks {
                tinted.addAttribute(.foregroundColor, value: badgeColor, range: NSRange(location: i, length: 1))
            }
            base = tinted
        }
        let resized = badgeFont.pointSize != font.pointSize
        guard offset != .zero || resized else { return base }
        // 放大后字形中心会升高，按 ◇ 的墨迹中心把它挪回原来的高度
        let lift = offset.y + (scale == 1 ? 0 : diamondBox(font: mark).midY - diamondBox(font: badgeFont).midY)
        let out = NSMutableAttributedString(attributedString: base)
        let ns = out.string as NSString
        var i = 0, kerned = false
        while i < ns.length {
            guard isBadge(ns.character(at: i)) else { i += 1; continue }
            var j = i
            while j < ns.length, isBadge(ns.character(at: j)) { j += 1 }
            let run = NSRange(location: i, length: j - i)
            out.addAttribute(.baselineOffset, value: lift, range: run)
            if resized { out.addAttribute(.font, value: badgeFont, range: run) }
            // 只调第一个标记前的间距，几个标记之间的距离不变
            if !kerned, i > 0 {
                out.addAttribute(.kern, value: offset.x, range: NSRange(location: i - 1, length: 1))
                kerned = true
            }
            i = j
        }
        return out
    }

    /// 标记按哪个字号画。注释字号常跟着很小的序号走，所以不小于 Windows 上的大小：候选字号的 0.74 倍。
    /// 候选窗缩小到 zoom 倍时，标记在屏幕上也不小于 leastShown，本来就更小的保持原样
    static func base(comment font: NSFont, textSize: CGFloat, scale: CGFloat, zoom: CGFloat) -> NSFont {
        let box = diamondBox(font: font), ratio = min(box.width, box.height) / font.pointSize
        guard ratio > 0, scale > 0, zoom > 0 else { return font }
        var size = max(font.pointSize, textSize * 0.74 / ratio)
        let side = size * ratio * scale
        size *= max(1, min(side, leastShown) / (side * zoom))
        return size == font.pointSize ? font : font.withSize(size)
    }

    static let leastShown: CGFloat = 10

    /// 方案里自定义的 AI 标志（llm_rerank/badge、badge2）。默认的 ◇◈ 已在下面按字符认，这里只放改过的
    nonisolated(unsafe) static var customMarks: [String] = []

    /// 按外观开关去掉注释里不显示的部分：text 管拼音等文字，badge 管 AI 标志（◇、◈、❖ 与 customMarks，后面可跟 U+FE0E）。
    /// 两样都显示时原样返回；只留一样时去掉首尾空格；什么都不剩时返回 nil
    static func visibleComment(_ comment: String, text: Bool, badge: Bool, custom: [String] = customMarks) -> String? {
        if text && badge { return comment.isEmpty ? nil : comment }
        guard text || badge else { return nil }
        var words = "", marks = ""
        var restScalars = Array(comment.unicodeScalars)
        for mark in custom where !mark.isEmpty {
            let needle = Array(mark.unicodeScalars)
            var out: [UnicodeScalar] = []
            var i = 0
            while i < restScalars.count {
                if i + needle.count <= restScalars.count,
                   Array(restScalars[i..<(i + needle.count)]) == needle {
                    marks.unicodeScalars.append(contentsOf: needle)
                    i += needle.count
                    // 自定义标志后若紧跟文本变体选择符 U+FE0E，一并归入标志段
                    if i < restScalars.count, restScalars[i].value == 0xFE0E {
                        marks.unicodeScalars.append(restScalars[i])
                        i += 1
                    }
                    out.append(" ")
                } else {
                    out.append(restScalars[i])
                    i += 1
                }
            }
            restScalars = out
        }
        var pendingMark = false
        for u in restScalars {
            switch u.value {
            case 0x25C7, 0x25C8, 0x2756: marks.unicodeScalars.append(u); pendingMark = true
            case 0xFE0E where pendingMark: marks.unicodeScalars.append(u)
            default: words.unicodeScalars.append(u); pendingMark = false
            }
        }
        let kept = (text ? words : marks).trimmingCharacters(in: .whitespaces)
        return kept.isEmpty ? nil : kept
    }

    /// ◇、❖、暗标记选择符和组合标记的图片附件
    private static func isBadge(_ c: unichar) -> Bool {
        c == 0x25C7 || c == 0x2756 || c == 0xFE0E || c == 0xFFFC
    }

    /// 标记换成画好的图片，没有标记时原样返回
    private static func combined(_ comment: String, font: NSFont, badgeFont: NSFont, color: NSColor,
                                 badgeColor: NSColor, stroke: CGFloat) -> NSAttributedString {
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
            let text = ns.substring(with: m.range)
            let mark: Mark = !text.contains("❖") ? .nested : text.contains("◇") || text.contains("◈") ? .combo : .petals
            out.append(attachment(mark, font: badgeFont, color: badgeColor, stroke: stroke))
            cursor = m.range.location + m.range.length
        }
        if cursor < ns.length {
            out.append(NSAttributedString(string: ns.substring(from: cursor), attributes: attrs))
        }
        return out
    }

    /// 注释从第几个字符起全是标记。没有标记，或者标记后面还有文字时为 nil
    static func markStart(string: String, custom: [String] = customMarks) -> Int? {
        let ns = string as NSString
        var i = 0
        var start: Int?
        while i < ns.length {
            let c = ns.character(at: i)
            if c == 0x25C8 || (isBadge(c) && (c != 0xFE0E || start != nil)) {
                start = start ?? i
                i += 1
            } else if let m = custom.first(where: {
                !$0.isEmpty && ns.range(of: $0, options: .anchored, range: NSRange(location: i, length: ns.length - i)).location != NSNotFound
            }) {
                start = start ?? i
                i += (m as NSString).length
            } else {
                if c != 0x20, start != nil { return nil }
                i += 1
            }
        }
        return start
    }

    /// 与字体里的 ◇ 同大小、同位置的标记
    static func attachment(_ mark: Mark, font: NSFont, color: NSColor, stroke: CGFloat) -> NSAttributedString {
        let box = diamondBox(font: font)
        let att = BadgeAttachment(), thin = max(1, font.pointSize * 0.055)
        (att.mark, att.line) = (mark, min(thin * stroke, min(box.width, box.height) * 0.3))
        att.image = image(mark, size: box.size, color: color, thin: thin, stroke: stroke)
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

    /// ◈ 是空心菱形套实心小菱形，❖ 是四瓣（实心菱形去掉一个 X），组合标记是 ◇ 里套一个 ❖。thin 是默认的线宽。
    /// 四瓣没有线，越粗瓣间的缝越窄。与 Windows 的 DrawMarker 相同
    static func image(_ mark: Mark, size: NSSize, color: NSColor, thin: CGFloat, stroke: CGFloat) -> NSImage {
        NSImage(size: size, flipped: false) { _ in
            let side = min(size.width, size.height)
            let c = NSPoint(x: size.width / 2, y: size.height / 2)
            let lineWidth = min(thin * stroke, side * 0.3)
            let r = side / 2 - lineWidth * 0.71   // 尖角沿对角线伸出 √2/2 倍线宽，留够才不会被裁平
            color.set()
            if mark != .petals {
                let outer = diamond(center: c, radius: r)
                outer.lineWidth = lineWidth
                outer.lineJoinStyle = .miter
                outer.stroke()
            }
            if mark == .nested {
                // 小菱形约为外框的 0.45；线加粗时让出至少一条缝，不与外框连成一片
                let inside = r - lineWidth * 0.71 - max(0.5, thin * 0.7)
                diamond(center: c, radius: max(0.5, min(r * 0.45, inside))).fill()
            } else {
                // 组合标记里 ❖ 的半径约为外框的一半；每瓣是一个小菱形
                let petal = mark == .petals ? side / 4 : r / 4
                let gap = max(0.5, thin * 0.45) / stroke
                for (dx, dy) in [(1.0, 0.0), (-1.0, 0.0), (0.0, 1.0), (0.0, -1.0)] {
                    let pc = NSPoint(x: c.x + CGFloat(dx) * petal, y: c.y + CGFloat(dy) * petal)
                    diamond(center: pc, radius: max(0.5, petal - gap / 2)).fill()
                }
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

/// 画好的标记，另外记着是哪一种、线多粗（pt），像素主题要照着它重画
final class BadgeAttachment: NSTextAttachment {
    var mark = BadgeGlyph.Mark.nested
    var line: CGFloat = 1
}
