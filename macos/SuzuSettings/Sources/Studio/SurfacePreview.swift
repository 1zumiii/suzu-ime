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

    func makeNSView(context: Context) -> ThumbnailView { ThumbnailView() }

    func updateNSView(_ view: ThumbnailView, context: Context) { view.update(self) }

    @MainActor
    final class ThumbnailView: NSView {
        private let holder = SurfaceHolder(settings: AppearanceSettings())
        private var shown: CandidateThumbnail?
        private var presented: CandidateSurface.Presented?
        private static let page = SurfaceHolder.sample([("方寸", nil), ("画廊", nil), ("输入", nil)])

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
            draw()
        }

        private func draw() {
            guard let shown else { return }
            var s = shown.settings
            s.backgroundScroll = false
            s.showPagination = false
            let decorated = s.decorationsEnabled
            // 带场景的缩略图等场景首帧画好再显现，避免先闪出一帧无场景的白底框
            if !s.sceneTheme.isEmpty, holder.surface.sceneResult.theme == nil, !holder.surface.sceneResult.failed {
                holder.isHidden = true
            }
            holder.surface.apply(s, decorations: .init(background: decorated ? shown.background : nil,
                                                       widget: decorated ? shown.widget.map { SkinAnimation(frames: [$0], delays: [0.1]) } : nil,
                                                       frame: decorated ? shown.frame : [:]), userDataDir: shown.userDataDir, draft: shown.draft)
            holder.surface.show(page: Self.page, message: nil, maxWidth: 2000, scale: window?.backingScaleFactor ?? 2)
        }

        override func viewDidChangeBackingProperties() {
            super.viewDidChangeBackingProperties()
            if let now = holder.surface.layoutResult?.scale, let want = window?.backingScaleFactor, now != want { draw() }
        }

        override func layout() {
            super.layout()
            holder.frame = bounds
            arrange()
        }

        private func arrange() {
            guard let presented, bounds.width > 40, bounds.height > 20 else { return }
            var view = CanvasViewport()
            let c = presented.canvas, box = presented.box
            let content = CGRect(x: c.minX, y: box.height - c.maxY, width: c.width, height: c.height)
            // 光影和阴影可以被卡片边缘裁掉，候选框和装饰要完整
            let solid = content.intersection(CGRect(origin: .zero, size: box).insetBy(dx: -60, dy: -48))
            let origin = view.place(in: CGSize(width: bounds.width + 20, height: bounds.height + 24), box: box, content: solid,
                                    backing: Double(window?.backingScaleFactor ?? 2))
            holder.place(origin: CGPoint(x: origin.x - 10, y: origin.y - 12), zoom: view.zoom, frame: presented)
        }
    }
}
