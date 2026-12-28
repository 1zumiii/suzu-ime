import CoreGraphics

/// 四个角各自的圆角：左上、右上、右下、左下
struct BoxCorners: Equatable, Sendable {
    var topLeft: CGFloat, topRight: CGFloat, bottomRight: CGFloat, bottomLeft: CGFloat

    init(_ all: CGFloat) { (topLeft, topRight, bottomRight, bottomLeft) = (all, all, all, all) }
    init(_ c: (Float, Float, Float, Float)) { (topLeft, topRight, bottomRight, bottomLeft) = (CGFloat(c.0), CGFloat(c.1), CGFloat(c.2), CGFloat(c.3)) }

    var even: Bool { topLeft == topRight && topRight == bottomRight && bottomRight == bottomLeft }
    var largest: CGFloat { max(topLeft, topRight, bottomRight, bottomLeft) }

    /// 每个角都改一遍，不小于 0
    func map(_ change: (CGFloat) -> CGFloat) -> BoxCorners {
        var out = self
        for k in [\BoxCorners.topLeft, \.topRight, \.bottomRight, \.bottomLeft] { out[keyPath: k] = max(0, change(self[keyPath: k])) }
        return out
    }

    /// 圆角矩形，y 向上。圆角最多到短边的一半
    func path(_ rect: CGRect) -> CGPath {
        let c = map { min($0, rect.width / 2, rect.height / 2) }
        if even { return CGPath(roundedRect: rect, cornerWidth: c.topLeft, cornerHeight: c.topLeft, transform: nil) }
        let path = CGMutablePath()
        path.move(to: CGPoint(x: rect.minX + c.bottomLeft, y: rect.minY))
        path.addArc(tangent1End: CGPoint(x: rect.maxX, y: rect.minY), tangent2End: CGPoint(x: rect.maxX, y: rect.maxY), radius: c.bottomRight)
        path.addArc(tangent1End: CGPoint(x: rect.maxX, y: rect.maxY), tangent2End: CGPoint(x: rect.minX, y: rect.maxY), radius: c.topRight)
        path.addArc(tangent1End: CGPoint(x: rect.minX, y: rect.maxY), tangent2End: CGPoint(x: rect.minX, y: rect.minY), radius: c.topLeft)
        path.addArc(tangent1End: CGPoint(x: rect.minX, y: rect.minY), tangent2End: CGPoint(x: rect.maxX, y: rect.minY), radius: c.bottomLeft)
        path.closeSubpath()
        return path
    }
}

/// 描边画在哪里，值是共享外观配置里键的前缀
enum StrokeOwner: String, Sendable { case panel = "border", highlight = "highlight_border" }

/// 一圈描边：四边（上、右、下、左）和四角（左上、右上、右下、左下）各画多粗，0 不画；每条边占多长，其余归两头的角
struct StrokeParts: Equatable, Sendable {
    var segmented = false
    var sides = [0.0, 0, 0, 0], corners = [0.0, 0, 0, 0], spans = [0.8, 0.8, 0.8, 0.8]
    var round = false

    var widest: Double { max(sides.max() ?? 0, corners.max() ?? 0) }

    /// 描边的轮廓，由共享渲染核心算，填充后就是描边。flipped 为 true 时 y 向下。没有描边时返回 nil
    func path(size: CGSize, corners c: BoxCorners, flipped: Bool) -> CGPath? {
        guard widest > 0, size.width > 0, size.height > 0 else { return nil }
        func four(_ v: [Double]) -> (Float, Float, Float, Float) { (Float(v[0]), Float(v[1]), Float(v[2]), Float(v[3])) }
        var stroke = SuzuRenderSegmentedStroke()
        stroke.struct_size = UInt32(MemoryLayout<SuzuRenderSegmentedStroke>.size)
        stroke.rect = SuzuRenderRectF(left: 0, top: 0, right: Float(size.width), bottom: Float(size.height))
        stroke.corner = Float(c.largest)
        stroke.own_radii = c.even ? 0 : 1
        stroke.radii = (Float(c.topLeft), Float(c.topRight), Float(c.bottomRight), Float(c.bottomLeft))
        stroke.round_caps = round ? 1 : 0
        stroke.sides = four(sides)
        stroke.corners = four(corners)
        stroke.spans = four(spans)
        let count = suzu_render_segmented_stroke(&stroke, nil, 0)
        guard count > 0 else { return nil }
        var points = [SuzuRenderPathPoint](repeating: SuzuRenderPathPoint(), count: count)
        guard suzu_render_segmented_stroke(&stroke, &points, count) == count else { return nil }
        let path = CGMutablePath()
        for (i, p) in points.enumerated() {
            let at = CGPoint(x: CGFloat(p.x), y: flipped ? CGFloat(p.y) : size.height - CGFloat(p.y))
            if i == 0 || p.start != 0 {
                if i > 0 { path.closeSubpath() }
                path.move(to: at)
            } else {
                path.addLine(to: at)
            }
        }
        path.closeSubpath()
        return path
    }
}

