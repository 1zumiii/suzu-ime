import AppKit
import ImageIO
import QuartzCore
import UniformTypeIdentifiers

/// 候选框的背景图与挂件：一帧或多帧图片，各帧的停留时间（秒）。
struct SkinAnimation {
    let frames: [CGImage]
    let delays: [Double]

    var isAnimated: Bool { frames.count > 1 }
    var pixelSize: CGSize { CGSize(width: frames[0].width, height: frames[0].height) }
    var duration: Double { delays.reduce(0, +) }

    /// 每帧左右镜像
    func flippedHorizontally() -> SkinAnimation {
        let mirrored = frames.map { img -> CGImage in
            guard let ctx = CGContext(data: nil, width: img.width, height: img.height, bitsPerComponent: 8, bytesPerRow: 0,
                                      space: CGColorSpace(name: CGColorSpace.sRGB)!,
                                      bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) else { return img }
            ctx.translateBy(x: CGFloat(img.width), y: 0)
            ctx.scaleBy(x: -1, y: 1)
            ctx.interpolationQuality = .none
            ctx.draw(img, in: CGRect(x: 0, y: 0, width: img.width, height: img.height))
            return ctx.makeImage() ?? img
        }
        return SkinAnimation(frames: mirrored, delays: delays)
    }
}

/// 图片放在用户目录的 skins/ 下，外观设置只记文件名。设置程序导入时写入，输入法只读。
enum SkinImages {
    static let directoryName = "skins"
    static let maxFrames = 240

    /// 设置预览与输入法共用开关。关闭时保留配置，不解码图片。
    static func decorations(_ s: AppearanceSettings, in dir: URL) -> (CGImage?, SkinAnimation?, SkinFrame.Pieces) {
        guard s.decorationsEnabled else { return (nil, nil, [:]) }
        let background = url(s.backgroundImage, in: dir).flatMap { load($0, maxFrames: 1) }?.frames.first
        let widget = url(s.widgetImage, in: dir).flatMap { load($0) }
        return (background, widget, s.hasFrame ? SkinFrame.load(s, from: dir) : [:])
    }

    static func directory(in userDataDir: URL = AppearanceSettings.defaultUserDataDir) -> URL {
        userDataDir.appendingPathComponent(directoryName, isDirectory: true)
    }

    /// 外观里记的文件名对应的路径。空名字或带路径的名字一律不认，防止外观文件指到 skins/ 以外
    static func url(_ name: String, in userDataDir: URL = AppearanceSettings.defaultUserDataDir) -> URL? {
        guard !name.isEmpty, !name.contains("/"), !name.contains(".."), !name.hasPrefix(".") else { return nil }
        return directory(in: userDataDir).appendingPathComponent(name, isDirectory: false)
    }

    /// 读图片的各帧与停留时间（GIF、APNG、HEICS、WebP 动图都按系统解码）。maxFrames 为 1 时只读第一帧。
    static func load(_ url: URL, maxFrames: Int = SkinImages.maxFrames) -> SkinAnimation? {
        guard let source = CGImageSourceCreateWithURL(url as CFURL, [kCGImageSourceShouldCache: false] as CFDictionary) else {
            return nil
        }
        let count = min(CGImageSourceGetCount(source), max(1, maxFrames))
        var frames: [CGImage] = []
        var delays: [Double] = []
        for i in 0..<count {
            guard let image = CGImageSourceCreateImageAtIndex(source, i, [kCGImageSourceShouldCacheImmediately: true] as CFDictionary) else {
                continue
            }
            frames.append(image)
            delays.append(frameDelay(source, at: i))
        }
        guard !frames.isEmpty else { return nil }
        return SkinAnimation(frames: frames, delays: delays)
    }

