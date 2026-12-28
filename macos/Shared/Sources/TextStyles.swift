import AppKit
import ImageIO

/// nodeStyles 里的一个值
enum NodeValue: Codable, Hashable, Sendable {
    case number(Double), text(String), flag(Bool)

    init(from decoder: Decoder) throws {
        let c = try decoder.singleValueContainer()
        if let v = try? c.decode(Double.self) { self = .number(v) }
        else if let v = try? c.decode(Bool.self) { self = .flag(v) }
        else { self = .text(try c.decode(String.self)) }
    }

    func encode(to encoder: Encoder) throws {
        var c = encoder.singleValueContainer()
        switch self {
        case .number(let v): try c.encode(v)
        case .text(let v): try c.encode(v)
        case .flag(let v): try c.encode(v)
        }
    }

    var number: Double? { if case .number(let v) = self { v } else { nil } }
    var text: String? { if case .text(let v) = self { v } else { nil } }
    var flag: Bool? { if case .flag(let v) = self { v } else { nil } }
}

extension AppearanceSettings {
    /// 序号和注释的默认颜色可以跟随候选文字
    func followsText(_ node: TextNode) -> Bool { nodeStyles?[node.rawValue + "ColorFrom"]?.text == "text" }
    mutating func setFollowsText(_ node: TextNode, _ on: Bool) {
        if on { nodeStyles = (nodeStyles ?? [:]).merging([node.rawValue + "ColorFrom": .text("text")]) { $1 } }
        else { nodeStyles?[node.rawValue + "ColorFrom"] = nil }
    }
    var labelColorShown: String { followsText(.label) ? textColorHex : labelColorHex }
    var commentColorShown: String { followsText(.comment) ? textColorHex : commentColorHex }

    func nodeNumber(_ key: String, _ range: ClosedRange<Double>, or standard: Double) -> Double {
        guard let v = nodeStyles?[key]?.number, v.isFinite else { return standard }
        return v.clamped(to: range)
    }
    /// 选中的候选有没有底板。使用场景时由场景决定
    var showsHighlight: Bool { nodeStyles?["showHighlight"]?.flag != false }
    /// 四个角单独设的圆角，-1 为跟随。顺序是左上、右上、右下、左下
    func ownCorners(_ owner: StrokeOwner) -> [Double] {
        ["TopLeft", "TopRight", "BottomRight", "BottomLeft"].map { nodeNumber((owner == .panel ? "corner" : "highlightCorner") + $0, -1...Self.mostCorner, or: -1) }
    }
    static let mostCorner = 40.0
    /// 填充文字用的图片，键到 skins/ 下的文件名
    var fillImages: [String: String] {
        (nodeStyles ?? [:]).compactMapValues(\.text).filter { $0.key.hasSuffix("FillImage") && !$0.value.isEmpty }
    }
}

/// 候选框里的几种文字。属性相同，只是名字不同
enum TextNode: String, CaseIterable, Sendable { case text, label, comment, marker, pager }

/// 每种文字在两种状态下的样子：填充、描边、投影、发光和模糊。换外观时算好，画的时候直接取。画法在共享渲染核心里。
/// 选中跟随平时，序号、注释、标记跟随同状态的候选文字，箭头不跟随。颜色写 none 是明确不要。
/// 发光的大小和强度可以单独改，其余几种没写颜色就整组跟随，写了就整组用自己的；填充和模糊不跟随。规则与 Windows 相同
struct TextStyles: @unchecked Sendable {
    struct Look {
        var style = SuzuRenderTextStyle()
        var image: FillImage?
        /// 0 和直接写字一样；1 只在字的外面加东西；2 字本身也由核心画
        var kind: Int32 = 0
    }
    private var plain: [TextNode: Look] = [:], active: [TextNode: Look] = [:]