extension AppearanceSettings {
    /// 现在的描边。没有分别设置时，四边四角一样粗
    func stroke(_ owner: StrokeOwner) -> StrokeParts {
        switch owner {
        case .panel:
            guard borderSegmented == true else { return Self.even(borderWidth) }
            return StrokeParts(
                segmented: true, sides: [borderTop, borderRight, borderBottom, borderLeft],
                corners: [borderCornerTopLeft, borderCornerTopRight, borderCornerBottomRight, borderCornerBottomLeft].map { $0 ?? 0 },
                spans: [borderSpanTop, borderSpanRight, borderSpanBottom, borderSpanLeft].map { $0 ?? 0.8 }, round: borderRoundCaps == true)
        case .highlight:
            guard highlightBorderSegmented == true else { return Self.even(highlightBorderWidth ?? 0) }
            return StrokeParts(
                segmented: true, sides: [highlightBorderTop, highlightBorderRight, highlightBorderBottom, highlightBorderLeft].map { $0 ?? 0 },
                corners: [highlightBorderCornerTopLeft, highlightBorderCornerTopRight, highlightBorderCornerBottomRight,
                          highlightBorderCornerBottomLeft].map { $0 ?? 0 },
                spans: [highlightBorderSpanTop, highlightBorderSpanRight, highlightBorderSpanBottom, highlightBorderSpanLeft].map { $0 ?? 0.8 },
                round: highlightBorderRoundCaps == true)
        }
    }

    private static func even(_ width: Double) -> StrokeParts {
        StrokeParts(sides: Array(repeating: width, count: 4), corners: Array(repeating: width, count: 4), spans: [1, 1, 1, 1])
    }

    /// 选中框描边的颜色和粗细。默认值与共享外观配置相同
    var highlightStrokeHex: String {
        get { highlightBorderColorHex ?? "#0F6CBD" }
        set { highlightBorderColorHex = newValue }
    }
    var highlightStrokeWidth: Double {
        get { highlightBorderWidth ?? 0 }
        set { highlightBorderWidth = newValue }
    }

    /// 收进范围，没用到的键清掉
    mutating func clampStrokes() {
        for kp in [\AppearanceSettings.borderCornerTopLeft, \.borderCornerTopRight, \.borderCornerBottomRight, \.borderCornerBottomLeft,
                   \.highlightBorderWidth, \.highlightBorderTop, \.highlightBorderRight, \.highlightBorderBottom, \.highlightBorderLeft,
                   \.highlightBorderCornerTopLeft, \.highlightBorderCornerTopRight, \.highlightBorderCornerBottomRight,
                   \.highlightBorderCornerBottomLeft] {
            self[keyPath: kp] = self[keyPath: kp].map { $0.clamped(to: Self.borderRange) }
        }
        for kp in [\AppearanceSettings.borderSpanTop, \.borderSpanRight, \.borderSpanBottom, \.borderSpanLeft, \.highlightBorderSpanTop,
                   \.highlightBorderSpanRight, \.highlightBorderSpanBottom, \.highlightBorderSpanLeft] {
            self[keyPath: kp] = self[keyPath: kp].map { $0.clamped(to: 0...1) }
        }
        if highlightBorderWidth == 0 { highlightBorderWidth = nil }
        if borderSegmented != true {
            (borderSegmented, borderRoundCaps) = (nil, nil)
            (borderCornerTopLeft, borderCornerTopRight, borderCornerBottomRight, borderCornerBottomLeft) = (nil, nil, nil, nil)
            (borderSpanTop, borderSpanRight, borderSpanBottom, borderSpanLeft) = (nil, nil, nil, nil)
        }
        if highlightBorderSegmented != true {
            (highlightBorderSegmented, highlightBorderRoundCaps) = (nil, nil)
            (highlightBorderTop, highlightBorderRight, highlightBorderBottom, highlightBorderLeft) = (nil, nil, nil, nil)
            (highlightBorderCornerTopLeft, highlightBorderCornerTopRight) = (nil, nil)
            (highlightBorderCornerBottomRight, highlightBorderCornerBottomLeft) = (nil, nil)
            (highlightBorderSpanTop, highlightBorderSpanRight, highlightBorderSpanBottom, highlightBorderSpanLeft) = (nil, nil, nil, nil)
        }
    }
}

