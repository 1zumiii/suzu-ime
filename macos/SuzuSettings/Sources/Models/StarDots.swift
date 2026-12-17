import SwiftUI

struct StarDots: View {
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    @Environment(\.colorScheme) private var scheme

    private static func dot(x: CGFloat, y: CGFloat) -> CGRect {
        CGRect(x: x - 0.9, y: y - 0.9, width: 1.8, height: 1.8)
    }

    static func drawBase(in context: inout GraphicsContext, size: CGSize, dark: Bool) {
        let color = dark
            ? Color(red: 0.73, green: 0.63, blue: 1.0).opacity(0.11)
            : Color(red: 0.45, green: 0.31, blue: 0.85).opacity(0.155)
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
                             : NSColor(srgbRed: 0.46, green: 0.32, blue: 0.93, alpha: 0.20)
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
