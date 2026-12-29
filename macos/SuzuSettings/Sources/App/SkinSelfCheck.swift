import AppKit

/// 自检：从 Swift 调核心处理挂件（suzu_skin_process）。生成一张按 5 倍放大、带纯色背景的小像素画，
/// 去背景加还原像素画后应回到原尺寸，并生成 SVG；结果存成 PNG 后读得回来。
func checkSkinImport(in parent: URL) throws {
    func fail(_ detail: String) -> Error {
        NSError(domain: "SuzuSettings", code: 1, userInfo: [NSLocalizedDescriptionKey: "挂件导入：\(detail)"])
    }
    let sprite = ["..##..", ".####.", "##..##", ".#..#."]
    let k = 5, pad = 7
    let w = sprite[0].count * k + 2 * pad, h = sprite.count * k + 2 * pad
    var px = [UInt8](repeating: 0, count: w * h * 4)
    for y in 0..<h {
        for x in 0..<w {
            let sx = (x - pad) / k, sy = (y - pad) / k
            let on = x >= pad && y >= pad && sx < sprite[0].count && sy < sprite.count
                && Array(sprite[sy])[sx] == "#"
            let i = (y * w + x) * 4
            (px[i], px[i + 1], px[i + 2], px[i + 3]) = on ? (203, 123, 93, 255) : (15, 20, 37, 255)
        }
    }
    guard let image = px.withUnsafeBufferPointer({ SkinImport.image(rgba: $0.baseAddress!, width: w, height: h) }) else {
        throw fail("合成图片失败")
    }
    let widget = try SkinImport.widget(SkinAnimation(frames: [image, image], delays: [0.1, 0.2]),
                                       removeBackground: true, restorePixels: true)
    guard widget.pixelArt, widget.anim.pixelSize == CGSize(width: 6, height: 4), widget.anim.frames.count == 2 else {
        throw fail("还原结果 \(widget.anim.pixelSize)，像素画 \(widget.pixelArt)")
    }
    guard widget.svg?.hasPrefix("<svg") == true, widget.anim.delays == [0.1, 0.2] else { throw fail("SVG 或帧时长") }
    let corner = SkinImport.rgba(widget.anim.frames[0], width: 6, height: 4)
    guard corner[3] == 0, corner[(0 * 6 + 2) * 4 + 3] == 255, corner[(0 * 6 + 2) * 4] == 203 else { throw fail("背景没去掉或颜色不对") }
    let url = parent.appendingPathComponent("skin-check.png")
    try SkinImages.writePNG(widget.anim, to: url)
    guard SkinImages.load(url)?.frames.count == 2 else { throw fail("APNG 读不回来") }
}

/// 自检：一张按 4 倍放大的 60×8 像素长图作为背景，应还原成 60×8 的像素画；关掉还原时保持原图
func checkSkinBackground() throws {
    func fail(_ detail: String) -> Error {
        NSError(domain: "SuzuSettings", code: 1, userInfo: [NSLocalizedDescriptionKey: "背景导入：\(detail)"])
    }
    let gw = 60, gh = 8, k = 4
    var px = [UInt8](repeating: 0, count: gw * k * gh * k * 4)
    for y in 0..<(gh * k) {
        for x in 0..<(gw * k) {
            let cx = x / k, cy = y / k
            let i = (y * gw * k + x) * 4
            let star = (cx * 7 + cy * 13) % 11 == 0
            (px[i], px[i + 1], px[i + 2], px[i + 3]) = star ? (250, 240, 200, 255) : (UInt8(30 + cy * 8), 24, UInt8(60 + cy * 6), 255)
        }
    }
    guard let image = px.withUnsafeBufferPointer({ SkinImport.image(rgba: $0.baseAddress!, width: gw * k, height: gh * k) }) else {
        throw fail("合成图片失败")
    }
    let restored = try SkinImport.background(image, restorePixels: true)
    guard restored.pixelArt, restored.image.width == gw, restored.image.height == gh else {
        throw fail("还原结果 \(restored.image.width)×\(restored.image.height)，像素画 \(restored.pixelArt)")
    }
    let plain = try SkinImport.background(image, restorePixels: false)
    guard !plain.pixelArt, plain.image.width == gw * k else { throw fail("关掉还原后尺寸不对") }
}

