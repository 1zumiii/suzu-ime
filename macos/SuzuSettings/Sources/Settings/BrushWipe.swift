import AppKit
import SwiftUI

/// 进出绘境的过场：一把和窗口一样高的排刷蘸着几种主题色沿弧线刷过去，换好页面后，颜料一缕缕抽走。
/// 换页时主线程要停一下，动画都交给 Core Animation，在系统那边照常播放
struct BrushSweep: Equatable {
    let dark: Bool
    /// 返回时从右往左刷
    var back = false
    var leaves = false

    // 返回时快一些
    var covering: Double { back ? 0.58 : 0.74 }
    var leaving: Double { back ? 0.46 : 0.6 }
}

/// 与 WindowDotWipe 一样，挂在标题栏和内容共同的父视图上，才能盖住整个窗口
struct WindowBrush: NSViewRepresentable {
    let sweep: BrushSweep

    func makeNSView(context: Context) -> Mount { Mount() }
    func updateNSView(_ view: Mount, context: Context) {
        view.sweep = sweep
        view.refresh()
    }
    static func dismantleNSView(_ view: Mount, coordinator: ()) { view.brush?.removeFromSuperview() }

    final class Mount: NSView {
        var sweep: BrushSweep?
        fileprivate var brush: BrushView?

        override func viewDidMoveToWindow() {
            super.viewDidMoveToWindow()
            refresh()
        }

        func refresh() {
            guard let sweep, let frameView = window?.contentView?.superview else { return }
            if brush == nil {
                let view = BrushView(frame: frameView.bounds, sweep: sweep)
                view.autoresizingMask = [.width, .height]
                frameView.addSubview(view, positioned: .above, relativeTo: nil)
                view.cover()
                brush = view
            }
            if sweep.leaves { brush?.leave() }
        }
    }
}

final class BrushView: NSView {
    /// 一缕颜料。几缕同色的并成一条色带
    struct Strand {
        let layer: CAShapeLayer
        let delay: Double      // 抽走时晚多久，占整段的几分之几
    }
    private(set) var strands: [Strand] = []
    private(set) var arm = CALayer()     // 刷子，绕弧线的圆心转
    private(set) var turn = (from: 0.0, to: 0.0)
    private let sweep: BrushSweep
    private var left = false

    static let coverCurve = CAMediaTimingFunction(controlPoints: 0.3, 0.3, 0.65, 0.95)
    static let leaveCurve = CAMediaTimingFunction(controlPoints: 0.45, 0.05, 0.55, 0.95)
    private static let strandWidth = 9.0
    private static let bandStrands = [13, 8, 15, 11, 7, 14, 9, 12, 10, 13]     // 每条色带几缕，宽窄错开

    init(frame: NSRect, sweep: BrushSweep) {
        self.sweep = sweep
        super.init(frame: frame)
        wantsLayer = true
        layer?.masksToBounds = true
        setAccessibilityHidden(true)
        build(dark: sweep.dark, back: sweep.back)
    }

    required init?(coder: NSCoder) { nil }
    override func hitTest(_ point: NSPoint) -> NSView? { nil }

    private static func bands(_ dark: Bool) -> [NSColor] {
        let hex: [UInt32] = dark
            ? [0x3A2A78, 0x613BC7, 0x9B7BF7, 0xC89EFF, 0xF5CF87, 0x6F4BD8, 0x6FB8F2, 0x4A35A0, 0x9B7BF7, 0x2C2159]
            : [0x3D6CB8, 0x4F80CF, 0x8FB4EC, 0xF3E3C3, 0xF2B980, 0x6E9BE0, 0xA9D3E8, 0x4F80CF, 0xC9D9F5, 0x3D6CB8]
        return hex.map { NSColor(srgbRed: Double($0 >> 16 & 255) / 255, green: Double($0 >> 8 & 255) / 255, blue: Double($0 & 255) / 255, alpha: 1) }
    }

    /// 每次都一样的零散值，0 到 1
    private static func scatter(_ i: Int, _ salt: Double) -> Double {
        let v = sin(Double(i) * 12.9898 + salt * 78.233) * 43758.5453
        return v - v.rounded(.down)
    }

