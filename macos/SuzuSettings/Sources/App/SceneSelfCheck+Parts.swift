import AppKit

/// 贴图导入，部件的通用属性、底板花样与像素化：界面上能调到的值引擎都收
extension SceneSelfCheck {
    static func partProps(_ root: URL) throws {
        let m = try Machine(root), vm = m.studio
        vm.newScene()
        func sound(_ what: String) throws {
            do { _ = try SceneTheme.load(vm.scene?.data ?? Data()) { _ in nil } } catch let e as SceneTheme.LoadError { throw Failure(detail: "\(what)：\(e.reason)", line: #line) }
        }

        let image = m.dir.appendingPathComponent("tile.png")
        guard let rep = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: 3, pixelsHigh: 2, bitsPerSample: 8, samplesPerPixel: 4, hasAlpha: true, isPlanar: false,
                                         colorSpaceName: .deviceRGB, bytesPerRow: 12, bitsPerPixel: 32), let raw = rep.bitmapData else { throw Failure(detail: "画不出图片", line: #line) }
        for (i, v) in ([255, 0, 0, 255, 0, 0, 0, 0, 0, 0, 255, 255, 255, 0, 0, 255, 255, 0, 0, 255, 0, 0, 0, 0] as [UInt8]).enumerated() { raw[i] = v }
        try rep.representation(using: .png, properties: [:])!.write(to: image)
        vm.importSprite(image, replacing: false)
        try check(vm.part?.kind == .sprite && vm.partName == "tile" && vm.spriteFrames == 1, "导入后选中新贴图")
        try check(vm.prop(["rows"])?.items.compactMap(\.string) == ["a.b", "aa."], "贴图的透明处和颜色")
        try sound("导入贴图")

        for anchor in ["item", "pager", "header", "selected", "panel"] {
            vm.anchor = anchor
            try check(vm.anchor == anchor && vm.addOns.contains { $0.id == "selected_look" } == (anchor == "item"), "锚点 \(anchor)")
        }
        vm.anchor = "item"
        for e in vm.addOns { vm.setAddOn(e, true) }
        vm.setNumber(["on", "select", "turn"], index: 2, -20, [0, 0, 0])
        vm.setNumber(["on", "page", "stagger"], 0.05)
        vm.setProp(["route", "back"], .bool(false))
        vm.setCut("cut_x", 0, 0.9)
        try check(vm.number(["stretch", "cut_x"], index: 0, [0.4, 0.6]) == 0.9 && vm.number(["stretch", "cut_x"], index: 1, [0.4, 0.6]) == 0.9, "中段左边界推着右边界走")
        vm.setCut("cut_x", 1, 0.3)
        try check(vm.number(["stretch", "cut_x"], index: 0, [0.4, 0.6]) == 0.3 && vm.number(["stretch", "cut_x"], index: 1, [0.4, 0.6]) == 0.3, "中段右边界推着左边界走")
        try check(vm.prop(["route", "back"])?.bool == false, "关掉往返要留得住")
        try sound("通用效果")
        try check(vm.scene?.minAppVersion == "3.7.0", "写出最低版本")

        vm.select(.panel)
        for id in ["scanlines", "noise", "sweep"] { vm.setBoxEffect(id, true) }
        vm.setSurface("lines", "speed", 12)
        vm.setSurfaceColor("sweep", "#88CCFF")
        try check(vm.surfaceNumber("lines", "speed", 0) == 12 && vm.surfaceColor("sweep", "") == "#88CCFF", "底板花样")
        vm.pixelated = true
        vm.setPixel("cell", 3)
        vm.setPixel("text", 1.5)
        try sound("花样与像素化")
        for id in ["scanlines", "noise", "sweep"] { vm.setBoxEffect(id, false) }
        vm.pixelated = false
        try check(!vm.boxEffects.contains("noise") && !vm.pixelated, "移除花样与像素化")
        try sound("移除之后")
        m.save()
    }
}
