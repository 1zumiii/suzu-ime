import SwiftUI

/// 新功能介绍的头图：同一个场景画两份，左半边不开光线追踪，右半边全开，分割线正好从晶体中间穿过。
/// 两份都由渲染引擎现画，像打字时那样轮流换选。场景在 Resources/Phanes/scenes，两个文件只差光追、泛光、粒子等几项
struct PhanesShowcase: View {
    var body: some View {
        GeometryReader { g in
            ZStack {
                Color(red: 0.055, green: 0.055, blue: 0.08)
                HStack(spacing: 0) {
                    Color.white.opacity(0.03)
                    RadialGradient(colors: [SyzygyTheme.accent.opacity(0.34), .clear], center: .init(x: 0, y: 0.42), startRadius: 0, endRadius: g.size.width * 0.55)
                }
                SplitStage()
                // 在标题上方收住，不穿过标题
                LinearGradient(stops: [.init(color: .clear, location: 0), .init(color: .white.opacity(0.9), location: 0.2), .init(color: .white.opacity(0.9), location: 0.5), .init(color: .clear, location: 0.7)],
                               startPoint: .top, endPoint: .bottom)
                    .frame(width: 1.5)
                    .shadow(color: SyzygyTheme.accent, radius: 6)
                HStack(spacing: 28) {
                    tag("RT OFF").foregroundStyle(.white.opacity(0.5)).frame(maxWidth: .infinity, alignment: .trailing)
                    tag("RT ON").foregroundStyle(.white).shadow(color: SyzygyTheme.accent, radius: 8).frame(maxWidth: .infinity, alignment: .leading)
                }
                .frame(maxHeight: .infinity, alignment: .top)
                .padding(.top, 16)
            }
        }
        .accessibilityHidden(true)
    }

    private func tag(_ text: String) -> some View {
        Text(verbatim: text).font(.system(size: 13, weight: .heavy, design: .monospaced)).kerning(1.5)
    }
}

private struct SplitStage: NSViewRepresentable {
    func makeNSView(context: Context) -> Stage { Stage() }
    func updateNSView(_ view: Stage, context: Context) {}
    static func dismantleNSView(_ view: Stage, coordinator: ()) { view.stop() }

    @MainActor
    final class Stage: NSView {
        private static let zoom: CGFloat = 1.3
        private static let words: [(String, String?)] = [("方寸", nil), ("绘境", nil), ("输入", nil)]
        private let halves: [SurfaceHolder]
        private var shown: [CandidateSurface.Presented?] = [nil, nil]
        private var turns: Task<Void, Never>?
        private var highlighted = 0

        init() {
            let folder = (Bundle.main.resourceURL ?? Bundle.main.bundleURL).appendingPathComponent("Phanes", isDirectory: true)
            let still = CalmMotion.holdsStill()
            halves = ["rt-off", "rt-on"].map { id in
                var s = AppearanceSettings()
                s.sceneTheme = id
                let holder = SurfaceHolder(settings: s)
                holder.surface.zoom = Self.zoom
                holder.surface.animates = !still
                holder.surface.apply(s, decorations: .init(), userDataDir: folder)
                holder.isHidden = true
                return holder
            }
            super.init(frame: .zero)
            wantsLayer = true
            halves[1].surface.allowsExtended = true
            for (i, half) in halves.enumerated() {
                addSubview(half)
                half.surface.onPresent = { [weak self] in self?.present($0, half: i) }
            }
            guard !still else { return }
            turns = Task { [weak self] in
                while true {
                    try? await Task.sleep(for: .milliseconds(1300))
                    guard !Task.isCancelled, let self else { return }
                    self.highlighted = (self.highlighted + 1) % Self.words.count
                    self.draw()
                }
            }
        }

        required init?(coder: NSCoder) { nil }
        override func hitTest(_ point: NSPoint) -> NSView? { nil }

        func stop() {
            turns?.cancel()
            for half in halves { half.surface.animates = false }
        }

        private func draw() {
            for half in halves {
                half.surface.show(page: SurfaceHolder.sample(Self.words, highlighted: highlighted), message: nil, maxWidth: 4000, scale: window?.backingScaleFactor ?? 2)
            }
        }

        override func viewDidMoveToWindow() {
            super.viewDidMoveToWindow()
            if window != nil { draw() }
        }

        override func viewDidChangeBackingProperties() {
            super.viewDidChangeBackingProperties()
            if window != nil { draw() }
        }

        override func layout() {
            super.layout()
            let middle = (bounds.width / 2).rounded()
            halves[0].frame = CGRect(x: 0, y: 0, width: middle, height: bounds.height)
            halves[1].frame = CGRect(x: middle, y: 0, width: bounds.width - middle, height: bounds.height)
            for i in 0..<2 { arrange(i) }
        }

        /// 场景没读好时先不露面，免得闪出没有场景的白底候选框
        private func present(_ frame: CandidateSurface.Presented, half i: Int) {
            guard frame.usesScene else { return }
            shown[i] = frame
            halves[i].isHidden = false
            arrange(i)
        }

        private func arrange(_ i: Int) {
            guard let frame = shown[i], bounds.width > 0 else { return }
            let width = frame.box.width * Self.zoom, height = frame.box.height * Self.zoom
            let x = bounds.width / 2 - width / 2, y = bounds.height * 0.45 - height / 2
            halves[i].place(origin: CGPoint(x: (x - halves[i].frame.minX).rounded(), y: y.rounded()), zoom: Self.zoom, frame: frame)
        }
    }
}
