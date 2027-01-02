import AppKit

/// 跟随系统减少动画：默认关闭，打开后系统要求少动时，场景、背景图和挂件都停住
extension FrontendChecks {
    static func calmMotion(in root: URL) throws { try MainActor.assumeIsolated { try checkCalmMotion(in: root) } }

    @MainActor private static func checkCalmMotion(in root: URL) throws {
        let dir = root.appendingPathComponent("motion", isDirectory: true)
        try check(!CalmMotion.holdsStill(in: dir, systemAsks: true), "Animations ignore the system by default")
        try CalmMotion.setFollowsSystem(false, in: dir)
        try CalmMotion.setFollowsSystem(true, in: dir)
        try CalmMotion.setFollowsSystem(true, in: dir)
        try check(CalmMotion.holdsStill(in: dir, systemAsks: true) && !CalmMotion.holdsStill(in: dir, systemAsks: false),
                  "The switch stops animations only while the system asks for it")
        try CalmMotion.setFollowsSystem(false, in: dir)
        try check(!CalmMotion.followsSystem(in: dir), "The switch turns off")

        let theme = try SceneTheme.load(Data("""
            { "version": 1, "name": "流星", "materials": { "a": { "base": "#202040" } }, "slots": { "panel": { "material": "a" } },
              "rings": [ { "position": [0.5, 0.5], "size": [1.1, 1.2], "width": 4, "color": "#FBE3A7", "arc": 40, "speed": 90 } ] }
            """.utf8)) { _ in nil }
        try check(theme.animated, "The sample scene moves")
        let page = CandidatePage(rows: ["输入法", "输入"].map { .init(text: $0, comment: nil, label: nil) }, highlighted: 0, number: 0, last: true)
        let window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 10, height: 10), styleMask: .borderless, backing: .buffered, defer: true)
        window.isReleasedWhenClosed = false
        let surface = CandidateSurface(settings: AppearanceSettings())
        window.contentView = surface
        surface.adopt(.init(theme: theme, failed: false, reason: nil))
        /// 显示一次候选，返回画出来的场景
        func draw() throws -> Data {
            var done = false
            surface.onPresent = { _ in done = true }
            surface.show(page: page, message: nil, maxWidth: 1000, scale: 1)
            let deadline = Date().addingTimeInterval(5)
            while !done, Date() < deadline { RunLoop.main.run(until: Date().addingTimeInterval(0.005)) }
            try check(done, "The scene is drawn")
            guard let contents = surface.layer?.sublayers?.first?.contents else { return Data() }
            return ((contents as! CGImage).dataProvider?.data as Data?) ?? Data()
        }
        let first = try draw()
        Thread.sleep(forTimeInterval: 0.15)
        try check(try !first.isEmpty && surface.isAnimating && draw() != first, "The scene moves with time")
        surface.holdsStill = true
        let still = try draw()
        Thread.sleep(forTimeInterval: 0.15)
        try check(try !still.isEmpty && !surface.isAnimating && draw() == still, "A still scene does not jump between keys")
        surface.holdsStill = false
        try check(surface.isAnimating, "The scene moves again")
        surface.clear()

        // 高光：屏幕给了余量就跟上；画面静止很久后再按键，亮度不变；光没了才还
        var pace = HeadroomPace()
        try check(pace.step(room: 2, now: 10, still: true) == 1, "No headroom before asking")
        pace.saw(lit: true, now: 10)
        pace.ask(true)
        try check(pace.moving(room: 2, now: 10) && !pace.moving(room: 1, now: 10), "Headroom already there is picked up")
        try check(pace.step(room: 2, now: 10.1, still: true) == 2 && !pace.moving(room: 2, now: 10.1), "Headroom is reached")
        pace.saw(lit: true, now: 10.1)
        for still in [true, false] {
            try check(pace.step(room: 2, now: 60, still: still) == 2, "A long pause keeps the highlights")
            pace.saw(lit: true, now: 60)
        }
        pace.saw(lit: false, now: 61)
        try check(pace.step(room: 2, now: 61.5, still: false) == 2, "Highlights linger")
        pace.saw(lit: false, now: 61.5)
        try check(pace.moving(room: 2, now: 62.1) && pace.step(room: 2, now: 62.1, still: true) == 1, "Headroom is given back")

        // 普通主题：背景图滚动、挂件动图
        var s = AppearanceSettings()
        s.decorationsEnabled = true; s.backgroundScroll = true; s.backgroundImage = "a"; s.widgetImage = "b"
        let frames = [NSColor.red, .blue].map { color -> CGImage in
            let ctx = CGContext(data: nil, width: 8, height: 8, bitsPerComponent: 8, bytesPerRow: 0, space: CGColorSpace(name: CGColorSpace.sRGB)!,
                                bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
            ctx.setFillColor(color.cgColor)
            ctx.fill(CGRect(x: 0, y: 0, width: 8, height: 8))
            return ctx.makeImage()!
        }
        let plain = CandidateSurface(settings: s)
        plain.apply(s, decorations: .init(background: frames[0], widget: SkinAnimation(frames: frames, delays: [0.1, 0.1])), userDataDir: dir)
        /// 正在播放的动画数。没进窗口时子视图的图层还没接进来，所以也从子视图找，同一层只算一次
        func moving() -> Int {
            var seen: [ObjectIdentifier: Int] = [:]
            func visit(_ l: CALayer) {
                seen[ObjectIdentifier(l)] = ["skin", "scroll"].filter { l.animation(forKey: $0) != nil }.count
                l.sublayers?.forEach(visit)
            }
            plain.show(page: page, message: nil, maxWidth: 1000, scale: 1)
            ([plain] + plain.subviews).compactMap(\.layer).forEach(visit)
            return seen.values.reduce(0, +)
        }
        try check(moving() == 2, "Background and pendant move: \(moving())")
        plain.holdsStill = true
        try check(moving() == 0, "Background and pendant hold still")
        plain.holdsStill = false
        try check(moving() == 2, "Background and pendant move again")
    }
}