/// 自检：28×28 的边框，边 4 像素厚、四角 8×8 实心、中间透明。自动切线应落在 8（角比边厚，切线跟着角走）
func checkFrameSlices() throws {
    let n = 28
    var px = [UInt8](repeating: 0, count: n * n * 4)
    for y in 0..<n {
        for x in 0..<n {
            let edge = x < 4 || y < 4 || x >= n - 4 || y >= n - 4
            let corner = (x < 8 || x >= n - 8) && (y < 8 || y >= n - 8)
            guard edge || corner else { continue }
            let i = (y * n + x) * 4
            (px[i], px[i + 1], px[i + 2], px[i + 3]) = (214, 160, 64, 255)
        }
    }
    guard let image = px.withUnsafeBufferPointer({ SkinImport.image(rgba: $0.baseAddress!, width: n, height: n) }) else {
        throw NSError(domain: "SuzuSettings", code: 1, userInfo: [NSLocalizedDescriptionKey: "边框切线：合成图片失败"])
    }
    let s = SkinImport.autoSlices(image)
    guard s.top == 8, s.right == 8, s.bottom == 8, s.left == 8 else {
        throw NSError(domain: "SuzuSettings", code: 1, userInfo: [NSLocalizedDescriptionKey: "边框切线：\(s)"])
    }
    let pieces = SkinFrame.slice(image, top: s.top, right: s.right, bottom: s.bottom, left: s.left)
    guard pieces.count == 8, pieces[.top]?.width == 12, pieces[.left]?.height == 12, pieces[.topLeft]?.width == 8 else {
        throw NSError(domain: "SuzuSettings", code: 1, userInfo: [NSLocalizedDescriptionKey: "边框切块尺寸不对"])
    }
}

func checkThemeArchive(in parent: URL) throws {
    func failure(_ detail: String) -> Error {
        NSError(domain: "SuzuSettings", code: 1, userInfo: [NSLocalizedDescriptionKey: "外观包：\(detail)"])
    }
    let root = parent.appendingPathComponent(UUID().uuidString)
    try FileManager.default.createDirectory(at: root, withIntermediateDirectories: true)
    defer { try? FileManager.default.removeItem(at: root) }
    // 外观包样例不随 App 打包（官方外观改由方寸画廊下载），ctest 用环境变量指到源码里的 macos/SuzuSettings/Resources
    guard let fixtures = ProcessInfo.processInfo.environment["SUZU_THEME_FIXTURES"] else { throw failure("没有设置 SUZU_THEME_FIXTURES") }
    let sample = URL(fileURLWithPath: fixtures).appendingPathComponent("StarlitSnow.zip")
    let theme = try ThemeArchive.read(sample)
    try theme.install(in: root)
    let first = AppearanceSettings.load(from: root)
    let (sky, pet, snow) = SkinImages.decorations(first, in: root)
    guard sky?.width == 600, pet?.isAnimated == true, snow[.top] != nil,
          first.backgroundScrollSpeed == 7, first.widgetX == -3, first.part(.top).edge == .stretch else { throw failure("预设内容不完整") }
    let archive = root.appendingPathComponent("export.zip")
    try ThemeArchive.export(first, from: root, to: archive)
    let copy = try ThemeArchive.read(archive)
    let target = root.appendingPathComponent("copy")
    try copy.install(in: target)
    guard copy.settings.widgetImage != first.widgetImage,
          Set(copy.images.values) == Set(theme.images.values),
          AppearanceSettings.load(from: target) == copy.settings else { throw failure("外观包往返不一致") }
    var broken = first
    broken.backgroundSource = "../appearance.json"
    do {
        try ThemeArchive.export(broken, from: root, to: archive)
        throw failure("接受了越界文件名")
    } catch ThemeArchive.Failure.invalid {}
    guard AppearanceSettings.load(from: root) == first else { throw failure("错误修改原配置") }
    // 其余样例：能读、能装，引用的装饰图都解得出来
    for name in ["SakuraNap"] {
        let url = URL(fileURLWithPath: fixtures).appendingPathComponent(name + ".zip")
        let dir = root.appendingPathComponent(name)
        try ThemeArchive.read(url).install(in: dir)
        let s = AppearanceSettings.load(from: dir)
        let (bg, widget, pieces) = SkinImages.decorations(s, in: dir)
        guard s.decorationsEnabled, (bg != nil) == !s.backgroundImage.isEmpty, (widget != nil) == !s.widgetImage.isEmpty,
              pieces.count == s.framePieces.count else { throw failure("样例 \(name) 内容不完整") }
    }
}

