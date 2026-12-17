import AppKit

/// 导入候选框图片：解码成 RGBA，交给核心去背景、还原像素画（suzu_skin_process），再转回图片。
enum SkinImport {
    struct Widget {
        let anim: SkinAnimation
        let pixelArt: Bool
        let svg: String?
    }

    enum Failure: Error {
        case unreadable, empty
    }

    static let maxSide = 8192
    static let maxTotalPixels = 64_000_000
    static let backgroundMaxHeight = 400   // 候选框最高约 60 pt，Retina 下 120 像素，留足余量
    static let widgetMaxSide = 512      // 挂件最高 160 pt，Retina 下 320 像素就够；像素画不受此限

    /// 画到 width×height 的 RGBA 缓冲区（非预乘 alpha）
    static func rgba(_ image: CGImage, width: Int, height: Int) -> [UInt8] {
        var buf = [UInt8](repeating: 0, count: width * height * 4)
        buf.withUnsafeMutableBytes { raw in
            guard let ctx = CGContext(data: raw.baseAddress, width: width, height: height, bitsPerComponent: 8,
                                      bytesPerRow: width * 4, space: CGColorSpace(name: CGColorSpace.sRGB)!,
                                      bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) else { return }
            ctx.interpolationQuality = .high
            ctx.draw(image, in: CGRect(x: 0, y: 0, width: width, height: height))
        }
        for i in stride(from: 0, to: buf.count, by: 4) {
            let a = Int(buf[i + 3])
            guard a > 0, a < 255 else { continue }
            for c in 0..<3 { buf[i + c] = UInt8(min(255, (Int(buf[i + c]) * 255 + a / 2) / a)) }
        }
        return buf
    }

    static func image(rgba: UnsafePointer<UInt8>, width: Int, height: Int) -> CGImage? {
        let data = Data(bytes: rgba, count: width * height * 4)
        guard let provider = CGDataProvider(data: data as CFData) else { return nil }
        return CGImage(width: width, height: height, bitsPerComponent: 8, bitsPerPixel: 32, bytesPerRow: width * 4,
                       space: CGColorSpace(name: CGColorSpace.sRGB)!,
                       bitmapInfo: CGBitmapInfo(rawValue: CGImageAlphaInfo.last.rawValue),
                       provider: provider, decode: nil, shouldInterpolate: false, intent: .defaultIntent)
    }

    /// 等比缩小到最长边不超过 maxSide
    static func downscaled(_ image: CGImage, maxSide: Int) -> CGImage {
        let side = max(image.width, image.height)
        guard side > maxSide else { return image }
        let k = Double(maxSide) / Double(side)
        let w = max(1, Int((Double(image.width) * k).rounded())), h = max(1, Int((Double(image.height) * k).rounded()))
        let buf = rgba(image, width: w, height: h)
        return buf.withUnsafeBufferPointer { self.image(rgba: $0.baseAddress!, width: w, height: h) } ?? image
    }

    /// 背景：可还原像素画（结果每格一像素，显示时整数倍放大）；其他图片把高度缩到 400 像素以内，宽度不超过 8192
    static func background(_ image: CGImage, restorePixels: Bool) throws -> (image: CGImage, pixelArt: Bool) {
        var src = image
        let k = min(1.0, Double(maxSide) / Double(max(src.width, src.height)),
                    (Double(maxTotalPixels) / Double(src.width * src.height)).squareRoot())
        if k < 1 { src = downscaled(src, maxSide: Int(Double(max(src.width, src.height)) * k)) }
        if restorePixels {
            let w = try widget(SkinAnimation(frames: [src], delays: [0.1]), removeBackground: false, restorePixels: true)
            if w.pixelArt { return (w.anim.frames[0], true) }
        }
        let h = src.height
        guard h > backgroundMaxHeight else { return (src, false) }
        let side = Int((Double(max(src.width, h)) * Double(backgroundMaxHeight) / Double(h)).rounded())
        return (downscaled(src, maxSide: side), false)
    }

    /// 挂件：各帧拼起来一次处理，动图的所有帧共用同一套背景、网格与裁边
    static func widget(_ src: SkinAnimation, removeBackground: Bool, restorePixels: Bool) throws -> Widget {
        let px = src.pixelSize
        var w = Int(px.width), h = Int(px.height)
        let n = src.frames.count
        var k = min(1.0, Double(maxSide) / Double(max(w, h)))
        k = min(k, (Double(maxTotalPixels) / Double(w * h * n)).squareRoot())
        if k < 1 {
            w = max(1, Int(Double(w) * k))
            h = max(1, Int(Double(h) * k))
        }
        var buf = [UInt8]()
        buf.reserveCapacity(w * h * 4 * n)
        for frame in src.frames { buf += rgba(frame, width: w, height: h) }
        var out = SuzuSkinImage()
        out.struct_size = UInt32(MemoryLayout<SuzuSkinImage>.size)
        var flags: UInt32 = 0
        if removeBackground { flags |= SUZU_SKIN_REMOVE_BACKGROUND }
        if restorePixels { flags |= SUZU_SKIN_PIXEL_ART }
        let status = buf.withUnsafeBufferPointer {
            suzu_skin_process($0.baseAddress, Int32(w), Int32(h), Int32(n), flags, &out)
        }
        guard status == SUZU_OK, let pixels = out.rgba else { throw Failure.empty }
        defer { suzu_skin_image_free(&out) }
        let ow = Int(out.width), oh = Int(out.height)
        var frames: [CGImage] = []
        for i in 0..<Int(out.frame_count) {
            guard let img = image(rgba: pixels + i * ow * oh * 4, width: ow, height: oh) else { throw Failure.empty }
            frames.append(out.pixel_art ? img : downscaled(img, maxSide: widgetMaxSide))
        }
        let svg = out.svg.map { String(cString: $0) }
        return Widget(anim: SkinAnimation(frames: frames, delays: Array(src.delays.prefix(frames.count))),
                      pixelArt: out.pixel_art, svg: svg)
    }
}
