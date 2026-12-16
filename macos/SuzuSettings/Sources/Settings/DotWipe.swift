import SwiftUI

// NSWindow 的标题栏在 contentView 上方。仅在切换期间把画布挂到二者的共同父视图。
struct WindowDotWipe: NSViewRepresentable {
    let wipe: DotWipe
    let origin: CGPoint

    func makeNSView(context: Context) -> Mount { Mount() }

    func updateNSView(_ view: Mount, context: Context) {
        view.overlay = self
        view.refresh()
    }

    static func dismantleNSView(_ view: Mount, coordinator: ()) {
        view.detach()
    }

    final class Mount: NSView {
        override var isFlipped: Bool { true }
        var overlay: WindowDotWipe?
        private var host: PaintView?

        override func viewDidMoveToWindow() {
            super.viewDidMoveToWindow()
            refresh()
        }

        override func layout() {
            super.layout()
            refresh()
        }

        func detach() {
            host?.removeFromSuperview()
            host = nil
        }

        func refresh() {
            guard let frameView = window?.contentView?.superview, let overlay else {
                detach()
                return
            }
            let point = convert(overlay.origin, to: frameView)
            let origin = CGPoint(x: point.x - frameView.bounds.minX,
                                 y: frameView.isFlipped ? point.y - frameView.bounds.minY : frameView.bounds.maxY - point.y)
            let layer = AnyView(overlay.wipe.layer(origin: origin).ignoresSafeArea().accessibilityHidden(true))
            if let host, host.superview === frameView {
                host.rootView = layer
                return
            }
            detach()
            let paint = PaintView(rootView: layer)
            paint.sizingOptions = []
            paint.frame = frameView.bounds
            paint.autoresizingMask = [.width, .height]
            frameView.addSubview(paint, positioned: .above, relativeTo: nil)
            host = paint
        }
    }

    private final class PaintView: NSHostingView<AnyView> {
        override func hitTest(_ point: NSPoint) -> NSView? { nil }
    }
}

// 星图在详情栏内，擦除层覆盖整个窗口。用实际布局换算点阵原点。
struct BackdropOrigin: PreferenceKey {
    static var defaultValue: Anchor<CGPoint>? { nil }
    static func reduce(value: inout Anchor<CGPoint>?, nextValue: () -> Anchor<CGPoint>?) {
        value = nextValue() ?? value
    }
}

struct DotWipe {
    static let seconds = 0.43
    static let sweep = Duration.seconds(seconds)
    static let step: CGFloat = 18
    static let offset: CGFloat = 10
    private static let levels = 14
    let dark: Bool
    let revealing: Bool
    private let start = CACurrentMediaTime()

    init(dark: Bool, revealing: Bool = false) {
        self.dark = dark
        self.revealing = revealing
    }

    func layer(origin: CGPoint) -> some View {
        let fill = dark
            ? Color(red: 28/255, green: 26/255, blue: 38/255)
            : Color(red: 245/255, green: 242/255, blue: 252/255)
        return TimelineView(.animation) { _ in
            let progress = (CACurrentMediaTime() - start) / Self.seconds
            Canvas { context, size in
                context.fill(path(size: size, origin: origin, progress: progress), with: .color(fill))
            }
        }
    }

    private func smooth(_ t: CGFloat) -> CGFloat {
        let p = min(1, max(0, t))
        return p * p * (3 - 2 * p)
    }

    func path(size: CGSize, origin: CGPoint, progress: CGFloat) -> Path {
        let (w, h) = (size.width, size.height)
        guard w > 0, h > 0 else { return Path() }
        let spread = 0.45
        let front = smooth(progress) * (1 + spread)
        let step = Self.step
        let half = step / 2
        // 从与窗口相交的第一格起画，边缘也要能完全盖住。
        func firstCenter(_ base: CGFloat) -> CGFloat {
            let center = base + Self.offset
            return center - floor((center + half) / step) * step
        }
        let top = firstCenter(origin.y)
        var path = Path()
        for x in stride(from: firstCenter(origin.x), to: w + half, by: step) {
            let p = (front - min(1, max(0, x / w))) / spread
            let level = (smooth(revealing ? 1 - p : p) * CGFloat(Self.levels)).rounded(.toNearestOrEven)
            guard level > 0 else { continue }
            if level == CGFloat(Self.levels) {
                path.addRect(CGRect(x: x - half, y: 0, width: step, height: h))
                continue
            }
            let r = (step * sqrt(0.5) + 0.6) * level / CGFloat(Self.levels)
            for y in stride(from: top, to: h + half, by: step) {
                path.addEllipse(in: CGRect(x: x - r, y: y - r, width: 2 * r, height: 2 * r))
            }
        }
        return path
    }
}