enum PanelBorder {
    /// 边框区域：外框圆角矩形减去按四边粗细内缩后的圆角矩形（奇偶填充）。内侧每个角按相邻两条边各自的粗细收窄，
    /// 两边粗细都为 0 的角与外框重合，不画出东西；四边相同时与普通描边一致。
    /// flipped 为 true 时 y 向下（SwiftUI），否则 y 向上（AppKit 图层）。没有边框时返回 nil。
    static func path(size: CGSize, radius: CGFloat, insets s: AppearanceSettings, flipped: Bool) -> CGPath? {
        path(size: size, corners: BoxCorners(radius), insets: s, flipped: flipped)
    }

    static func path(size: CGSize, corners: BoxCorners, insets s: AppearanceSettings, flipped: Bool) -> CGPath? {
        if s.borderSegmented == true { return s.stroke(.panel).path(size: size, corners: corners, flipped: flipped) }
        let b = s.borderInsets
        guard max(b.top, b.right, b.bottom, b.left) > 0, size.width > 0, size.height > 0 else { return nil }
        // 下面按 y 向下算，low 是 y 较小的一边
        let low = CGFloat(flipped ? b.top : b.bottom), high = CGFloat(flipped ? b.bottom : b.top)
        let left = CGFloat(b.left), right = CGFloat(b.right)
        let fitted = corners.map { min($0, size.width / 2, size.height / 2) }
        // 从 y 较小的左边起，沿 x、y 增大的方向绕一圈
        let r = flipped ? [fitted.topLeft, fitted.topRight, fitted.bottomRight, fitted.bottomLeft] : [fitted.bottomLeft, fitted.bottomRight, fitted.topRight, fitted.topLeft]
        let path = CGMutablePath()
        add(CGRect(origin: .zero, size: size), corners: r.map { CGSize(width: $0, height: $0) }, to: path)
        let inner = CGRect(x: left, y: low, width: size.width - left - right, height: size.height - low - high)
        guard inner.width > 0, inner.height > 0 else { return path }
        func corner(_ r: CGFloat, _ dx: CGFloat, _ dy: CGFloat) -> CGSize {
            r > dx && r > dy ? CGSize(width: r - dx, height: r - dy) : .zero
        }
        let c = [corner(r[0], left, low), corner(r[1], right, low), corner(r[2], right, high), corner(r[3], left, high)]
        func fit(_ room: CGFloat, _ used: CGFloat) -> CGFloat { used > room ? room / used : 1 }
        let k = min(fit(inner.width, c[0].width + c[1].width), fit(inner.width, c[3].width + c[2].width),
                    fit(inner.height, c[0].height + c[3].height), fit(inner.height, c[1].height + c[2].height))
        add(inner, corners: c.map { CGSize(width: $0.width * k, height: $0.height * k) }, to: path)
        return path
    }

    /// 四个角各有横、竖两个半径的圆角矩形。角的顺序：(minX, minY)、(maxX, minY)、(maxX, maxY)、(minX, maxY)
    private static func add(_ rc: CGRect, corners c: [CGSize], to path: CGMutablePath) {
        let k: CGFloat = 1 - 0.5522847498   // 用三次曲线近似四分之一椭圆
        func turn(to end: CGPoint, corner: CGPoint) {
            let from = path.currentPoint
            path.addCurve(to: end, control1: CGPoint(x: corner.x + (from.x - corner.x) * k, y: corner.y + (from.y - corner.y) * k),
                          control2: CGPoint(x: corner.x + (end.x - corner.x) * k, y: corner.y + (end.y - corner.y) * k))
        }
        path.move(to: CGPoint(x: rc.minX + c[0].width, y: rc.minY))
        path.addLine(to: CGPoint(x: rc.maxX - c[1].width, y: rc.minY))
        turn(to: CGPoint(x: rc.maxX, y: rc.minY + c[1].height), corner: CGPoint(x: rc.maxX, y: rc.minY))
        path.addLine(to: CGPoint(x: rc.maxX, y: rc.maxY - c[2].height))
        turn(to: CGPoint(x: rc.maxX - c[2].width, y: rc.maxY), corner: CGPoint(x: rc.maxX, y: rc.maxY))
        path.addLine(to: CGPoint(x: rc.minX + c[3].width, y: rc.maxY))
        turn(to: CGPoint(x: rc.minX, y: rc.maxY - c[3].height), corner: CGPoint(x: rc.minX, y: rc.maxY))
        path.addLine(to: CGPoint(x: rc.minX, y: rc.minY + c[0].height))
        turn(to: CGPoint(x: rc.minX + c[0].width, y: rc.minY), corner: CGPoint(x: rc.minX, y: rc.minY))
        path.closeSubpath()
    }
}
