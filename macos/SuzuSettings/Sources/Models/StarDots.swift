import SwiftUI

/// Syzygy 联合推理模式底纹（精密星图）：深色紫蓝星图，浅色暖纸钴蓝星图（与官网同步）
struct PleromaMacBackdrop: View {
    @Environment(\.colorScheme) private var scheme

    var body: some View {
        Canvas { ctx, size in
            let w = size.width
            let h = size.height
            let full = CGRect(origin: .zero, size: size)
            let isDark = scheme == .dark

            // 0. 浅色模式下铺一层暖纸底色 #F6F4EF 与极淡暖砂底晕
            if !isDark {
                ctx.fill(
                    Path(full),
                    with: .color(Color(red: 246 / 255.0, green: 244 / 255.0, blue: 239 / 255.0))
                )
                ctx.fill(
                    Path(full),
                    with: .color(Color(red: 214 / 255.0, green: 205 / 255.0, blue: 190 / 255.0).opacity(0.08))
                )
            }

            // 1. 角落弥散微光：深色紫/靛，浅色柔蓝/暖杏/米金
            let topGlow = isDark
                ? Color(red: 0.61, green: 0.48, blue: 0.97).opacity(0.14)
                : Color(red: 122 / 255.0, green: 162 / 255.0, blue: 216 / 255.0).opacity(0.10)
            let bottomGlow = isDark
                ? Color(red: 0.39, green: 0.40, blue: 0.95).opacity(0.11)
                : Color(red: 232 / 255.0, green: 190 / 255.0, blue: 184 / 255.0).opacity(0.11)

            ctx.fill(
                Path(full),
                with: .radialGradient(
                    Gradient(colors: [topGlow, topGlow.opacity(0)]),
                    center: CGPoint(x: w * 0.84, y: h * 0.14),
                    startRadius: 0,
                    endRadius: w * 0.62
                )
            )
            ctx.fill(
                Path(full),
                with: .radialGradient(
                    Gradient(colors: [bottomGlow, bottomGlow.opacity(0)]),
                    center: CGPoint(x: w * (isDark ? 0.14 : 0.16), y: h * (isDark ? 0.88 : 0.84)),
                    startRadius: 0,
                    endRadius: w * (isDark ? 0.56 : 0.58)
                )
            )
            if !isDark {
                let centerGlow = Color(red: 226 / 255.0, green: 214 / 255.0, blue: 186 / 255.0).opacity(0.09)
                ctx.fill(
                    Path(full),
                    with: .radialGradient(
                        Gradient(colors: [centerGlow, centerGlow.opacity(0)]),
                        center: CGPoint(x: w * 0.52, y: h * 0.48),
                        startRadius: 0,
                        endRadius: w * 0.52
                    )
                )
            }

            StarDots.drawBase(in: &ctx, size: size, dark: isDark)

            // 3. 两条克制细扫弧
            let arcColor = isDark
                ? Color(red: 0.73, green: 0.63, blue: 1.0)
                : Color(red: 132 / 255.0, green: 154 / 255.0, blue: 186 / 255.0)
            let arcs: [(CGPoint, CGFloat, Double, CGFloat)] = [
                (CGPoint(x: w * 0.86, y: h * 0.14), w * 0.50, isDark ? 0.18 : 0.15, 1.0),
                (CGPoint(x: w * 0.05, y: h * 0.95), w * 0.58, isDark ? 0.13 : 0.12, 1.0),
            ]
            for (c, r, alpha, lw) in arcs {
                let rect = CGRect(x: c.x - r, y: c.y - r, width: r * 2, height: r * 2)
                ctx.stroke(Path(ellipseIn: rect), with: .color(arcColor.opacity(alpha)), lineWidth: lw)
            }
        }
        .overlay { StarDots() }
    }
}

struct StarDots: View {
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    @Environment(\.colorScheme) private var scheme

    private static func dot(x: CGFloat, y: CGFloat) -> CGRect {
        CGRect(x: x - 0.9, y: y - 0.9, width: 1.8, height: 1.8)
    }

