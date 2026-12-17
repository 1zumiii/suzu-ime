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

extension SkinImport {
    /// 边框图片：与挂件同一套处理（去背景、还原像素画），只取第一帧
    static func frame(_ image: CGImage, removeBackground: Bool, restorePixels: Bool) throws -> (image: CGImage, pixelArt: Bool) {
        let w = try widget(SkinAnimation(frames: [image], delays: [0.1]), removeBackground: removeBackground, restorePixels: restorePixels)
        return (w.anim.frames[0], w.pixelArt)
    }

    /// 自动找九宫格切线：从四边往里扫，扫到与图片中心一样（同色或同为透明）的一行、一列就停。
    /// 只看中间三分之一，避开四角的花纹；扫不到时取三分之一。返回上、右、下、左（像素）。
    static func autoSlices(_ image: CGImage) -> (top: Int, right: Int, bottom: Int, left: Int) {
        let w = image.width, h = image.height
        let px = rgba(image, width: w, height: h)
        func at(_ x: Int, _ y: Int) -> (Int, Int, Int, Int) {
            let i = (y * w + x) * 4
            return (Int(px[i]), Int(px[i + 1]), Int(px[i + 2]), Int(px[i + 3]))
        }
        let c = at(w / 2, h / 2)
        func interior(_ x: Int, _ y: Int) -> Bool {
            let p = at(x, y)
            if c.3 < 16 { return p.3 < 16 }
            return p.3 >= 16 && abs(p.0 - c.0) + abs(p.1 - c.1) + abs(p.2 - c.2) < 40
        }
        func scan(_ count: Int, _ line: (Int) -> [Bool]) -> Int {
            for d in 0..<max(1, count / 2) {
                let l = line(d)
                if !l.isEmpty, Double(l.filter { $0 }.count) / Double(l.count) >= 0.9 { return d }
            }
            return count / 3
        }
        let ys = Array((h / 3)..<max(h / 3 + 1, 2 * h / 3)), xs = Array((w / 3)..<max(w / 3 + 1, 2 * w / 3))
        let tl = scan(w) { x in ys.map { interior(x, $0) } }
        let tr = scan(w) { d in ys.map { interior(w - 1 - d, $0) } }
        let tt = scan(h) { y in xs.map { interior($0, y) } }
        let tb = scan(h) { d in xs.map { interior($0, h - 1 - d) } }
        // 角上的花纹常比边厚：沿紧贴边内侧的那一行（列）从角往里量，花纹伸到哪里，切线就放到哪里，免得花纹被切进边里拉伸
        func reach(_ count: Int, _ inside: (Int) -> Bool) -> Int {
            var d = 0
            while d < count / 2 - 1 && !inside(d) { d += 1 }
            return d
        }
        let rowT = min(tt, h - 1), rowB = max(0, h - 1 - tb), colL = min(tl, w - 1), colR = max(0, w - 1 - tr)
        let left = max(tl, reach(w) { interior($0, rowT) }, reach(w) { interior($0, rowB) })
        let right = max(tr, reach(w) { interior(w - 1 - $0, rowT) }, reach(w) { interior(w - 1 - $0, rowB) })
        let top = max(tt, reach(h) { interior(colL, $0) }, reach(h) { interior(colR, $0) })
        let bottom = max(tb, reach(h) { interior(colL, h - 1 - $0) }, reach(h) { interior(colR, h - 1 - $0) })
        return (top, right, bottom, left)
    }
}