    /// 与浏览器一致：没写或不到 0.02 秒的帧按 0.1 秒算
    private static func frameDelay(_ source: CGImageSource, at index: Int) -> Double {
        guard let props = CGImageSourceCopyPropertiesAtIndex(source, index, nil) as? [CFString: Any] else { return 0.1 }
        let containers: [(CFString, CFString, CFString)] = [
            (kCGImagePropertyGIFDictionary, kCGImagePropertyGIFUnclampedDelayTime, kCGImagePropertyGIFDelayTime),
            (kCGImagePropertyPNGDictionary, kCGImagePropertyAPNGUnclampedDelayTime, kCGImagePropertyAPNGDelayTime),
            (kCGImagePropertyHEICSDictionary, kCGImagePropertyHEICSUnclampedDelayTime, kCGImagePropertyHEICSDelayTime),
            (kCGImagePropertyWebPDictionary, kCGImagePropertyWebPUnclampedDelayTime, kCGImagePropertyWebPDelayTime),
        ]
        for (dict, unclamped, clamped) in containers {
            guard let d = props[dict] as? [CFString: Any] else { continue }
            let v = (d[unclamped] as? Double) ?? (d[clamped] as? Double) ?? 0
            return v < 0.02 ? 0.1 : v
        }
        return 0.1
    }

    /// 存成 PNG，多帧时存成循环播放的 APNG
    static func writePNG(_ anim: SkinAnimation, to url: URL) throws {
        guard let dest = CGImageDestinationCreateWithURL(url as CFURL, UTType.png.identifier as CFString, anim.frames.count, nil) else {
            throw CocoaError(.fileWriteUnknown)
        }
        if anim.isAnimated {
            CGImageDestinationSetProperties(dest, [kCGImagePropertyPNGDictionary: [kCGImagePropertyAPNGLoopCount: 0]] as CFDictionary)
        }
        for (frame, delay) in zip(anim.frames, anim.delays) {
            let props: CFDictionary? = anim.isAnimated
                ? [kCGImagePropertyPNGDictionary: [kCGImagePropertyAPNGDelayTime: delay]] as CFDictionary
                : nil
            CGImageDestinationAddImage(dest, frame, props)
        }
        guard CGImageDestinationFinalize(dest) else { throw CocoaError(.fileWriteUnknown) }
    }

    /// 把图片装到图层上：单帧直接设内容，多帧用离散关键帧动画循环播放（由系统渲染进程驱动，不占输入法主线程）。
    /// 像素画按最近邻缩放，放大后边缘仍然锐利。
    static func apply(_ anim: SkinAnimation?, to layer: CALayer, pixelated: Bool, flipped: Bool = false) {
        let anim = flipped ? anim?.flippedHorizontally() : anim
        layer.removeAnimation(forKey: "skin")
        layer.magnificationFilter = pixelated ? .nearest : .linear
        layer.minificationFilter = pixelated ? .nearest : .linear
        guard let anim else {
            layer.contents = nil
            return
        }
        layer.contents = anim.frames[0]
        guard anim.isAnimated, anim.duration > 0 else { return }
        let a = CAKeyframeAnimation(keyPath: "contents")
        a.values = anim.frames
        a.calculationMode = .discrete
        var t = 0.0
        var times: [NSNumber] = [0]
        for d in anim.delays {
            t += d
            times.append(NSNumber(value: min(1, t / anim.duration)))
        }
        a.keyTimes = times
        a.duration = anim.duration
        a.repeatCount = .infinity
        a.isRemovedOnCompletion = false
        a.beginTime = CACurrentMediaTime()
        layer.add(a, forKey: "skin")
    }

    /// 挂件的位置（AppKit 坐标，y 向上）：挂件的左边、中线或右边对齐候选框上边的左端、中点或右端（anchor 取 0、0.5、1），再偏移 x
    static func widgetFrame(box: NSRect, size: NSSize, anchor: Double, x: Double, y: Double) -> NSRect {
        let minX = box.minX + anchor * box.width - anchor * size.width + x
        return NSRect(origin: NSPoint(x: minX, y: box.maxY + y), size: size)
    }

    /// 拖动结束时按挂件中心落在候选框的哪三分之一，自动改贴左端、中点或右端，并换算偏移量，挂件在当前宽度下位置不变
    static func snapWidget(minX: Double, width: Double, boxWidth: Double) -> (anchor: Double, x: Double) {
        let center = minX + width / 2
        let anchor: Double = center < boxWidth / 3 ? 0 : (center > boxWidth * 2 / 3 ? 1 : 0.5)
        return (anchor, minX - anchor * boxWidth + anchor * width)
    }

    /// 挂件高度固定为 height 点，宽度按图片比例
    static func widgetSize(_ anim: SkinAnimation, height: Double) -> NSSize {
        let px = anim.pixelSize
        guard px.height > 0 else { return .zero }
        return NSSize(width: (CGFloat(height) * px.width / px.height).rounded(), height: CGFloat(height))
    }
}
