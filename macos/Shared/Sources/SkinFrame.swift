import AppKit
import QuartzCore

/// 边缘装饰绕候选框向外绘制。只扩大透明画布，不参与文字和背景布局。
enum SkinFrame {
    typealias Pieces = [FramePiece: CGImage]

    struct Style: Equatable {
        let parts: [FramePiece: FramePart]

        init(_ s: AppearanceSettings) {
            parts = Dictionary(uniqueKeysWithValues: FramePiece.allCases.map { ($0, s.part($0)) })
        }

        /// 固定内沿，四角的内顶点对准候选框顶点。偏移方向与挂件一致。
        func rect(_ piece: FramePiece, image: CGImage, box: CGRect) -> CGRect {
            let part = parts[piece]!
            let w = CGFloat(image.width) * part.scale, h = CGFloat(image.height) * part.scale
            let x = box.minX, y = box.minY, r = box.maxX, t = box.maxY
            let rect: CGRect
            switch piece {
            case .topLeft: rect = CGRect(x: x - w, y: t, width: w, height: h)
            case .top: rect = CGRect(x: x, y: t, width: box.width, height: h)
            case .topRight: rect = CGRect(x: r, y: t, width: w, height: h)
            case .left: rect = CGRect(x: x - w, y: y, width: w, height: box.height)
            case .right: rect = CGRect(x: r, y: y, width: w, height: box.height)
            case .bottomLeft: rect = CGRect(x: x - w, y: y - h, width: w, height: h)
            case .bottom: rect = CGRect(x: x, y: y - h, width: box.width, height: h)
            case .bottomRight: rect = CGRect(x: r, y: y - h, width: w, height: h)
            }
            return rect.offsetBy(dx: part.x, dy: part.y)
        }

        func canvas(_ pieces: Pieces, box: CGRect) -> CGRect {
            pieces.reduce(box) { $0.union(rect($1.key, image: $1.value, box: box)) }
        }
    }

    // MARK: 读取

    /// 按外观读出八块：整张图按切线切开，分块模式逐块读
    static func load(_ s: AppearanceSettings, from userDataDir: URL = AppearanceSettings.defaultUserDataDir) -> Pieces {
        if SkinFrameMode(rawValue: s.frameMode) == .pieces {
            var out: Pieces = [:]
            for (key, name) in s.framePieces {
                guard let piece = FramePiece(rawValue: key),
                      let image = SkinImages.url(name, in: userDataDir).flatMap({ SkinImages.load($0, maxFrames: 1) })?.frames.first
                else { continue }
                out[piece] = image
            }
            return out
        }
        guard let image = SkinImages.url(s.frameImage, in: userDataDir).flatMap({ SkinImages.load($0, maxFrames: 1) })?.frames.first
        else { return [:] }
        return slice(image, top: Int(s.frameSliceTop), right: Int(s.frameSliceRight),
                     bottom: Int(s.frameSliceBottom), left: Int(s.frameSliceLeft))
    }

    /// 九宫格切开（中间一块不用）。切线超出图片时按图片尺寸收紧。
    static func slice(_ image: CGImage, top: Int, right: Int, bottom: Int, left: Int) -> Pieces {
        let w = image.width, h = image.height
        let l = min(max(0, left), w), r = min(max(0, right), w - l)
        let t = min(max(0, top), h), b = min(max(0, bottom), h - t)
        let mw = w - l - r, mh = h - t - b
        let rects: [FramePiece: CGRect] = [
            .topLeft: CGRect(x: 0, y: 0, width: l, height: t),
            .top: CGRect(x: l, y: 0, width: mw, height: t),
            .topRight: CGRect(x: w - r, y: 0, width: r, height: t),
            .left: CGRect(x: 0, y: t, width: l, height: mh),
            .right: CGRect(x: w - r, y: t, width: r, height: mh),
            .bottomLeft: CGRect(x: 0, y: h - b, width: l, height: b),
            .bottom: CGRect(x: l, y: h - b, width: mw, height: b),
            .bottomRight: CGRect(x: w - r, y: h - b, width: r, height: b),
        ]
        var out: Pieces = [:]
        for (piece, rect) in rects where rect.width > 0 && rect.height > 0 {
            if let crop = image.cropping(to: rect) { out[piece] = crop }
        }
        return out
    }

    // MARK: 几何

