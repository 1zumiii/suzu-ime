import SwiftUI

/// 装着一个画好的候选框，按任意倍数和位置显示
@MainActor
final class SurfaceHolder: NSView {
    let surface: CandidateSurface

    init(settings: AppearanceSettings) {
        surface = CandidateSurface(settings: settings)
        super.init(frame: .zero)
        wantsLayer = true
        layer?.masksToBounds = true
        surface.smoothScaling = true
        surface.setAccessibilityHidden(true)
        addSubview(surface)
    }

    required init?(coder: NSCoder) { nil }

    override func hitTest(_ point: NSPoint) -> NSView? { nil }

    /// 预览用的示例候选
    static func sample(_ texts: [(String, String?)], highlighted: Int = 0) -> CandidatePage {
        CandidatePage(rows: texts.map { .init(text: $0.0, comment: $0.1, label: nil) }, highlighted: highlighted, number: 0, last: false)
    }

    /// 让候选框左上角落在 origin（y 向下），整体放大 zoom 倍
    func place(origin: CGPoint, zoom: CGFloat, frame: CandidateSurface.Presented) {
        guard let layer else { return }
        CATransaction.begin()
        CATransaction.setDisableActions(true)
        surface.frame = frame.canvas
        // 候选框左下角在 (0, 0)，缩放绕图层的锚点进行，平移量要把锚点的偏移补回来
        let anchor = CGPoint(x: bounds.width * layer.anchorPoint.x, y: bounds.height * layer.anchorPoint.y)
        var m = CATransform3DMakeScale(zoom, zoom, 1)
        m.m41 = origin.x + (zoom - 1) * anchor.x
        m.m42 = bounds.height - origin.y - frame.box.height * zoom + (zoom - 1) * anchor.y
        layer.sublayerTransform = m
        CATransaction.commit()
    }
}

/// 卡片里的候选框缩略图，和候选窗用同一套绘制，放不下时整体缩小
struct CandidateThumbnail: NSViewRepresentable {
    let settings: AppearanceSettings
    var background: CGImage?
    var widget: CGImage?
    var frame: SkinFrame.Pieces = [:]
    let userDataDir: URL
    /// 正在编辑、还没写进文件的场景
    var draft: Data?
    /// 平时只画一帧，为真时像打字时那样动起来
    var playing = false

    func makeNSView(context: Context) -> ThumbnailView { ThumbnailView() }

    func updateNSView(_ view: ThumbnailView, context: Context) {
        view.update(self)
        view.play(playing)
    }

    static func dismantleNSView(_ view: ThumbnailView, coordinator: ()) { view.play(false) }

    @MainActor
    final class ThumbnailView: NSView {
        private let holder = SurfaceHolder(settings: AppearanceSettings())
        private var shown: CandidateThumbnail?
        private var presented: CandidateSurface.Presented?
        private static let words: [(String, String?)] = [("方寸", nil), ("画廊", nil), ("输入", nil)]
        private var show: Task<Void, Never>?
        /// 动起来以后位置和大小不再变，换选时候选框不会跟着晃
        private var settled: (origin: CGPoint, zoom: CGFloat)?
        private(set) var highlighted = 0
        var isPlaying: Bool { holder.surface.animates }

        init() {
            super.init(frame: .zero)
            wantsLayer = true
            addSubview(holder)
            holder.surface.animates = false
            holder.surface.onPresent = { [weak self] frame in
                guard let self else { return }
                self.presented = frame
                let ready = self.shown?.settings.sceneTheme.isEmpty != false || frame.usesScene || self.holder.surface.sceneResult.failed
                if ready {
                    self.holder.isHidden = false
                    self.arrange()
                }
            }
            holder.surface.onSceneChange = { [weak self] result in
                guard let self, result.failed, result.theme == nil else { return }
                self.holder.isHidden = false
                self.arrange()
            }
        }

        required init?(coder: NSCoder) { nil }
        override func hitTest(_ point: NSPoint) -> NSView? { nil }

        func update(_ next: CandidateThumbnail) {
            if let shown, shown.settings == next.settings, shown.draft == next.draft, shown.userDataDir == next.userDataDir, shown.background === next.background,
               shown.widget === next.widget, shown.frame.mapValues(ObjectIdentifier.init) == next.frame.mapValues(ObjectIdentifier.init) { return }
            shown = next
            settled = nil
            draw()
        }

        /// 停一小会儿才开始，鼠标只是路过时不动。系统或用户要求减少动态时一直是静止的
        func play(_ on: Bool) {
            guard on != (show != nil) else { return }
            show?.cancel()
            show = nil
            guard on else {
                guard isPlaying else { return }
                holder.surface.animates = false
                highlighted = 0
                return draw()
            }
            guard !CalmMotion.holdsStill() else { return }
            show = Task { [weak self] in
                try? await Task.sleep(for: .milliseconds(180))
                guard !Task.isCancelled else { return }
                self?.holder.surface.animates = true
                self?.draw()
                while !Task.isCancelled {
                    try? await Task.sleep(for: .milliseconds(1100))
                    guard !Task.isCancelled, let self else { return }
                    self.highlighted = (self.highlighted + 1) % Self.words.count
                    self.present()
                }
            }
        }

        private func present() {
            holder.surface.show(page: SurfaceHolder.sample(Self.words, highlighted: highlighted), message: nil, maxWidth: 2000, scale: window?.backingScaleFactor ?? 2)
        }

        private func draw() {
            guard let shown else { return }
            var s = shown.settings
            let playing = isPlaying
            if !playing { s.backgroundScroll = false }
            let decorated = s.decorationsEnabled
            // 带场景的缩略图等场景首帧画好再显现，避免先闪出一帧无场景的白底框
            if !s.sceneTheme.isEmpty, holder.surface.sceneResult.theme == nil, !holder.surface.sceneResult.failed {
                holder.isHidden = true
            }
            holder.surface.apply(s, decorations: playing && decorated ? .init(s, in: shown.userDataDir) : .init(background: decorated ? shown.background : nil,
                                                       widget: decorated ? shown.widget.map { SkinAnimation(frames: [$0], delays: [0.1]) } : nil,
                                                       frame: decorated ? shown.frame : [:]), userDataDir: shown.userDataDir, draft: shown.draft)
            present()
        }

        override func viewDidChangeBackingProperties() {
            super.viewDidChangeBackingProperties()
            if let now = holder.surface.layoutResult?.scale, let want = window?.backingScaleFactor, now != want { draw() }
        }

        override func layout() {
            super.layout()
            if holder.frame != bounds { settled = nil }
            holder.frame = bounds
            arrange()
        }

        private func arrange() {
            guard let presented, bounds.width > 40, bounds.height > 20 else { return }
            if isPlaying, let settled { return holder.place(origin: settled.origin, zoom: settled.zoom, frame: presented) }
            var view = CanvasViewport()
            let c = presented.canvas, box = presented.box
            let content = CGRect(x: c.minX, y: box.height - c.maxY, width: c.width, height: c.height)
            // 光影和阴影可以被卡片边缘裁掉，候选框和装饰要完整
            let solid = content.intersection(CGRect(origin: .zero, size: box).insetBy(dx: -60, dy: -48))
            let origin = view.place(in: CGSize(width: bounds.width + 20, height: bounds.height + 24), box: box, content: solid,
                                    backing: Double(window?.backingScaleFactor ?? 2))
            settled = (CGPoint(x: origin.x - 10, y: origin.y - 12), view.zoom)
            holder.place(origin: CGPoint(x: origin.x - 10, y: origin.y - 12), zoom: view.zoom, frame: presented)
        }
    }
}