    static func drawBase(in context: inout GraphicsContext, size: CGSize, dark: Bool) {
        let color = dark
            ? Color(red: 0.73, green: 0.63, blue: 1.0).opacity(0.11)
            : Color(red: 116 / 255.0, green: 108 / 255.0, blue: 98 / 255.0).opacity(0.11)
        var dots = Path()
        for x in stride(from: DotWipe.offset, to: size.width, by: DotWipe.step) {
            for y in stride(from: DotWipe.offset, to: size.height, by: DotWipe.step) {
                dots.addEllipse(in: dot(x: x, y: y))
            }
        }
        context.fill(dots, with: .color(color))
    }

    var body: some View {
        if !reduceMotion {
            BreathingStars(dark: scheme == .dark)
                .allowsHitTesting(false)
                .accessibilityHidden(true)
        }
    }
}

/// 每 5×5 格一颗星。在亮度降到零时换位置，整段循环由合成器播放。
struct BreathingStars: NSViewRepresentable {
    let dark: Bool

    func makeNSView(context: Context) -> Field { Field() }
    func updateNSView(_ view: Field, context: Context) {
        if view.dark != dark { view.dark = dark }
    }

    final class Field: NSView {
        override var isFlipped: Bool { true }
        var dark = false { didSet { needsLayout = true } }
        private var stars: [Cell: CALayer] = [:]
        private struct Cell: Hashable {
            let x, y: CGFloat
        }

        override init(frame: NSRect) {
            super.init(frame: frame)
            wantsLayer = true
            layer?.masksToBounds = true
        }

        required init?(coder: NSCoder) { nil }
        override func hitTest(_ point: NSPoint) -> NSView? { nil }

        override func layout() {
            super.layout()
            guard let layer else { return }
            let color = dark ? NSColor(srgbRed: 0.81, green: 0.73, blue: 1, alpha: 0.28)
                             : NSColor(srgbRed: 79 / 255.0, green: 128 / 255.0, blue: 207 / 255.0, alpha: 0.22)
            let pitch = DotWipe.step * 5
            CATransaction.begin()
            CATransaction.setDisableActions(true)
            defer { CATransaction.commit() }
            for (key, star) in stars where key.x >= bounds.width || key.y >= bounds.height {
                star.removeFromSuperlayer()
                stars[key] = nil
            }
            for x in stride(from: DotWipe.offset, to: bounds.width, by: pitch) {
                for y in stride(from: DotWipe.offset, to: bounds.height, by: pitch) {
                    let key = Cell(x: x, y: y)
                    if stars[key] == nil {
                        let star = makeStar(x: x, y: y)
                        layer.addSublayer(star)
                        stars[key] = star
                    }
                    stars[key]?.backgroundColor = color.cgColor
                }
            }
        }

        private func makeStar(x: CGFloat, y: CGFloat) -> CALayer {
            let star = CALayer()
            star.bounds = CGRect(x: 0, y: 0, width: 1.8, height: 1.8)
            star.cornerRadius = 0.9
            let period = 3.2
            let start = CACurrentMediaTime() - Double.random(in: 0..<period)
            let pulse = CABasicAnimation(keyPath: "opacity")
            pulse.fromValue = 0
            pulse.toValue = 1
            pulse.autoreverses = true
            pulse.duration = period / 2
            pulse.timingFunction = CAMediaTimingFunction(name: .easeInEaseOut)
            pulse.beginTime = start
            pulse.repeatCount = .infinity
            star.add(pulse, forKey: "pulse")

            let jump = CAKeyframeAnimation(keyPath: "position")
            jump.values = (0..<25).shuffled().map { index in
                NSValue(point: CGPoint(x: x + CGFloat(index % 5) * DotWipe.step,
                                       y: y + CGFloat(index / 5) * DotWipe.step))
            }
            jump.calculationMode = .discrete
            jump.duration = period * 25
            jump.beginTime = start
            jump.repeatCount = .infinity
            star.add(jump, forKey: "jump")
            return star
        }
    }
}
