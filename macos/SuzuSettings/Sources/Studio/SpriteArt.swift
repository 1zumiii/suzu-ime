import CoreGraphics
import Foundation
import ImageIO

/// 图片或动图换成场景里的贴图：一格一个字，最多 48 种颜色、16 帧、128×64 格
struct SpriteArt {
    static let maxWidth = 128, maxHeight = 64, maxFrames = 16, maxColors = 48
    static let letters = Array("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ")

    var palette: SceneJSON
    var frames: [SceneJSON]
    var fps = 0.0

    struct Failure: LocalizedError { let errorDescription: String? }

    init(_ url: URL) throws {
        guard let source = CGImageSourceCreateWithURL(url as CFURL, nil), CGImageSourceGetCount(source) > 0,
              let first = CGImageSourceCreateImageAtIndex(source, 0, nil), first.width > 0, first.height > 0 else {
            throw Failure(errorDescription: String(localized: "无法读取图片。"))
        }
        let total = CGImageSourceGetCount(source), count = min(total, Self.maxFrames)
        // 帧太多时隔几帧取一帧，整段的长短不变
        let picks = (0..<count).map { $0 * total / count }
        let k = min(1, Double(Self.maxWidth) / Double(first.width), Double(Self.maxHeight) / Double(first.height))
        let w = max(1, Int((Double(first.width) * k).rounded(.down))), h = max(1, Int((Double(first.height) * k).rounded(.down)))
        let images = try picks.map { i -> [UInt32?] in
            guard let image = CGImageSourceCreateImageAtIndex(source, i, nil) else { throw Failure(errorDescription: String(localized: "无法读取图片。")) }
            return try Self.cells(image, w, h, shrunk: k < 1)
        }
        let colors = Self.colors(images.joined().compactMap { $0 })
        guard !colors.isEmpty else { throw Failure(errorDescription: String(localized: "图片是全透明的。")) }
        palette = .object(colors.enumerated().map { .init(key: String(Self.letters[$0]), value: .string(String(format: "#%06X", $1))) })
        var nearest: [UInt32: Character] = [:]
        func letter(_ c: UInt32) -> Character {
            if let l = nearest[c] { return l }
            let best = colors.indices.min { Self.distance(colors[$0], c) < Self.distance(colors[$1], c) }!
            nearest[c] = Self.letters[best]
            return Self.letters[best]
        }
        frames = images.map { cells in
            .array((0..<h).map { y in .string(String((0..<w).map { x in cells[y * w + x].map(letter) ?? "." })) })
        }
        if total > 1 {
            let length = (0..<total).reduce(0.0) { $0 + Self.delay(source, $1) }
            fps = (Double(count) / max(length, 0.1)).clamped(to: 0.5...30)
        }
    }

    /// 每格的颜色，半透明以下的算空
    private static func cells(_ image: CGImage, _ w: Int, _ h: Int, shrunk: Bool) throws -> [UInt32?] {
        var raw = [UInt8](repeating: 0, count: w * h * 4)
        let drawn = raw.withUnsafeMutableBytes { bytes -> Bool in
            guard let c = CGContext(data: bytes.baseAddress, width: w, height: h, bitsPerComponent: 8, bytesPerRow: w * 4, space: CGColorSpace(name: CGColorSpace.sRGB)!,
                                    bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) else { return false }
            c.interpolationQuality = shrunk ? .high : .none
            c.draw(image, in: CGRect(x: 0, y: 0, width: w, height: h))
            return true
        }
        guard drawn else { throw Failure(errorDescription: String(localized: "无法读取图片。")) }
        return (0..<w * h).map { i in
            let a = Int(raw[i * 4 + 3])
            guard a >= 128 else { return nil }
            func full(_ k: Int) -> UInt32 { UInt32(min(255, (Int(raw[i * 4 + k]) * 255 + a / 2) / a)) }
            return full(0) << 16 | full(1) << 8 | full(2)
        }
    }

    private static func delay(_ source: CGImageSource, _ i: Int) -> Double {
        let all = CGImageSourceCopyPropertiesAtIndex(source, i, nil) as? [CFString: Any]
        for (group, keys) in [(kCGImagePropertyGIFDictionary, [kCGImagePropertyGIFUnclampedDelayTime, kCGImagePropertyGIFDelayTime]),
                              (kCGImagePropertyPNGDictionary, [kCGImagePropertyAPNGUnclampedDelayTime, kCGImagePropertyAPNGDelayTime])] {
            guard let g = all?[group] as? [CFString: Any] else { continue }
            for key in keys { if let v = g[key] as? Double, v > 0 { return v } }
        }
        return 0.1
    }

    private static func distance(_ a: UInt32, _ b: UInt32) -> Int {
        let r = Int(a >> 16) - Int(b >> 16), g = Int(a >> 8 & 255) - Int(b >> 8 & 255), l = Int(a & 255) - Int(b & 255)
        return 2 * r * r + 4 * g * g + 3 * l * l
    }

    /// 颜色够少时原样保留，太多时反复把差别最大的一组对半分开，取每组的平均
    private static func colors(_ all: [UInt32]) -> [UInt32] {
        var counts: [UInt32: Int] = [:]
        for c in all { counts[c, default: 0] += 1 }
        let own = counts.sorted { ($0.value, $1.key) > ($1.value, $0.key) }
        if own.count <= maxColors { return own.map(\.key) }
        func channel(_ c: UInt32, _ shift: Int) -> Int { Int(c >> UInt32(shift) & 255) }
        func spread(_ g: [(key: UInt32, value: Int)]) -> (by: Int, shift: Int) {
            [16, 8, 0].map { s in
                let v = g.map { channel($0.key, s) }
                return (by: v.max()! - v.min()!, shift: s)
            }.max { $0.by < $1.by }!
        }
        var groups = [own.map { (key: $0.key, value: $0.value) }]
        while groups.count < maxColors, let i = groups.indices.max(by: { spread(groups[$0]).by < spread(groups[$1]).by }), spread(groups[i]).by > 0 {
            let shift = spread(groups[i]).shift
            let sorted = groups[i].sorted { channel($0.key, shift) < channel($1.key, shift) }
            groups[i] = Array(sorted[..<(sorted.count / 2)])
            groups.append(Array(sorted[(sorted.count / 2)...]))
        }
        return groups.map { g in
            let n = g.reduce(0) { $0 + $1.value }
            func mean(_ s: Int) -> UInt32 { UInt32(g.reduce(0) { $0 + channel($1.key, s) * $1.value } / n) }
            return mean(16) << 16 | mean(8) << 8 | mean(0)
        }
    }
}