    private func build(dark: Bool, back: Bool) {
        let w = bounds.width, h = bounds.height
        guard w > 0, h > 0, let root = layer else { return }
        let stage = CALayer()
        stage.frame = bounds
        if back { stage.transform = CATransform3DMakeScale(-1, 1, 1) }
        root.addSublayer(stage)

        // 圆心在窗口下方很远处，刷过去是一道平缓的弧
        let depth = max(w * 1.5, h), pivot = CGPoint(x: w / 2, y: -depth)
        let inner = depth - 24, outer = hypot(w / 2, h + depth) + 24
        let edge = atan(w / 2 / depth)
        turn = (edge + 360 / depth, -edge - 90 / depth)       // 起点让伸在前面的刷柄也在窗口外
        let colors = Self.bands(dark)
        let count = Int(((outer - inner) / Self.strandWidth).rounded(.up))

        var bands: [Int] = []
        while bands.count < count {
            let b = (bands.last ?? -1) + 1
            bands += Array(repeating: b, count: Self.bandStrands[b % Self.bandStrands.count])
        }

        for i in 0..<count {
            let r = inner + (Double(i) + 0.5) * Self.strandWidth, band = bands[i]
            let lag = (Self.scatter(i, 1) * 22 - 16) / r      // 边缘参差，又都藏在刷毛底下
            let path = CGMutablePath()
            path.addArc(center: pivot, radius: r, startAngle: .pi / 2 + turn.from + lag, endAngle: .pi / 2 + turn.to + lag * 0.5, clockwise: true)
            let shade = (Self.scatter(i, 2) - 0.5) * 0.22
            let base = colors[band % colors.count]
            let s = CAShapeLayer()
            s.path = path
            s.fillColor = nil
            s.lineWidth = Self.strandWidth + 1.5
            s.lineCap = .round
            s.strokeColor = (shade > 0 ? base.blended(withFraction: shade, of: .white) : base.blended(withFraction: -shade, of: .black))?.cgColor
            stage.addSublayer(s)
            strands.append(.init(layer: s, delay: Self.scatter(band, 3) * 0.24 + Self.scatter(i, 4) * 0.06))
        }

        arm.position = pivot
        stage.addSublayer(arm)
        buildBrush(inner: inner, outer: outer, colors: colors, bands: bands, dark: dark)
    }

