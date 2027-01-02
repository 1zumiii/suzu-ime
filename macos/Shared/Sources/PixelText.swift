import AppKit
import CoreText

/// 随应用带的像素字体，只在本进程里可用
enum PixelFonts {
    static let register: Void = {
        let bundle = Bundle.main.bundleURL
        let places = [Bundle.main.resourceURL?.appendingPathComponent("Fonts", isDirectory: true),
                      bundle.deletingLastPathComponent().deletingLastPathComponent().appendingPathComponent("Resources/Fonts", isDirectory: true)]
        for dir in places.compactMap({ $0 }) {
            let files = (try? FileManager.default.contentsOfDirectory(at: dir, includingPropertiesForKeys: nil))?.filter { $0.pathExtension == "woff2" } ?? []
            guard !files.isEmpty else { continue }
            for f in files { CTFontManagerRegisterFontsForURL(f as CFURL, .process, nil) }
            return
        }
    }()
}

extension CandidateLayout {
    /// 把一段字画成方格：先按每个字 grid 格高写在小画布上，再放大到字号该有的大小。笔画和字号、字体都无关。
    /// box 以基线起点为原点，像素，y 向上。没要求，或一格还不到一个像素时返回 nil
    func blocks(_ t: Text, _ string: NSAttributedString, grid: CGFloat) -> (image: CGImage, box: CGRect)? {
        guard grid > 0, string.length > 0, let font = string.attribute(.font, at: 0, effectiveRange: nil) as? NSFont else { return nil }
        let arrow = t.node == .pager
        // 一格多大，pt。箭头只有几笔，与候选文字用一样大的格子
        let body = arrow ? texts.first { $0.node == .text }.flatMap { $0.string.attribute(.font, at: 0, effectiveRange: nil) as? NSFont } ?? font : font
        let unit = body.pointSize / (Self.ownGrid(body) ?? grid)
        var cell = unit * scale
        // 差一点就是整数个像素的取整，边缘全是硬的
        if cell.rounded() >= 1, abs(cell.rounded() / cell - 1) < 0.06 { cell = cell.rounded() }
        guard cell >= 1 else { return nil }
        if let mark = self.mark(string, cell: cell) { return mark }

        let box = string.boundingRect(with: .zero, options: []), pad = 3
        let left = pad + Int((max(0, -box.minX) / unit).rounded(.up)), below = pad + Int((max(0, -box.minY) / unit).rounded(.up))
        let across = left + pad + Int((max(0, box.maxX) / unit * (t.slanted ? 1.4 : 1)).rounded(.up)), up = below + pad + Int((max(0, box.maxY) / unit).rounded(.up))
        guard let small = PixelBuffer(width: across, height: up),
              let big = PixelBuffer(width: Int((CGFloat(across) * cell).rounded(.up)), height: Int((CGFloat(up) * cell).rounded(.up))) else { return nil }
        let ctx = small.context
        ctx.setAllowsFontSmoothing(false)
        ctx.setShouldSubpixelPositionFonts(false)
        ctx.translateBy(x: CGFloat(left), y: CGFloat(below))
        if t.hasAttachment { ctx.scaleBy(x: 1 / unit, y: 1 / unit) }
        if t.slanted { ctx.concatenate(CGAffineTransform(a: 1, b: 0, c: tan(20 * .pi / 180), d: 1, tx: 0, ty: 0)) }
        let drawn = t.hasAttachment ? string : Self.shrink(string, by: unit)
        if arrow {      // 尖和上下正中都落在格子上，左右两个才对称
            let ink = CTLineGetBoundsWithOptions(CTLineCreateWithAttributedString(drawn), .useGlyphPathBounds), tip = string.string == "‹" ? ink.minX : ink.maxX
            ctx.translateBy(x: tip.rounded() - tip, y: ink.midY.rounded(.down) + 0.5 - ink.midY)
        }
        write(drawn, attachment: t.hasAttachment, in: ctx)
        Self.harden(small, alpha: Self.alpha(string), local: Self.ownGrid(font) == nil && !t.hasAttachment)
        Self.enlarge(small, by: cell, into: big)
        guard let image = big.context.makeImage() else { return nil }
        // 图从上往下排，放大后不满一个像素的零头留在下面
        let top = CGFloat(up - below) * cell
        return (image, CGRect(x: (-CGFloat(left) * cell).rounded(), y: top.rounded() - CGFloat(big.height), width: CGFloat(big.width), height: CGFloat(big.height)))
    }

