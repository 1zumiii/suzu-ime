import AppKit
import QuartzCore

/// 候选框的图片边框。候选框与设置页预览共用，结果一致。
///
/// 拼法：四个角贴在候选框四角，四条边夹在相邻两角之间，所有块的外沿与候选框外沿对齐。
/// 角比边厚时，角向内突出（常见的花角边框就是这样），边仍按自己的厚度画，不会被拉伸变形。
/// 边的铺法：拉伸，或平铺。平铺时普通图片按整数段等分（每段略微伸缩，两端都是完整的一段）；
/// 像素画不能伸缩，改为从两端各自向中间铺，接缝落在边的正中，两头紧贴角的都是完整的段。
enum SkinFrame {
    typealias Pieces = [FramePiece: CGImage]

    struct Style: Equatable {
        var scale: Double        // 每个图片像素画成多少 pt
        var edge: SkinFrameEdge
        var pixelated: Bool

        init(_ s: AppearanceSettings) {
            scale = s.frameScale
            edge = SkinFrameEdge(rawValue: s.frameEdge) ?? .tile
            pixelated = s.framePixelated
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

    static func pieceSize(_ image: CGImage?, _ scale: Double) -> CGSize {
        guard let image else { return .zero }
        return CGSize(width: Double(image.width) * scale, height: Double(image.height) * scale)
    }

    /// 候选离边框需要让出的距离（pt）：每侧取那条边的厚度，没有边时取两角中较厚的
    static func contentInsets(_ p: Pieces, scale: Double) -> NSEdgeInsets {
        func side(_ edge: FramePiece, _ a: FramePiece, _ b: FramePiece, _ vertical: Bool) -> CGFloat {
            let pick: (CGSize) -> CGFloat = { vertical ? $0.height : $0.width }
            if let e = p[edge] { return pick(pieceSize(e, scale)) }
            return max(pick(pieceSize(p[a], scale)), pick(pieceSize(p[b], scale)))
        }
        return NSEdgeInsets(top: side(.top, .topLeft, .topRight, true),
                            left: side(.left, .topLeft, .bottomLeft, false),
                            bottom: side(.bottom, .bottomLeft, .bottomRight, true),
                            right: side(.right, .topRight, .bottomRight, false))
    }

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

    /// 画到 layer 上（AppKit 坐标，y 向上，layer 大小即候选框大小）。输入不变时不重建子图层。
    static func layout(_ p: Pieces, in layer: CALayer, size: CGSize, style: Style, screenScale: CGFloat) {
        let key = "\(size.width)x\(size.height)|\(style.scale)|\(style.edge.rawValue)|\(style.pixelated)|"
            + FramePiece.allCases.map { p[$0].map { String(UInt(bitPattern: ObjectIdentifier($0).hashValue)) } ?? "-" }.joined(separator: ",")
        if layer.value(forKey: "skinFrameKey") as? String == key { return }
        layer.setValue(key, forKey: "skinFrameKey")
        CATransaction.begin()
        CATransaction.setDisableActions(true)
        defer { CATransaction.commit() }
        layer.sublayers?.forEach { $0.removeFromSuperlayer() }
        guard !p.isEmpty, size.width > 0, size.height > 0 else { return }
        let s = max(screenScale, 1)
        func snap(_ v: CGFloat) -> CGFloat { (v * s).rounded() / s }
        let filter: CALayerContentsFilter = style.pixelated ? .nearest : .linear
        func add(_ image: CGImage, _ rect: CGRect, into parent: CALayer) {
            let l = CALayer()
            l.contents = image
            l.contentsGravity = .resize
            l.magnificationFilter = filter
            l.minificationFilter = style.pixelated ? .nearest : .trilinear
            l.frame = CGRect(x: snap(rect.minX), y: snap(rect.minY),
                             width: snap(rect.maxX) - snap(rect.minX), height: snap(rect.maxY) - snap(rect.minY))
            parent.addSublayer(l)
        }
        let W = size.width, H = size.height
        let tl = pieceSize(p[.topLeft], style.scale), tr = pieceSize(p[.topRight], style.scale)
        let bl = pieceSize(p[.bottomLeft], style.scale), br = pieceSize(p[.bottomRight], style.scale)

        // 边：夹在两角之间，外沿贴边；各段放进一个裁剪容器，像素画中间重叠的部分不会伸出去
        func edge(_ piece: FramePiece, _ span: CGRect, horizontal: Bool) {
            guard let image = p[piece], span.width > 0, span.height > 0 else { return }
            let clip = CALayer()
            clip.masksToBounds = true
            clip.frame = CGRect(x: snap(span.minX), y: snap(span.minY),
                                width: snap(span.maxX) - snap(span.minX), height: snap(span.maxY) - snap(span.minY))
            layer.addSublayer(clip)
            let tile = pieceSize(image, style.scale)
            let along = horizontal ? clip.frame.width : clip.frame.height
            for run in runs(span: along, length: horizontal ? tile.width : tile.height, edge: style.edge, pixelated: style.pixelated) {
                let rect = horizontal
                    ? CGRect(x: run.start, y: 0, width: run.length, height: clip.frame.height)
                    : CGRect(x: 0, y: run.start, width: clip.frame.width, height: run.length)
                add(image, rect, into: clip)
            }
        }
        let top = pieceSize(p[.top], style.scale), bottom = pieceSize(p[.bottom], style.scale)
        let left = pieceSize(p[.left], style.scale), right = pieceSize(p[.right], style.scale)
        edge(.top, CGRect(x: tl.width, y: H - top.height, width: W - tl.width - tr.width, height: top.height), horizontal: true)
        edge(.bottom, CGRect(x: bl.width, y: 0, width: W - bl.width - br.width, height: bottom.height), horizontal: true)
        edge(.left, CGRect(x: 0, y: bl.height, width: left.width, height: H - bl.height - tl.height), horizontal: false)
        edge(.right, CGRect(x: W - right.width, y: br.height, width: right.width, height: H - br.height - tr.height), horizontal: false)
        // 角最后画，盖住边的端头
        if let i = p[.topLeft] { add(i, CGRect(x: 0, y: H - tl.height, width: tl.width, height: tl.height), into: layer) }
        if let i = p[.topRight] { add(i, CGRect(x: W - tr.width, y: H - tr.height, width: tr.width, height: tr.height), into: layer) }
        if let i = p[.bottomLeft] { add(i, CGRect(x: 0, y: 0, width: bl.width, height: bl.height), into: layer) }
        if let i = p[.bottomRight] { add(i, CGRect(x: W - br.width, y: 0, width: br.width, height: br.height), into: layer) }
    }
}

/// 画边框的视图：不接收点击。候选框和设置页预览都用它。
final class SkinFrameView: NSView {
    var pieces: SkinFrame.Pieces = [:] { didSet { needsLayout = true } }
    var style: SkinFrame.Style? { didSet { needsLayout = true } }

    override init(frame: NSRect) {
        super.init(frame: frame)
        wantsLayer = true
    }

    required init?(coder: NSCoder) { nil }

    override func hitTest(_ point: NSPoint) -> NSView? { nil }

    override func layout() {
        super.layout()
        guard let layer, let style else { return }
        SkinFrame.layout(pieces, in: layer, size: bounds.size, style: style,
                         screenScale: window?.backingScaleFactor ?? NSScreen.main?.backingScaleFactor ?? 2)
    }
}