    /// dir 是外观所在的目录，填充用的图片从那里读
    init(_ s: AppearanceSettings, in dir: URL) {
        func look(_ prefix: String, from: SuzuRenderTextStyle, glow own: (hex: String?, size: Double?, strength: Double?)? = nil) -> Look {
            var out = Look(style: from)
            func text(_ key: String) -> String? { s.nodeStyles?[prefix + key]?.text }
            func number(_ key: String, _ range: ClosedRange<Double>, _ standard: Double) -> Float { Float(s.nodeNumber(prefix + key, range, or: standard)) }
            /// 自己写了颜色返回颜色，写了 none 或没写返回 nil；none 时 off 置为 true
            func color(_ hex: String?, off: () -> Void) -> SuzuRenderRgba? {
                if hex == "none" { off(); return nil }
                return hex.flatMap { SuzuRenderRgba(hex: $0) }
            }
            let g = own ?? (text("GlowColorHex"), s.nodeStyles?[prefix + "GlowSize"]?.number, s.nodeStyles?[prefix + "GlowStrength"]?.number)
            if let c = color(g.hex, off: { out.style.glow.color.a = 0 }) { out.style.glow.color = c }
            if g.hex != "none" {
                if let v = g.size, v > 0 { out.style.glow.size = Float(v.clamped(to: AppearanceSettings.glowSizeRange)) }
                if let v = g.strength, v >= 0 { out.style.glow.strength = Float(v.clamped(to: AppearanceSettings.glowStrengthRange)) }
            }
            if let c = color(text("OutlineColorHex"), off: { out.style.edge_color.a = 0 }) {
                out.style.edge_color = c
                out.style.edge_width = number("OutlineWidth", 0...4, 1)
                out.style.edge_side = switch text("OutlinePosition") { case "center": 1; case "inside": 2; default: 0 }
                _ = suzu_render_parse_ramp(text("OutlineRamp") ?? "", &out.style.edge_ramp)
                out.style.edge_angle = number("OutlineAngle", 0...360, 90)
            }
            func shadow(_ id: String, _ kp: WritableKeyPath<SuzuRenderTextStyle, SuzuRenderTextShadow>) {
                guard let c = color(text(id + "ColorHex"), off: { out.style[keyPath: kp].color.a = 0 }) else { return }
                out.style[keyPath: kp] = SuzuRenderTextShadow(color: c, x: number(id + "X", -20...20, 0), y: number(id + "Y", -20...20, 1), blur: number(id + "Blur", 0...20, 2))
            }
            shadow("Shadow", \.shadow)
            shadow("InnerShadow", \.inner_shadow)
            if let c = color(text("InnerGlowColorHex"), off: { out.style.inner_glow.color.a = 0 }) {
                out.style.inner_glow = SuzuRenderTextGlow(color: c, size: number("InnerGlowSize", 0...12, 2), strength: number("InnerGlowStrength", 0...2, 1))
            }
            out.style.fill = 0
            out.style.fill_ramp = SuzuRenderRamp()
            out.style.fill_angle = number("FillAngle", 0...360, 90)
            switch text("Fill") {
            case "linear" where suzu_render_parse_ramp(text("FillRamp") ?? "", &out.style.fill_ramp) != 0: out.style.fill = 1
            case "radial" where suzu_render_parse_ramp(text("FillRamp") ?? "", &out.style.fill_ramp) != 0: out.style.fill = 2
            case "image":
                out.image = text("FillImage").flatMap { FillImage.load($0, in: dir) }
                if out.image != nil { out.style.fill = 3 }
            default: break
            }
            out.style.blur = number("Blur", 0...8, 0)
            out.kind = suzu_render_text_style_kind(&out.style)
            return out
        }
        var none = SuzuRenderTextStyle()
        none.struct_size = UInt32(MemoryLayout<SuzuRenderTextStyle>.size)
        none.glow.size = Float(AppearanceSettings.glowSizeDefault)
        none.glow.strength = 1
        let text = look("text", from: none, glow: (s.textGlowColorHex, s.textGlowSize, s.textGlowStrength))
        let lit = look("highlightText", from: text.style, glow: (s.highlightTextGlowColorHex, s.highlightTextGlowSize, s.highlightTextGlowStrength))
        (plain[.text], active[.text]) = (text, lit)
        for node in [TextNode.label, .comment, .marker] {
            plain[node] = look(node.rawValue, from: text.style)
            active[node] = look("highlight" + node.rawValue.capitalized, from: lit.style)
        }
        (plain[.pager], active[.pager]) = (look("pager", from: none), look("disabledPager", from: none))
    }

    /// 和直接写字一样时为 nil。active：候选是选中，箭头是翻不动
    func look(_ node: TextNode, active on: Bool) -> Look? { (on ? active[node] : plain[node]).flatMap { $0.kind > 0 ? $0 : nil } }

    /// 单独的提示要保证看得清，只留外面的光
    func glowOnly(active on: Bool) -> Look? {
        guard var look = look(.text, active: on) else { return nil }
        let glow = look.style.glow
        look = Look()
        look.style.struct_size = UInt32(MemoryLayout<SuzuRenderTextStyle>.size)
        look.style.glow = glow
        look.kind = suzu_render_text_style_kind(&look.style)
        return look.kind > 0 ? look : nil
    }
}

/// 填充文字用的图片，预乘 BGRA
final class FillImage: Sendable {
    let pixels: [UInt8], width: Int, height: Int

    private init?(_ url: URL) {
        let options: [CFString: Any] = [kCGImageSourceCreateThumbnailFromImageAlways: true, kCGImageSourceCreateThumbnailWithTransform: true, kCGImageSourceThumbnailMaxPixelSize: 1024]
        guard let source = CGImageSourceCreateWithURL(url as CFURL, nil), let image = CGImageSourceCreateThumbnailAtIndex(source, 0, options as CFDictionary),
              let bits = PixelBuffer(width: image.width, height: image.height) else { return nil }
        bits.context.draw(image, in: CGRect(x: 0, y: 0, width: image.width, height: image.height))
        (pixels, width, height) = (bits.bytes, image.width, image.height)
    }

    nonisolated(unsafe) private static let cache: NSCache<NSURL, FillImage> = { let c = NSCache<NSURL, FillImage>(); c.countLimit = 20; return c }()

    /// 导入时每次都用新名字，同名的内容不会变
    static func load(_ name: String, in dir: URL) -> FillImage? {
        guard let url = SkinImages.url(name, in: dir) else { return nil }
        if let hit = cache.object(forKey: url as NSURL) { return hit }
        guard let image = FillImage(url) else { return nil }
        cache.setObject(image, forKey: url as NSURL)
        return image
    }
}

/// 一块预乘 BGRA 的画布，行间无空隙，左上角是第一个像素
final class PixelBuffer {
    let context: CGContext, width: Int, height: Int

    init?(width: Int, height: Int) {
        guard width > 0, height > 0,
              let ctx = CGContext(data: nil, width: width, height: height, bitsPerComponent: 8, bytesPerRow: width * 4, space: CGColorSpace(name: CGColorSpace.sRGB)!,
                                  bitmapInfo: CGImageAlphaInfo.premultipliedFirst.rawValue | CGBitmapInfo.byteOrder32Little.rawValue) else { return nil }
        (context, self.width, self.height) = (ctx, width, height)
    }

    var data: UnsafeMutablePointer<UInt8> { context.data!.assumingMemoryBound(to: UInt8.self) }
    var bytes: [UInt8] { Array(UnsafeBufferPointer(start: data, count: width * height * 4)) }
}