/// 新用户的默认外观：内置外观包能读、验签通过、收进画廊；新用户判断与标记的去留
func checkDefaultTheme(in parent: URL) throws {
    func failure(_ detail: String) -> Error {
        NSError(domain: "SuzuSettings", code: 1, userInfo: [NSLocalizedDescriptionKey: "默认外观：\(detail)"])
    }
    let fm = FileManager.default
    let root = parent.appendingPathComponent(UUID().uuidString)
    try fm.createDirectory(at: root, withIntermediateDirectories: true)
    defer { try? fm.removeItem(at: root) }
    guard let zip = Bundle.main.url(forResource: DefaultTheme.resourceName, withExtension: "zip"),
          let json = Bundle.main.url(forResource: DefaultTheme.resourceName, withExtension: "json") else {
        throw failure("应用包里没有内置外观包")
    }
    let theme = try JSONDecoder().decode(GalleryCatalog.Theme.self, from: Data(contentsOf: json))
    let themes = root.appendingPathComponent("gallery/themes", isDirectory: true)
    try fm.createDirectory(at: themes, withIntermediateDirectories: true)
    let item = try ThemeLibraryStore.installGalleryPackage(zip, theme: theme, root: themes, existing: nil)
    guard item.meta.signature != nil, item.meta.galleryId == theme.id else { throw failure("没有官方签名") }
    let scene = item.settings.sceneTheme
    guard !scene.isEmpty, fm.fileExists(atPath: item.folderURL.appendingPathComponent("scenes/\(scene).json").path) else { throw failure("没有带上场景") }

    // 新用户：空目录要装；输入法留了标记、核心随后写了 installation.yaml，仍要装
    let user = root.appendingPathComponent("user", isDirectory: true)
    try fm.createDirectory(at: user, withIntermediateDirectories: true)
    guard DefaultTheme.isPending(user) else { throw failure("空目录没有判为新用户") }
    DefaultTheme.markIfNewUser(user)
    try Data().write(to: user.appendingPathComponent("installation.yaml"))
    guard DefaultTheme.isPending(user) else { throw failure("标记后没有判为待装") }
    // 已有外观设置：不装，并清掉标记
    try AppearanceSettings().save(to: user)
    guard !DefaultTheme.isPending(user),
          !fm.fileExists(atPath: user.appendingPathComponent(DefaultTheme.pendingMarker).path) else { throw failure("已有外观仍判为待装") }
    // 老用户：有 installation.yaml、没有外观设置也不标记
    let old = root.appendingPathComponent("old", isDirectory: true)
    try fm.createDirectory(at: old, withIntermediateDirectories: true)
    try Data().write(to: old.appendingPathComponent("installation.yaml"))
    DefaultTheme.markIfNewUser(old)
    guard !DefaultTheme.isPending(old) else { throw failure("老用户被判为新用户") }
}
