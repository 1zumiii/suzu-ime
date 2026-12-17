import AppKit

/// 候选框背景图与挂件：旧外观文件兼容、文件名限制、挂件位置、APNG 读写
enum SkinChecks {
    private struct Failure: LocalizedError {
        let detail: String
        var errorDescription: String? { "skin: \(detail)" }
    }

    private static func check(_ condition: Bool, _ detail: String) throws {
        if !condition { throw Failure(detail: detail) }
    }

    static func run(in root: URL) throws {
        // 旧版 appearance.json 没有图片字段：其他设置照常读出，图片字段取默认值
        let old = ##"{"fontSize": 20, "panelBackgroundHex": "#123456", "showPagination": false}"##
        let a = try JSONDecoder().decode(AppearanceSettings.self, from: Data(old.utf8))
        try check(a.fontSize == 20 && a.panelBackgroundHex == "#123456" && !a.showPagination, "old appearance keeps values")
        try check(a.widgetImage.isEmpty && a.widgetSize == 40 && a.backgroundFit == "fill", "old appearance gets skin defaults")
        let round = try JSONDecoder().decode(AppearanceSettings.self, from: JSONEncoder().encode(a))
        try check(round == a, "appearance round trip")

        try check(SkinImages.url("../x.png", in: root) == nil && SkinImages.url("a/b.png", in: root) == nil
                  && SkinImages.url("", in: root) == nil && SkinImages.url(".hidden", in: root) == nil, "skin names stay inside skins/")
        try check(SkinImages.url("widget-1.png", in: root)?.lastPathComponent == "widget-1.png", "skin name resolves")

        let box = NSRect(x: 100, y: 200, width: 300, height: 40)
        let size = NSSize(width: 30, height: 20)
        try check(SkinImages.widgetFrame(box: box, size: size, position: .topRight, offset: .zero)
                  == NSRect(x: 362, y: 240, width: 30, height: 20), "widget sits on the top right edge")
        try check(SkinImages.widgetFrame(box: box, size: size, position: .left, offset: NSPoint(x: 5, y: -3))
                  == NSRect(x: 75, y: 207, width: 30, height: 20), "widget left of the box with offset")

        // 三帧动图存成 APNG 再读回：帧数、尺寸与停留时间不变
        var frames: [CGImage] = []
        for i in 0..<3 {
            let ctx = CGContext(data: nil, width: 6, height: 4, bitsPerComponent: 8, bytesPerRow: 24,
                                space: CGColorSpace(name: CGColorSpace.sRGB)!,
                                bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
            ctx.setFillColor(CGColor(srgbRed: CGFloat(i) / 2, green: 0.5, blue: 0.2, alpha: 1))
            ctx.fill(CGRect(x: 0, y: 0, width: 6, height: 4))
            frames.append(ctx.makeImage()!)
        }
        try FileManager.default.createDirectory(at: root, withIntermediateDirectories: true)
        let url = root.appendingPathComponent("anim.png")
        try SkinImages.writePNG(SkinAnimation(frames: frames, delays: [0.05, 0.2, 0.1]), to: url)
        let back = try SkinImages.load(url).map { $0 } ?? { throw Failure(detail: "apng unreadable") }()
        try check(back.frames.count == 3 && back.pixelSize == CGSize(width: 6, height: 4), "apng frames")
        try check(zip(back.delays, [0.05, 0.2, 0.1]).allSatisfy { abs($0 - $1) < 0.011 }, "apng delays \(back.delays)")
        try check(SkinImages.load(url, maxFrames: 1)?.frames.count == 1, "first frame only")
        let layer = CALayer()
        SkinImages.apply(back, to: layer, pixelated: true)
        try check(layer.animation(forKey: "skin") != nil && layer.magnificationFilter == .nearest, "animated layer")
        SkinImages.apply(nil, to: layer, pixelated: false)
        try check(layer.animation(forKey: "skin") == nil && layer.contents == nil, "layer cleared")
    }
}
