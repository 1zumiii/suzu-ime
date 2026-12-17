import AppKit
import QuartzCore

/// 候选框背景图的排布。候选框与设置页预览共用，结果一致。
enum SkinBackground {
    struct Style: Equatable {
        var fit: SkinFit
        var maskHex: String
        var maskOpacity: Double
        var pixelated: Bool
        var align: Double
        var repeats: Bool
        var scroll: Bool
        var speed: Double

        init(_ s: AppearanceSettings) {
            fit = SkinFit(rawValue: s.backgroundFit) ?? .height
            maskHex = s.backgroundMaskHex
            maskOpacity = s.backgroundMaskOpacity
            pixelated = s.backgroundPixelated
            align = s.backgroundAlign
            repeats = s.backgroundRepeat
            scroll = s.backgroundScroll
            speed = s.backgroundScrollSpeed
        }
    }

    /// 按高度裁切时一段图片的尺寸与摆放：段宽 tileW、段高 tileH（pt），第一段的左边 firstX，竖直位置 y，共 count 段。
    /// 像素画按整数倍放大到不低于候选框高度（多出的上下均分裁掉），其他图片等比缩放到正好等于候选框高度。
    struct Strip: Equatable {
        var tileW: CGFloat, tileH: CGFloat, firstX: CGFloat, y: CGFloat, count: Int
    }

    static func strip(box: CGSize, image: CGSize, scale: CGFloat, style: Style) -> Strip? {
        guard box.width > 0, box.height > 0, image.width > 0, image.height > 0 else { return nil }
        let s = max(scale, 1)
        let tileH = style.pixelated ? image.height * max(1, (box.height * s / image.height).rounded(.up)) / s : box.height
        let tileW = image.width * tileH / image.height
        let y = (box.height - tileH) / 2
        if style.scroll {
            // 滚动：从左边开始，多铺一段，向左移动一段的宽度后无缝回到起点
            return Strip(tileW: tileW, tileH: tileH, firstX: 0, y: y, count: Int((box.width / tileW).rounded(.up)) + 1)
        }
        let aligned = style.align * (box.width - tileW)
        guard style.repeats else { return Strip(tileW: tileW, tileH: tileH, firstX: aligned, y: y, count: 1) }
        // 重复拼接：保持对齐那一段的位置，向两边补齐
        let firstX = aligned - (max(0, aligned) / tileW).rounded(.up) * tileW
        let count = Int(((box.width - firstX) / tileW).rounded(.up))
        return Strip(tileW: tileW, tileH: tileH, firstX: firstX, y: y, count: max(1, count))
    }

    /// 把背景画到 layer 上（AppKit 坐标，layer 大小即候选框大小）
    static func layout(_ image: CGImage?, in layer: CALayer, size: CGSize, style: Style, scale: CGFloat) {
        CATransaction.begin()
        CATransaction.setDisableActions(true)
        defer { CATransaction.commit() }
        layer.masksToBounds = true
        layer.contents = nil
        layer.backgroundColor = nil
        let filter: CALayerContentsFilter = style.pixelated ? .nearest : .linear
        layer.magnificationFilter = filter
        layer.minificationFilter = style.pixelated ? .nearest : .trilinear
        let track = trackLayer(in: layer)
        let mask = maskLayer(in: layer)
        mask.frame = CGRect(origin: .zero, size: size)
        mask.backgroundColor = image == nil || style.maskOpacity <= 0 ? nil
            : AppearanceSettings.nsColor(hex: style.maskHex, fallback: .black).withAlphaComponent(style.maskOpacity).cgColor
        guard let image else {
            track.isHidden = true
            track.removeAllAnimations()
            return
        }
        let imageSize = CGSize(width: image.width, height: image.height)
        switch style.fit {
        case .fill, .fit:
            track.isHidden = true
            track.removeAllAnimations()
            layer.contents = image
            layer.contentsGravity = style.fit == .fill ? .resizeAspectFill : .resizeAspect
        case .tile:
            track.isHidden = true
            track.removeAllAnimations()
            let s = max(scale, 1)
            layer.backgroundColor = NSColor(patternImage: NSImage(cgImage: image, size: NSSize(width: imageSize.width / s, height: imageSize.height / s))).cgColor
        case .height:
            guard let strip = strip(box: size, image: imageSize, scale: scale, style: style) else {
                track.isHidden = true
                return
            }
            track.isHidden = false
            track.anchorPoint = .zero
            track.bounds = CGRect(x: 0, y: 0, width: strip.tileW * CGFloat(strip.count), height: strip.tileH)
            track.position = CGPoint(x: strip.firstX, y: strip.y)
            var tiles = track.sublayers ?? []
            while tiles.count < strip.count {
                let tile = CALayer()
                track.addSublayer(tile)
                tiles.append(tile)
            }
            while tiles.count > strip.count { tiles.removeLast().removeFromSuperlayer() }
            for (i, tile) in tiles.enumerated() {
                tile.contents = image
                tile.contentsGravity = .resize
                tile.magnificationFilter = filter
                tile.minificationFilter = style.pixelated ? .nearest : .trilinear
                tile.frame = CGRect(x: CGFloat(i) * strip.tileW, y: 0, width: strip.tileW, height: strip.tileH)
            }
            updateScroll(track, strip: strip, style: style)
        }
    }

    /// 蒙版放在最上层，盖住图片
    private static func maskLayer(in layer: CALayer) -> CALayer {
        if let m = layer.sublayers?.first(where: { $0.name == "skin-mask" }) { return m }
        let m = CALayer()
        m.name = "skin-mask"
        m.zPosition = 1
        layer.addSublayer(m)
        return m
    }

    private static func trackLayer(in layer: CALayer) -> CALayer {
        if let t = layer.sublayers?.first(where: { $0.name == "skin-track" }) { return t }
        let t = CALayer()
        t.name = "skin-track"
        layer.addSublayer(t)
        return t
    }

    /// 段宽和速度不变时保留正在跑的动画，候选框变宽变窄不会让滚动跳回起点
    private static func updateScroll(_ track: CALayer, strip: Strip, style: Style) {
        guard style.scroll, style.speed > 0 else {
            track.removeAnimation(forKey: "scroll")
            return
        }
        let duration = Double(strip.tileW) / style.speed
        if let a = track.animation(forKey: "scroll") as? CABasicAnimation,
           abs(a.duration - duration) < 0.001, (a.toValue as? CGFloat) == -strip.tileW {
            return
        }
        let a = CABasicAnimation(keyPath: "position.x")
        a.fromValue = CGFloat(0)
        a.toValue = -strip.tileW
        a.duration = duration
        a.repeatCount = .infinity
        a.timingFunction = CAMediaTimingFunction(name: .linear)
        a.isRemovedOnCompletion = false
        a.isAdditive = true
        track.add(a, forKey: "scroll")
    }
}

/// 设置页预览用的背景视图：与候选框走同一套排布
final class SkinBackgroundView: NSView {
    var image: CGImage? { didSet { needsLayout = true } }
    var style: SkinBackground.Style? { didSet { needsLayout = true } }

    override init(frame: NSRect) {
        super.init(frame: frame)
        wantsLayer = true
    }

    required init?(coder: NSCoder) { nil }

    override func hitTest(_ point: NSPoint) -> NSView? { nil }

    override func layout() {
        super.layout()
        guard let layer, let style else { return }
        SkinBackground.layout(image, in: layer, size: bounds.size, style: style,
                              scale: window?.backingScaleFactor ?? NSScreen.main?.backingScaleFactor ?? 2)
    }
}