    /// 整段就是一个 AI 标记时，直接按格子画。缩小画好的菱形，线和缝会粘在一起
    private func mark(_ s: NSAttributedString, cell: CGFloat) -> (image: CGImage, box: CGRect)? {
        guard s.length == 1, let att = s.attribute(.attachment, at: 0, effectiveRange: nil) as? BadgeAttachment,
              let color = (s.attribute(.foregroundColor, at: 0, effectiveRange: nil) as? NSColor)?.usingColorSpace(.sRGB) else { return nil }
        let side = min(att.bounds.width, att.bounds.height) * scale, most = Int((side + cell * 2).rounded(.up)), alpha = color.alphaComponent
        let ink = [color.blueComponent, color.greenComponent, color.redComponent].map { UInt8(($0 * 255).rounded()) }
        var cells = [UInt8](repeating: 0, count: most * most * 4)
        let n = Int(suzu_render_pixel_mark(att.mark.rawValue, Float(side), Float(att.line * scale), Float(cell), ink, &cells, cells.count))
        guard n > 0, let b = PixelBuffer(width: n, height: n) else { return nil }
        for y in 0..<n {
            for x in 0..<n {
                for i in 0..<4 { b.data[y * b.context.bytesPerRow + x * 4 + i] = UInt8((CGFloat(cells[(y * n + x) * 4 + i]) * alpha).rounded()) }
            }
        }
        guard let image = b.context.makeImage() else { return nil }
        let lift = s.attribute(.baselineOffset, at: 0, effectiveRange: nil) as? CGFloat ?? 0
        let middle = CGPoint(x: att.bounds.midX * scale, y: (att.bounds.midY + lift) * scale)
        return (image, CGRect(x: (middle.x - CGFloat(n) / 2).rounded(), y: (middle.y - CGFloat(n) / 2).rounded(), width: CGFloat(n), height: CGFloat(n)))
    }

    /// 换成格数那么大的字号来写，字形就只由格数决定
    private static func shrink(_ s: NSAttributedString, by unit: CGFloat) -> NSAttributedString {
        let out = NSMutableAttributedString(attributedString: s), all = NSRange(location: 0, length: s.length)
        s.enumerateAttributes(in: all) { found, range, _ in
            if let f = found[.font] as? NSFont { out.addAttribute(.font, value: NSFont(descriptor: f.fontDescriptor, size: f.pointSize / unit) ?? f, range: range) }
            if let k = found[.kern] as? NSNumber { out.addAttribute(.kern, value: CGFloat(k.doubleValue) / unit, range: range) }
        }
        return out
    }

    /// 像素字体名字里写着自己是几格画的，按它的格数笔画才完整
    private static func ownGrid(_ font: NSFont) -> CGFloat? {
        guard let name = font.familyName, let found = name.range(of: #"\b\d+px\b"#, options: .regularExpression), let n = Int(name[found].dropLast(2)), (6...48).contains(n) else { return nil }
        return CGFloat(n)
    }

    private static func alpha(_ s: NSAttributedString) -> Int {
        guard let c = s.attribute(.foregroundColor, at: 0, effectiveRange: nil) as? NSColor else { return 255 }
        return Int((c.alphaComponent * 255).rounded())
    }

    /// 每格要么填满要么不要。像素字体盖住四成半就算；别的字体跟周围比，挤在一起的笔画之间留出缝，细笔画也不断
    private static func harden(_ b: PixelBuffer, alpha: Int, local: Bool) {
        let data = b.data, row = b.context.bytesPerRow, w = b.width, h = b.height
        let cover = local ? (0..<w * h).map { Int(data[$0 / w * row + $0 % w * 4 + 3]) } : []
        for y in 0..<h {
            for x in 0..<w {
                let p = data + y * row + x * 4, a = Int(p[3])
                guard a > 0 else { continue }
                var least = alpha * 44
                if local {
                    var sum = 0
                    for v in max(0, y - 1)...min(h - 1, y + 1) { for u in max(0, x - 1)...min(w - 1, x + 1) { sum += cover[v * w + u] } }
                    least = min(alpha * 80, alpha * 14 + sum * 85 / 9)
                }
                let keep = a * 100 >= least
                for i in 0..<3 { p[i] = keep ? UInt8(min(alpha, Int(p[i]) * alpha / a)) : 0 }
                p[3] = keep ? UInt8(alpha) : 0
            }
        }
    }

    /// 逐格放大。格子边界落在像素中间时，那个像素按两边各占多少混色，每一笔仍一样粗
    private static func enlarge(_ from: PixelBuffer, by cell: CGFloat, into to: PixelBuffer) {
        func spans(_ n: Int, _ most: Int) -> [(a: Int, b: Int, first: Int)] {
            (0..<n).map { i in
                let start = CGFloat(i) / cell, end = CGFloat(i + 1) / cell, a = min(Int(start), most - 1), b = min(Int(end), most - 1)
                return (a, b, b > a ? Int(((CGFloat(b) - start) * cell * 256).rounded()) : 256)
            }
        }
        let xs = spans(to.width, from.width), ys = spans(to.height, from.height)
        let source = from.data, out = to.data, row = from.context.bytesPerRow, wide = to.context.bytesPerRow
        for (y, v) in ys.enumerated() {
            let upper = source + v.a * row, lower = source + v.b * row
            for (x, h) in xs.enumerated() {
                let o = out + y * wide + x * 4
                for i in 0..<4 {
                    let one = Int(upper[h.a * 4 + i]) * h.first + Int(upper[h.b * 4 + i]) * (256 - h.first)
                    let two = Int(lower[h.a * 4 + i]) * h.first + Int(lower[h.b * 4 + i]) * (256 - h.first)
                    o[i] = UInt8((one * v.first + two * (256 - v.first) + 32768) >> 16)
                }
            }
        }
    }
}