    /// 一条边上各段的起点与长度（沿边方向，从 0 到 span）
    static func runs(span: CGFloat, length: CGFloat, edge: SkinFrameEdge, pixelated: Bool) -> [(start: CGFloat, length: CGFloat)] {
        guard span > 0, length > 0 else { return [] }
        if edge == .stretch { return [(0, span)] }
        if !pixelated {
            let n = max(1, Int((span / length).rounded()))
            let l = span / CGFloat(n)
            return (0..<n).map { (CGFloat($0) * l, l) }
        }
        // 像素画：两端各自向中间铺满一半，中间重叠处由后铺的一侧盖住
        let half = span / 2
        let n = Int((half / length).rounded(.up))
        var out: [(CGFloat, CGFloat)] = []
        for i in 0..<n { out.append((CGFloat(i) * length, length)) }
        for i in 0..<n { out.append((span - CGFloat(i + 1) * length, length)) }
        return out
    }

    // MARK: 绘制

    static func layout(_ p: Pieces, in layer: CALayer, box: CGRect, style: Style, screenScale: CGFloat) {
        CATransaction.begin()
        CATransaction.setDisableActions(true)
        defer { CATransaction.commit() }
        layer.sublayers?.forEach { $0.removeFromSuperlayer() }
        guard !p.isEmpty, !box.isEmpty else { return }
        let s = max(screenScale, 1)
        func snap(_ v: CGFloat) -> CGFloat { (v * s).rounded() / s }
        func add(_ image: CGImage, _ rect: CGRect, into parent: CALayer, pixelated: Bool) {
            let l = CALayer()
            l.contents = image
            l.contentsGravity = .resize
            l.magnificationFilter = pixelated ? .nearest : .linear
            l.minificationFilter = pixelated ? .nearest : .trilinear
            l.frame = CGRect(x: snap(rect.minX), y: snap(rect.minY),
                             width: snap(rect.maxX) - snap(rect.minX), height: snap(rect.maxY) - snap(rect.minY))
            parent.addSublayer(l)
        }
        for piece in FramePiece.allCases where !piece.isCorner {
            guard let image = p[piece], let part = style.parts[piece] else { continue }
            let horizontal = piece == .top || piece == .bottom
            let span = style.rect(piece, image: image, box: box)
            let clip = CALayer()
            clip.masksToBounds = true
            clip.frame = CGRect(x: snap(span.minX), y: snap(span.minY),
                                width: snap(span.maxX) - snap(span.minX), height: snap(span.maxY) - snap(span.minY))
            layer.addSublayer(clip)
            let length = CGFloat(horizontal ? image.width : image.height) * part.scale
            let along = horizontal ? clip.frame.width : clip.frame.height
            for run in runs(span: along, length: length, edge: part.edge, pixelated: part.pixelated) {
                let rect = horizontal
                    ? CGRect(x: run.start, y: 0, width: run.length, height: clip.frame.height)
                    : CGRect(x: 0, y: run.start, width: clip.frame.width, height: run.length)
                add(image, rect, into: clip, pixelated: part.pixelated)
            }
        }
        for piece in FramePiece.allCases where piece.isCorner {
            guard let image = p[piece], let part = style.parts[piece] else { continue }
            add(image, style.rect(piece, image: image, box: box), into: layer, pixelated: part.pixelated)
        }
    }
}

/// 画边框的视图：不接收点击。候选框和设置页预览都用它。
final class SkinFrameView: NSView {
    var pieces: SkinFrame.Pieces = [:] { didSet { dirty = true; needsLayout = true } }
    private var dirty = true
    private var previousBox = CGRect.null
    private var previousScale: CGFloat = 0
    var panelRect: CGRect? { didSet { if panelRect != oldValue { needsLayout = true } } }
    var style: SkinFrame.Style? { didSet { if style != oldValue { dirty = true; needsLayout = true } } }

    override init(frame: NSRect) {
        super.init(frame: frame)
        wantsLayer = true
    }

    required init?(coder: NSCoder) { nil }

    override func hitTest(_ point: NSPoint) -> NSView? { nil }

    override func layout() {
        super.layout()
        guard let layer, let style else { return }
        let scale = window?.backingScaleFactor ?? NSScreen.main?.backingScaleFactor ?? 2
        let box = panelRect ?? bounds
        guard dirty || previousBox != box || previousScale != scale else { return }
        dirty = false
        previousBox = box
        previousScale = scale
        SkinFrame.layout(pieces, in: layer, box: box, style: style, screenScale: scale)
    }
}
