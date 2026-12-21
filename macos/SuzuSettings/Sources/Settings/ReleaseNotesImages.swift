import AppKit
import SwiftUI

// MARK: - 更新说明里的图片与 HTML（ime-227，规则与 Windows 的 ReleaseNotes.cs、安卓的 ReleaseNotes.kt 相同）
//
// 独占一行的 Markdown 图片和整行 HTML 里的 img 标签成为图片块，只加载 GitHub 上的 https 图片，
// 其他地址与加载失败时只留说明文字。其余 HTML 标签一律去掉、不执行。

extension ReleaseNotes {
    /// 可以加载的图片域名：发布说明里的图都传在 GitHub 上（附件、仓库文件）
    static let imageHosts: Set<String> = [
        "github.com",
        "raw.githubusercontent.com",
        "user-images.githubusercontent.com",
        "private-user-images.githubusercontent.com",
    ]

    // 只认常见的 HTML 标签名，避免把“<5 ms”之类的正文当成标签
    private static let tagNames = "p|div|span|img|br|hr|a|picture|source|center|details|summary|sub|sup|b|i|em|strong|kbd|video"
    private static let htmlTag = try! NSRegularExpression(pattern: "</?(?:\(tagNames))\\b[^<>]*/?>", options: .caseInsensitive)
    private static let imgTag = try! NSRegularExpression(pattern: "<img\\b[^<>]*>", options: .caseInsensitive)
    private static let htmlComment = try! NSRegularExpression(pattern: "<!--[\\s\\S]*?-->")
    private static let attr = try! NSRegularExpression(pattern: #"\b([a-zA-Z-]+)\s*=\s*(?:"([^"]*)"|'([^']*)'|([^\s"'>]+))"#)
    private static let mdImage = try! NSRegularExpression(
        pattern: #"^\[?!\[([^\]]*)\]\(\s*(\S+?)\s*(?:"[^"]*")?\)(?:\]\([^)]*\))?$"#)

    /// 逐行解析前的整理：HTML 注释（可跨行）去掉；跨行写的 img 标签并成一行，否则会被拆开当正文显示
    static func normalizedHTML(_ s: String) -> String {
        let stripped = replacing(htmlComment, in: s) { _ in "" }
        return replacing(imgTag, in: stripped) { tag in
            tag.contains("\n") ? tag.components(separatedBy: .newlines).map { $0.trimmingCharacters(in: .whitespaces) }
                .joined(separator: " ") : tag
        }
    }

    /// 整行只有 HTML 标签（如 GitHub 上居中图片用的 <p align="center"><img …></p>）
    static func isHTMLLine(_ t: String) -> Bool {
        t.hasPrefix("<") && replacing(htmlTag, in: t) { _ in "" }.trimmingCharacters(in: .whitespaces).isEmpty
    }

    /// 整行 HTML 里的每个 img 成为图片块，其余标签丢弃
    static func imageBlocks(htmlLine t: String) -> [Block] {
        matches(imgTag, in: t).flatMap { tag in
            let (url, alt, width, percent) = imageAttributes(tag)
            return imageBlock(url: url, alt: alt, width: width, percent: percent)
        }
    }

    /// 独占一行的 Markdown 图片（也认外面包一层链接的写法）。不是图片行时为 nil
    static func standaloneImage(_ t: String) -> [Block]? {
        guard let m = mdImage.firstMatch(in: t, range: NSRange(t.startIndex..., in: t)) else { return nil }
        return imageBlock(url: group(m, 2, in: t), alt: group(m, 1, in: t), width: nil, percent: false)
    }

    static func isAllowedImage(_ s: String) -> Bool {
        guard let u = URL(string: s), u.scheme?.lowercased() == "https", let host = u.host?.lowercased() else { return false }
        return imageHosts.contains(host)
    }

    /// 行内的 HTML 标签：img 换成说明文字，br 换行，其余去掉只留文字
    static func strippingInlineHTML(_ s: String) -> String {
        replacing(htmlTag, in: s) { tag in
            let lower = tag.lowercased()
            if lower.hasPrefix("<img") { return imageAttributes(tag).alt }
            if lower.hasPrefix("<br") { return "\n" }
            return ""
        }
    }

    private static func imageBlock(url: String, alt: String, width: Double?, percent: Bool) -> [Block] {
        if isAllowedImage(url) { return [.image(url: url, alt: alt, width: width, percent: percent)] }
        let a = alt.trimmingCharacters(in: .whitespaces)
        return a.isEmpty ? [] : [.paragraph(a)]
    }

    /// img 标签的 src、alt 与 width：width 为“75%”时是占可用宽度的百分比，为“395”或“395px”时是像素上限
    private static func imageAttributes(_ tag: String) -> (url: String, alt: String, width: Double?, percent: Bool) {
        var attrs: [String: String] = [:]
        for m in attr.matches(in: tag, range: NSRange(tag.startIndex..., in: tag)) {
            let key = group(m, 1, in: tag).lowercased()
            let value = [2, 3, 4].lazy.compactMap { m.range(at: $0).location != NSNotFound ? group(m, $0, in: tag) : nil }.first ?? ""
            if attrs[key] == nil { attrs[key] = decodeEntities(value) }
        }
        var width: Double?
        var percent = false
        if var w = attrs["width"]?.trimmingCharacters(in: .whitespaces) {
            percent = w.hasSuffix("%")
            if percent { w.removeLast() } else if w.lowercased().hasSuffix("px") { w.removeLast(2) }
            if let v = Double(w.trimmingCharacters(in: .whitespaces)), v > 0 {
                width = percent ? min(v, 100) : v
            } else {
                percent = false
            }
        }
        return (attrs["src"] ?? "", attrs["alt"] ?? "", width, percent)
    }

    /// HTML 实体解码：命名实体只认常用的几个，数字实体全认
    static func decodeEntities(_ s: String) -> String {
        guard s.contains("&") else { return s }
        let named = ["amp": "&", "lt": "<", "gt": ">", "quot": "\"", "apos": "'", "nbsp": "\u{00A0}"]
        let re = try! NSRegularExpression(pattern: "&(#[xX][0-9a-fA-F]+|#[0-9]+|[a-zA-Z]+);")
        return replacing(re, in: s) { ent in
            let body = String(ent.dropFirst().dropLast())
            if body.hasPrefix("#") {
                let hex = body.dropFirst().first.map { $0 == "x" || $0 == "X" } ?? false
                let digits = body.dropFirst(hex ? 2 : 1)
                guard let v = UInt32(digits, radix: hex ? 16 : 10), let u = Unicode.Scalar(v) else { return ent }
                return String(Character(u))
            }
            return named[body.lowercased()] ?? ent
        }
    }

    private static func group(_ m: NSTextCheckingResult, _ i: Int, in s: String) -> String {
        guard let r = Range(m.range(at: i), in: s) else { return "" }
        return String(s[r])
    }

    private static func matches(_ re: NSRegularExpression, in s: String) -> [String] {
        re.matches(in: s, range: NSRange(s.startIndex..., in: s)).compactMap { Range($0.range, in: s).map { String(s[$0]) } }
    }

    private static func replacing(_ re: NSRegularExpression, in s: String, with f: (String) -> String) -> String {
        var out = ""
        var last = s.startIndex
        for m in re.matches(in: s, range: NSRange(s.startIndex..., in: s)) {
            guard let r = Range(m.range, in: s) else { continue }
            out += s[last..<r.lowerBound]
            out += f(String(s[r]))
            last = r.upperBound
        }
        out += s[last...]
        return out
    }
}

// MARK: - 图片块的显示：居中、不超过可用宽度，GIF 自动播放；加载失败只留说明文字

struct ReleaseNotesImage: View {
    let url: String
    let alt: String
    let width: Double?
    let percent: Bool

    @State private var image: NSImage?
    @State private var failed = false

    var body: some View {
        Group {
            if let image, image.size.width > 0 {
                ImageBox(aspect: image.size.height / image.size.width, natural: image.size.width, width: width, percent: percent) {
                    AnimatedImage(image: image)
                }
                .accessibilityLabel(alt)
            } else if failed {
                if !alt.trimmingCharacters(in: .whitespaces).isEmpty {
                    Text(alt).foregroundStyle(.secondary).frame(maxWidth: .infinity)
                }
            } else {
                ProgressView().controlSize(.small).frame(maxWidth: .infinity, minHeight: 48)
            }
        }
        .task(id: url) {
            if let loaded = await ReleaseNotesImageLoader.load(url) { image = loaded } else { failed = true }
        }
    }
}

enum ReleaseNotesImageLoader {
    /// 同一张图在弹窗反复出现时不重下
    nonisolated(unsafe) private static let cache = NSCache<NSString, NSImage>()
    private static let maxBytes = 20 << 20
    /// GitHub 连不上时不让每张图都转 60 秒（URLSession.shared 的默认超时）
    private static let session: URLSession = {
        let config = URLSessionConfiguration.default
        config.timeoutIntervalForRequest = 15
        config.timeoutIntervalForResource = 60
        return URLSession(configuration: config)
    }()

    static func load(_ string: String) async -> NSImage? {
        guard ReleaseNotes.isAllowedImage(string), let url = URL(string: string) else { return nil }
        if let hit = cache.object(forKey: string as NSString) { return hit }
        // user-attachments 会跳到 GitHub 的存储，URLSession 默认跟随跳转
        guard let (data, response) = try? await session.data(from: url),
              let http = response as? HTTPURLResponse, (200..<300).contains(http.statusCode),
              data.count <= maxBytes, let image = NSImage(data: data) else { return nil }
        cache.setObject(image, forKey: string as NSString)
        return image
    }
}

/// 按 width 规则排图：占满可用宽度的一行，图片居中；百分比按可用宽度算，像素是上限，都不超过可用宽度
private struct ImageBox: Layout {
    let aspect: CGFloat
    let natural: CGFloat
    let width: Double?
    let percent: Bool

    private func target(_ available: CGFloat) -> CGFloat {
        let want = width.map { percent ? available * $0 / 100 : CGFloat($0) } ?? natural
        return max(1, min(want, available))
    }

    private func available(_ proposal: ProposedViewSize) -> CGFloat {
        guard let w = proposal.width, w.isFinite, w > 0 else { return natural }
        return w
    }

    func sizeThatFits(proposal: ProposedViewSize, subviews: Subviews, cache: inout ()) -> CGSize {
        let avail = available(proposal)
        return CGSize(width: avail, height: (target(avail) * aspect).rounded())
    }

    func placeSubviews(in bounds: CGRect, proposal: ProposedViewSize, subviews: Subviews, cache: inout ()) {
        let w = target(bounds.width)
        subviews.first?.place(at: CGPoint(x: bounds.midX, y: bounds.minY), anchor: .top,
                              proposal: ProposedViewSize(width: w, height: (w * aspect).rounded()))
    }
}

/// NSImageView 能播 GIF（SwiftUI 的 Image 与 AsyncImage 只显示第一帧）
private struct AnimatedImage: NSViewRepresentable {
    let image: NSImage

    func makeNSView(context: Context) -> NSImageView {
        let view = NSImageView()
        view.imageScaling = .scaleProportionallyUpOrDown
        view.animates = true
        view.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        view.setContentCompressionResistancePriority(.defaultLow, for: .vertical)
        return view
    }

    func updateNSView(_ view: NSImageView, context: Context) {
        if view.image !== image { view.image = image }
    }

    func sizeThatFits(_ proposal: ProposedViewSize, nsView: NSImageView, context: Context) -> CGSize? {
        CGSize(width: proposal.width ?? image.size.width, height: proposal.height ?? image.size.height)
    }
}
