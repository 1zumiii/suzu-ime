import AppKit

/// 候选窗摆在哪里
extension FrontendChecks {
    /// 发光只加在字的周围，字本身不变；选中的候选用自己的一组
    static func glow() throws {
        let read = try JSONDecoder().decode(AppearanceSettings.self, from: Data(##"{"textGlowColorHex":"","highlightTextGlowColorHex":"#FF0000","highlightTextGlowSize":90,"highlightTextGlowStrength":1}"##.utf8)).clamped()
        try check(read.textGlowColorHex == nil && read.highlightTextGlowSize == 12 && read.highlightTextGlowStrength == nil, "Glow settings are clamped")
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