    /// 刷子立在圆心正上方：y 是到圆心的距离，x 正方向是前进的方向
    private func buildBrush(inner: Double, outer: Double, colors: [NSColor], bands: [Int], dark: Bool) {
        let length = outer - inner, mid = inner + length * 0.46
        func gradient(_ rect: CGRect, _ colors: [NSColor], _ stops: [NSNumber]? = nil) -> CAGradientLayer {
            let g = CAGradientLayer()
            g.frame = rect
            g.colors = colors.map(\.cgColor)
            g.locations = stops
            (g.startPoint, g.endPoint) = (CGPoint(x: 0, y: 0.5), CGPoint(x: 1, y: 0.5))
            return g
        }
        let wood = dark ? NSColor(srgbRed: 0.20, green: 0.14, blue: 0.33, alpha: 1) : NSColor(srgbRed: 0.72, green: 0.49, blue: 0.31, alpha: 1)
        let woodLit = wood.blended(withFraction: 0.22, of: .white) ?? wood, woodDim = wood.blended(withFraction: 0.35, of: .black) ?? wood
        let gold = NSColor(srgbRed: 0.90, green: 0.73, blue: 0.42, alpha: 1)
        let goldLit = NSColor(srgbRed: 1, green: 0.93, blue: 0.74, alpha: 1), goldDim = NSColor(srgbRed: 0.60, green: 0.44, blue: 0.20, alpha: 1)

        let shadow = CALayer()
        shadow.shadowPath = CGPath(rect: CGRect(x: -6, y: inner, width: 150, height: length), transform: nil)
        (shadow.shadowOpacity, shadow.shadowRadius, shadow.shadowOffset) = (0.45, 22, CGSize(width: 6, height: -8))
        arm.addSublayer(shadow)

        // 刷毛：根部是毛色，毛尖是蘸的颜料
        let hair = CALayer(), tips = CGMutablePath()
        let hairColor = NSColor(srgbRed: 0.93, green: 0.87, blue: 0.77, alpha: 1)
        hair.frame = CGRect(x: -44, y: inner, width: 100, height: length)
        tips.move(to: CGPoint(x: 100, y: 0))
        for i in 0...Int(length / 5) {
            tips.addLine(to: CGPoint(x: Self.scatter(i, 5) * 26 + (i % 2 == 0 ? 0 : 12), y: Double(i) * 5))
        }
        tips.addLine(to: CGPoint(x: 100, y: length))
        tips.closeSubpath()
        for b in Set(bands) {
            let c = colors[b % colors.count], first = bands.firstIndex(of: b)!, last = bands.lastIndex(of: b)!
            hair.addSublayer(gradient(CGRect(x: 0, y: Double(first) * Self.strandWidth, width: 100, height: Double(last - first + 1) * Self.strandWidth + 0.5),
                                      [c, c, hairColor, hairColor.blended(withFraction: 0.3, of: .black) ?? hairColor], [0, 0.45, 0.8, 1]))
        }
        let lines = CAShapeLayer(), strokes = CGMutablePath()
        for i in 0..<Int(length / 7) {
            let y = Double(i) * 7 + Self.scatter(i, 6) * 5
            strokes.move(to: CGPoint(x: 100, y: y))
            strokes.addLine(to: CGPoint(x: 20 + Self.scatter(i, 7) * 30, y: y + (Self.scatter(i, 8) - 0.5) * 5))
        }
        lines.path = strokes
        (lines.strokeColor, lines.lineWidth) = (NSColor.black.withAlphaComponent(0.16).cgColor, 1)
        hair.addSublayer(lines)
        let mask = CAShapeLayer()
        mask.path = tips
        hair.mask = mask
        arm.addSublayer(hair)

        // 刷柄、木托、金属箍
        let handle = gradient(CGRect(x: 120, y: mid - 42, width: 210, height: 84), [woodDim, wood, woodLit])
        (handle.startPoint, handle.endPoint) = (CGPoint(x: 0.5, y: 0), CGPoint(x: 0.5, y: 1))
        handle.cornerRadius = 40
        arm.addSublayer(handle)
        let body = gradient(CGRect(x: 88, y: inner, width: 56, height: length), [woodDim, woodLit, wood, woodDim], [0, 0.25, 0.7, 1])
        body.cornerRadius = 14
        arm.addSublayer(body)
        arm.addSublayer(gradient(CGRect(x: 52, y: inner, width: 46, height: length), [goldDim, gold, goldLit, gold, goldDim], [0, 0.2, 0.42, 0.7, 1]))
        for x in [60.0, 89] {
            let groove = CALayer()
            groove.frame = CGRect(x: x, y: inner, width: 1.5, height: length)
            groove.backgroundColor = goldDim.withAlphaComponent(0.7).cgColor
            arm.addSublayer(groove)
        }
    }

    func cover() {
        let turning = CABasicAnimation(keyPath: "transform.rotation.z")
        (turning.fromValue, turning.toValue) = (turn.from, turn.to)
        play(turning, on: arm, for: sweep.covering, curve: Self.coverCurve)
        arm.transform = CATransform3DMakeRotation(turn.to, 0, 0, 1)
        for s in strands {
            let paint = CABasicAnimation(keyPath: "strokeEnd")
            (paint.fromValue, paint.toValue) = (0, 1)
            play(paint, on: s.layer, for: sweep.covering, curve: Self.coverCurve)
        }
    }

    /// 窗口左边缘在整道弧上的位置，抽走时从这里开始，不在窗口外空转
    var entry: Double { (360 / (360 + 90 + 2 * atan(bounds.width / 2 / max(bounds.width * 1.5, bounds.height)) * max(bounds.width * 1.5, bounds.height))) * 0.8 }

    func leave() {
        guard !left else { return }
        left = true
        let total = sweep.leaving
        for s in strands {
            let pull = CABasicAnimation(keyPath: "strokeStart")
            (pull.fromValue, pull.toValue) = (entry, 1)
            play(pull, on: s.layer, for: total * 0.7, after: total * s.delay, curve: Self.leaveCurve)
            CATransaction.begin()
            CATransaction.setDisableActions(true)
            s.layer.strokeStart = 1
            CATransaction.commit()
        }
    }

    private func play(_ a: CABasicAnimation, on layer: CALayer, for seconds: Double, after delay: Double = 0, curve: CAMediaTimingFunction) {
        a.duration = seconds
        a.timingFunction = curve
        a.beginTime = layer.convertTime(CACurrentMediaTime(), from: nil) + delay
        a.fillMode = .both
        layer.add(a, forKey: a.keyPath)
    }
}
