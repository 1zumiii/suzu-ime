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

        // 放不下时横向滚动，选中的候选总在可见范围内
        let long = (0..<9).map { CandidatePage.Row(text: "很长很长的候选词\($0)", comment: nil, label: nil) }
        surface.show(page: CandidatePage(rows: long, highlighted: 8, number: 0, last: true), message: nil, maxWidth: 300, scale: 2)
        guard let wide = surface.layoutResult else { throw Failure(description: "Long lists are laid out") }
        try require(wide.pointSize.width <= 300 && wide.rowsWidth > wide.viewport.width, "Long lists stay within the width limit")
        try require(wide.viewport.insetBy(dx: -1, dy: -1).contains(wide.cells[8]), "The selected candidate is scrolled into view")
        try require((surface.accessibilityChildren()?.count ?? 0) == 9, "Every candidate is reachable by accessibility")
        surface.clear()
        try require(surface.action(at: center(0)) == nil && surface.accessibilityChildren()?.isEmpty == true, "Hidden panels keep no candidates")

        // 显示用的窗口不接收鼠标，点击区接收，且不抢焦点
        let clicks = PanelClickWindow()
        try require(CandidatePanel().ignoresMouseEvents && !clicks.ignoresMouseEvents && !clicks.canBecomeKey && !clicks.isVisible,
                    "Only the click area takes the mouse")
    }
}
