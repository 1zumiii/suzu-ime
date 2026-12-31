import AppKit

/// 候选窗的点击区：点在候选上选中，移开再松手不选，翻不动的箭头不响应。不显示窗口
@MainActor
enum PanelClickChecks {
    struct Failure: Error, CustomStringConvertible { let description: String }

    nonisolated static func run() throws { try MainActor.assumeIsolated { try check() } }

    private static func check() throws {
        func require(_ ok: Bool, _ what: String) throws { if !ok { throw Failure(description: what) } }
        var s = AppearanceSettings()
        s.showPagination = true
        let surface = CandidateSurface(settings: s)
        var frames: [CandidateSurface.Presented] = []
        surface.onPresent = { frames.append($0) }
        let rows = ["输入法", "输入", "宿儒"].map { CandidatePage.Row(text: $0, comment: nil, label: nil) }
        surface.show(page: CandidatePage(rows: rows, highlighted: 0, number: 0, last: false), message: nil, maxWidth: 1000, scale: 2)
        guard let layout = surface.layoutResult, frames.count == 1, layout.cells.count == 3 else {
            throw Failure(description: "Candidates are drawn at once without a scene")
        }
        let size = layout.pointSize
        let area = PanelClickArea(frame: NSRect(origin: .zero, size: size))
        var chosen: [CandidateAction] = []
        area.action = { surface.action(at: $0) }
        area.perform = { chosen.append($0) }
        func click(_ down: NSPoint, _ up: NSPoint? = nil) { area.press(at: down); area.release(at: up ?? down) }
        func center(_ i: Int) -> NSPoint { NSPoint(x: layout.cells[i].midX / 2, y: size.height - layout.cells[i].midY / 2) }
        let next = NSPoint(x: size.width - CGFloat(s.panelPaddingX) - 8, y: center(0).y), previous = NSPoint(x: next.x - 14, y: next.y)
        let gap = NSPoint(x: 1, y: center(0).y)
        click(center(0)); click(center(1))
        click(center(0), center(1))   // 按下后移开再松手：不选
        click(gap); click(gap, center(0))
        click(previous)               // 第一页，不能往前翻
        click(next)
        area.release(at: center(0))   // 没有按下过
        try require(chosen == [.select(0), .select(1), .next], "Clicks reach the right candidates: \(chosen)")

        // 箭头调大、拉开后，点击范围跟着箭头走
        s.pagerFontSize = 28; s.pagerSpacing = 10
        let big = CandidateSurface(settings: s)
        big.show(page: CandidatePage(rows: rows, highlighted: 0, number: 1, last: false), message: nil, maxWidth: 1000, scale: 2)
        guard let l = big.layoutResult else { throw Failure(description: "Large arrows are laid out") }
        try require(abs(l.pointSize.width - size.width - 32) <= 1, "Arrow cells grow with the arrows")
        for (sign, action) in [("‹", CandidateAction.previous), ("›", .next)] {
            guard let t = l.texts.first(where: { $0.string.string == sign }) else { throw Failure(description: "Arrow \(sign) is drawn") }
            let at = NSPoint(x: t.origin.x / 2 + t.string.size().width / 2, y: l.pointSize.height / 2)
            for dx in [-10.0, 0, 10] { try require(big.action(at: NSPoint(x: at.x + dx, y: at.y)) == action, "Arrow \(sign) reacts around its glyph") }
        }

        // 间距从箭头看得见的边量起：0 就是挨着，点两边仍各是各的
        for gap in [0.0, 6] {
            s.nodeStyles = ["pagerGap": .number(gap)]
            let near = CandidateSurface(settings: s)
            near.show(page: CandidatePage(rows: rows, highlighted: 0, number: 1, last: false), message: nil, maxWidth: 1000, scale: 2)
            guard let l = near.layoutResult, let a = l.texts.first(where: { $0.string.string == "‹" }), let b = l.texts.first(where: { $0.string.string == "›" }) else { throw Failure(description: "Close arrows are drawn") }
            func ink(_ t: NSAttributedString) -> CGRect { CTLineGetBoundsWithOptions(CTLineCreateWithAttributedString(t), .useGlyphPathBounds) }
            let left = a.origin.x / 2 + ink(a.string).maxX, right = b.origin.x / 2 + ink(b.string).minX
            try require(abs(right - left - gap) <= 1.1, "Arrows are \(gap) pt apart: \(right - left)")
            let y = l.pointSize.height / 2
            try require(near.action(at: NSPoint(x: left - 3, y: y)) == .previous && near.action(at: NSPoint(x: right + 3, y: y)) == .next, "Close arrows keep their own clicks")
        }
        s.nodeStyles = nil

        // 整体缩放：窗口、点击位置和辅助功能的位置一起变，图仍按屏幕像素出
        let normal = frames[0].box
        surface.zoom = 0.85
        guard let small = surface.layoutResult, let shown = frames.last else { throw Failure(description: "Scaled candidates are drawn") }
        try require(abs(small.scale - 1.7) < 0.001 && abs(shown.box.width - normal.width * 0.85) <= 1.5, "The window follows its scale: \(shown.box) \(normal)")
        try require(surface.action(at: NSPoint(x: small.cells[2].midX / 2, y: shown.box.height - small.cells[2].midY / 2)) == .select(2), "Clicks follow the scale")
        surface.zoom = 1
        try require(surface.layer?.sublayerTransform.m11 == 1 && surface.layoutResult?.scale == 2, "Back to the original size")

        // 序号很小时，AI 标记仍有候选字号的 0.74 倍；缩小候选窗时在屏幕上不小于下限；调小标记的仍然算数
        let tiny = NSFont.systemFont(ofSize: 10)
        func side(_ scale: CGFloat, _ zoom: CGFloat, _ text: CGFloat = 16) -> CGFloat {
            let base = BadgeGlyph.base(comment: tiny, textSize: text, scale: scale, zoom: zoom)
            let box = BadgeGlyph.diamondBox(font: base.withSize(base.pointSize * scale))
            return min(box.width, box.height) * zoom
        }
        try require(abs(side(1, 1) - 11.84) < 0.05 && abs(side(1, 0.7) - BadgeGlyph.leastShown) < 0.05, "Badges keep a readable size")
        try require(abs(side(0.5, 1) - 5.92) < 0.05 && abs(side(0.5, 0.7) - 5.92) < 0.05 && side(1, 1.5) > 17, "Badges still follow their own scale")
        try require(BadgeGlyph.base(comment: tiny, textSize: 10, scale: 1, zoom: 1) == tiny, "Large enough badges stay as they were")

        // 放不下时横向滚动，选中的候选总在可见范围内
        let long = (0..<9).map { CandidatePage.Row(text: "很长很长的候选词\($0)", comment: nil, label: nil) }
        surface.show(page: CandidatePage(rows: long, highlighted: 8, number: 0, last: true), message: nil, maxWidth: 300, scale: 2)
        guard let wide = surface.layoutResult else { throw Failure(description: "Long lists are laid out") }
        try require(wide.pointSize.width <= 300 && wide.rowsWidth > wide.viewport.width, "Long lists stay within the width limit")
        try require(wide.viewport.insetBy(dx: -1, dy: -1).contains(wide.cells[8]), "The selected candidate is scrolled into view")
        try require((surface.accessibilityChildren()?.count ?? 0) == 9, "Every candidate is reachable by accessibility")
        surface.clear()
        try require(surface.action(at: center(0)) == nil && surface.accessibilityChildren()?.isEmpty == true, "Hidden panels keep no candidates")

        // 提示的字和底色太接近时换成看得清的颜色；背景图垫在下面时按画出来的样子判断
        func notice(_ text: String, on panel: String, image: CGImage? = nil) -> String? {
            var s = AppearanceSettings()
            (s.textColorHex, s.panelBackgroundHex) = (text, panel)
            let surface = CandidateSurface(settings: s)
            surface.apply(s, decorations: .init(background: image), userDataDir: URL(fileURLWithPath: "/var/empty"))
            surface.show(page: nil, message: "英", maxWidth: 1000, scale: 2)
            return (surface.layoutResult?.texts.first?.string.attribute(.foregroundColor, at: 0, effectiveRange: nil) as? NSColor)
                .map(AppearanceSettings.hexString(from:))
        }
        let ink = CGContext(data: nil, width: 60, height: 40, bitsPerComponent: 8, bytesPerRow: 0, space: CGColorSpace(name: CGColorSpace.sRGB)!,
                            bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
        ink.setFillColor(red: 0.05, green: 0.05, blue: 0.15, alpha: 1)
        ink.fill(CGRect(x: 0, y: 0, width: 60, height: 40))
        try require(notice("#FFFFFF", on: "#FCFCFD") == "#1F1F1F" && notice("#202020", on: "#101018") == "#FFFFFF", "Unreadable notices change colour")
        try require(notice("#333333", on: "#FFFFFF") == "#333333" && notice("#FFFFFF", on: "#FFFFFF20") == "#FFFFFF", "Readable or see-through notices stay")
        try require(notice("#FFFFFF", on: "#FFFFFF", image: ink.makeImage()) == "#FFFFFF", "Notices are judged on the background image")

        // 显示用的窗口不接收鼠标，点击区接收，且不抢焦点
        let clicks = PanelClickWindow()
        try require(CandidatePanel().ignoresMouseEvents && !clicks.ignoresMouseEvents && !clicks.canBecomeKey && !clicks.isVisible,
                    "Only the click area takes the mouse")
    }
}
