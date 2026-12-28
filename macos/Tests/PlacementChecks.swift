import AppKit

/// 候选窗摆在哪里
extension FrontendChecks {
    /// 发光只加在字的周围，字本身不变；选中的候选用自己的一组
    static func glow() throws {
        let read = try JSONDecoder().decode(AppearanceSettings.self, from: Data(##"{"textGlowColorHex":"","highlightTextGlowColorHex":"#FF0000","highlightTextGlowSize":90,"highlightTextGlowStrength":1}"##.utf8)).clamped()
        try check(read.textGlowColorHex == nil && read.highlightTextGlowSize == 12 && read.highlightTextGlowStrength == 1, "Glow settings are clamped")
        func draw(_ s: AppearanceSettings) throws -> (pixels: [UInt8], stride: Int, first: CGRect, second: CGRect) {
            let page = CandidatePage(rows: ["你好", "您好"].map { .init(text: $0, comment: nil, label: nil) }, highlighted: 0, number: 0, last: true)
            guard let layout = CandidateTypesetter(style: CandidateStyle(s, scene: nil))?.layout(page, message: nil, maxWidth: 800, scrollX: 0, scale: 2),
                  let image = layout.drawContent(scene: nil), let data = image.dataProvider?.data as Data? else { throw Failure(detail: "glow: no image") }
            return ([UInt8](data), image.bytesPerRow, layout.cells[0], layout.cells[1])
        }
        var s = AppearanceSettings()
        s.highlightBackgroundHex = "#000000"; s.highlightTextColorHex = "#FFFFFF"
        let plain = try draw(s)
        s.highlightTextGlowColorHex = "#FF0000"; s.highlightTextGlowStrength = 2
        let lit = try draw(s)
        var red = 0, moved = 0, white = 0
        for (cell, own) in [(plain.first, true), (plain.second, false)] {
            for y in Int(cell.minY)..<Int(cell.maxY) {
                for x in Int(cell.minX)..<Int(cell.maxX) {
                    let i = y * plain.stride + x * 4, changed = plain.pixels[i..<i + 4] != lit.pixels[i..<i + 4]
                    if !own { moved += changed ? 1 : 0; continue }
                    if plain.pixels[i] == 255, changed { white += 1 }
                    if lit.pixels[i + 2] > 60, lit.pixels[i] < 20 { red += 1 }
                }
            }
        }
        try check(red > 200 && white == 0 && moved == 0, "Glow surrounds the selected text only (\(red), \(white), \(moved))")
    }

    /// 填充和描边改了字本身，投影只画在字下面；四角圆角、关掉的选中底板都照设置来
    static func styled() throws {
        func draw(_ json: String) throws -> (layout: CandidateLayout, pixels: [UInt8], stride: Int) {
            let s = try JSONDecoder().decode(AppearanceSettings.self, from: Data(json.utf8)).clamped()
            let page = CandidatePage(rows: ["你好", "您好"].map { .init(text: $0, comment: nil, label: nil) }, highlighted: 0, number: 0, last: true)
            guard let layout = CandidateTypesetter(style: CandidateStyle(s, scene: nil))?.layout(page, message: nil, maxWidth: 800, scrollX: 0, scale: 2),
                  let image = layout.drawContent(scene: nil), let data = image.dataProvider?.data as Data? else { throw Failure(detail: "styled: no image") }
            return (layout, [UInt8](data), image.bytesPerRow)
        }
        func count(_ d: (layout: CandidateLayout, pixels: [UInt8], stride: Int), cell: Int, _ test: (_ b: Int, _ g: Int, _ r: Int, _ a: Int, _ y: Double) -> Bool) -> Int {
            let c = d.layout.cells[cell]
            var n = 0
            for y in Int(c.minY)..<Int(c.maxY) { for x in Int(c.minX)..<Int(c.maxX) {
                let i = y * d.stride + x * 4
                if test(Int(d.pixels[i]), Int(d.pixels[i + 1]), Int(d.pixels[i + 2]), Int(d.pixels[i + 3]), (Double(y) - c.minY) / c.height) { n += 1 }
            } }
            return n
        }
        let ramp = try draw(##"{"showPagination":false,"nodeStyles":{"textFill":"linear","textFillRamp":"#FF0000@0,#0000FF@1"}}"##)
        let top = count(ramp, cell: 1) { b, _, r, a, y in a > 200 && y < 0.45 && r > b }, low = count(ramp, cell: 1) { b, _, r, a, y in a > 200 && y > 0.6 && b > r }
        let wrong = count(ramp, cell: 1) { b, _, r, a, y in a > 200 && (y < 0.35 && b > r || y > 0.7 && r > b) }
        try check(top > 50 && low > 50 && wrong == 0, "Text gradient runs from top to bottom (\(top), \(low), \(wrong))")
        try check(count(ramp, cell: 0) { b, _, r, a, _ in a > 200 && r > 200 && b < 40 } == 0, "Fill does not carry over to the selected text")
        let edge = try draw(##"{"showPagination":false,"nodeStyles":{"textOutlineColorHex":"#00FF00","textOutlineWidth":2}}"##)
        try check(count(edge, cell: 1) { b, g, r, a, _ in a > 200 && g > 200 && r < 40 && b < 40 } > 100, "Outline surrounds the text")
        let wide = try draw(#"{"showPagination":false,"nodeStyles":{"textLetterSpacing":6,"textItalic":true}}"#), plain = try draw(#"{"showPagination":false}"#)
        try check(wide.layout.cells[1].width - plain.layout.cells[1].width == 24 && wide.layout.texts.allSatisfy { $0.node != .text || $0.slanted }, "Letter spacing widens the text")
        let hidden = try draw(#"{"nodeStyles":{"showHighlight":false,"cornerTopLeft":10,"cornerBottomRight":0}}"#)
        try check(hidden.layout.highlight == nil && hidden.layout.cells.count == 2, "The highlight can be turned off")
        try check(hidden.layout.panel.corners.topLeft == 20 && hidden.layout.panel.corners.bottomRight == 0 && !hidden.layout.panel.corners.even, "Corners are set one by one")
        var c = BoxCorners(0)
        c.topLeft = 10
        let path = c.path(CGRect(x: 0, y: 0, width: 40, height: 30))
        try check(!path.contains(CGPoint(x: 1, y: 29)) && path.contains(CGPoint(x: 1, y: 1)) && path.contains(CGPoint(x: 39, y: 29)), "Only the top left corner is round")
    }

    /// 液面漫过的地方换色：序号、文字、AI 标和中英提示都有泡到、没泡到两种样子
    static func dipped() throws {
        let json = ##"{"version":1,"name":"t","pixel":{"cell":2,"ramps":{"g":{"colors":["#101010","#202020","#303030","#404040","#505050","#606060","#707070","#808080"]}},"vessel":{"wall":"g","liquid":"g","cap":"g"},"parts":[]},"text":{"text":"#405060","selected":"#FFFFFF","preedit":"#FFFFFF","label":"#506070","comment":"#405060","marker":"#FFFF00","badge":"#FFFFFF"}}"##
        let scene = try SceneTheme.load(Data(json.utf8)) { _ in nil }
        guard scene.takesText, let setter = CandidateTypesetter(style: CandidateStyle(AppearanceSettings(), scene: scene)),
              let row = setter.layout(CandidatePage(rows: [.init(text: "你好", comment: "◈", label: nil)], highlighted: 0, number: 0, last: true), message: nil, maxWidth: 800, scrollX: 0, scale: 2),
              let hint = setter.notice("英", scale: 2) else { throw Failure(detail: "dipped: no layout") }
        for (t, name) in row.texts.filter(\.clipped).map({ ($0, "row") }) + [(hint.texts[0], "notice")] {
            guard let dry = t.dry, let wet = t.wet else { throw Failure(detail: "dipped: \(name) has one look only") }
            try check(!dry.isEqual(to: wet), "Dipped \(name) text changes colour")
        }
        try check(row.ink(scene: scene, margin: 8) != nil && hint.ink(scene: scene, margin: 8) != nil, "The scene draws rows and notices")
    }

    static func geometry() throws {
        let left = NSRect(x: -1280, y: -140, width: 1280, height: 900)
        let right = NSRect(x: 0, y: 0, width: 1440, height: 900)
        let anchor = NSRect(x: -16, y: -120, width: 2, height: 18)
        let size = NSSize(width: 260, height: 188)
        let above = PanelPlacement.frame(size: size, anchor: anchor, visible: left, scale: 2)
        try check(PanelPlacement.screenIndex(for: anchor, frames: [left, right]) == 0, "Secondary display")
        try check(left.contains(above) && above.minY > anchor.maxY, "Flip above and clamp at the right edge")
        let top = NSRect(x: 43.2, y: 800, width: 2, height: 18)
        let below = PanelPlacement.frame(size: size, anchor: top, visible: right, scale: 2)
        try check(right.contains(below) && below.maxY < top.minY && below.minX * 2 == 86, "Place below and pixel-align")
        // 装置比候选框高、比候选框宽：上下都不压住光标那一行，候选框仍对齐光标，靠边时整台留在屏幕内
        let solid = NSRect(x: -56, y: -24, width: 340, height: 250)
        let mid = NSRect(x: 400, y: 500, width: 2, height: 18), low = NSRect(x: 400, y: 100, width: 2, height: 18)
        func place(_ a: NSRect) -> NSRect { PanelPlacement.frame(size: size, solid: solid, anchor: a, visible: right, scale: 2) }
        func whole(_ b: NSRect) -> NSRect { solid.offsetBy(dx: b.minX, dy: b.minY) }
        try check(place(mid).minX == 400 && whole(place(mid)).maxY < mid.minY, "Protruding parts stay below the line")
        try check(whole(place(low)).minY > low.maxY, "Protruding parts stay above the line")
        try check(right.contains(whole(place(NSRect(x: 2, y: 500, width: 2, height: 18)))) && right.contains(whole(place(NSRect(x: 1430, y: 500, width: 2, height: 18)))), "Protruding parts stay on screen")
        try check(PanelPlacement.frame(size: size, solid: NSRect(origin: .zero, size: size), anchor: top, visible: right, scale: 2) == below, "Plain panels do not move")
        try check(PanelPlacement.screenIndex(for: .zero, frames: [left, right]) == nil, "Invalid host anchor")
    }
}
