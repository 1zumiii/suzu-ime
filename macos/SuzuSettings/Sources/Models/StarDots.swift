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
            let dark = scheme == .dark
            let color = dark ? Color(red: 0.81, green: 0.73, blue: 1)
                             : Color(red: 0.46, green: 0.32, blue: 0.93)
            // 静态星图不随时间重画。每 5×5 格随机点亮一个点，各区错开呼吸。
            TimelineView(.animation(minimumInterval: 1.0 / 15)) { timeline in
                let time = timeline.date.timeIntervalSinceReferenceDate / 3.2
                Canvas { context, size in
                    let pitch = DotWipe.step * 5
                    for x in stride(from: DotWipe.offset, to: size.width, by: pitch) {
                        for y in stride(from: DotWipe.offset, to: size.height, by: pitch) {
                            var seed = Hasher()
                            seed.combine(x)
                            seed.combine(y)
                            let phase = time + Double(seed.finalize() & 1023) / 1024
                            seed.combine(Int(phase))
                            let index = Int(seed.finalize().magnitude % 25)
                            let px = x + CGFloat(index % 5) * DotWipe.step
                            let py = y + CGFloat(index / 5) * DotWipe.step
                            let pulse = 0.5 - 0.5 * cos(2 * .pi * phase)
                            let alpha = pulse * (dark ? 0.28 : 0.20)
                            context.fill(Path(ellipseIn: Self.dot(x: px, y: py)), with: .color(color.opacity(alpha)))
                        }
                    }
                }
            }
            .allowsHitTesting(false)
            .accessibilityHidden(true)
        }
    }
}
