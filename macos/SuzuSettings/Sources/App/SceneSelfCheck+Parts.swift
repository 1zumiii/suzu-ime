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
        vm.usesHDR = true
        vm.hdrStrength = 80
        try check(vm.hdrStrength == 80 && vm.scene?.minAppVersion == "4.2.0", "高动态范围")
        try sound("高动态范围")
        vm.usesHDR = false
        try check(!vm.usesHDR && vm.scene?.minAppVersion == "3.7.0", "移除高动态范围")
        for p in ParticlePreset.allCases {
            vm.addParticles(p)
            try check(vm.part?.kind == .particles && vm.partName == p.title && vm.scene?.minAppVersion == "4.2.0", "添加粒子 \(p.title)")
            try sound("粒子 \(p.title)")
        }
        let seed = vm.number(["seed"], 1)
        vm.reseedParticles()
        try check(vm.number(["seed"], 1) != seed, "换一种随机")
        vm.setNumber(["burst", "type"], 20)
        vm.setSpan("life", 0, 9, [0.6, 1.2])
        try check(vm.number(["life"], index: 0, [0, 0]) == 9 && vm.number(["life"], index: 1, [0, 0]) == 9, "寿命的一头推着另一头走")
        vm.particleRamp = false
        try check(vm.particleStops.count == 1 && vm.prop(["stops"]) == nil, "只用一种颜色")
        vm.particleRamp = true
        try sound("粒子的颜色")
        vm.particleShape = "picture"
        try sound("用贴图")
        vm.importParticlePicture(image)
        try check(vm.prop(["rows"])?.items.compactMap(\.string) == ["a.b", "aa."] && vm.prop(["colors"]) == nil, "换成自己的图")
        try sound("自己的图")
        vm.usePreset(.snow)
        try check(vm.partName == "飘雪" && vm.prop(["rows"]) == nil && vm.particleShape == "dot", "套用预设")
        vm.partName = "落雪"
        vm.usePreset(.sparks)
        try check(vm.partName == "落雪", "自己起的名字留着")
        vm.addParticles(.petals)
        vm.addParticles(.petals)
        try check(vm.scene?.parts.filter { $0.kind == .particles }.count == ScenePartKind.particles.limit, "粒子的数量上限")
        while let p = vm.scene?.parts.first(where: { $0.kind == .particles }) { vm.select(.part(p)); vm.deletePart() }
        try check(vm.scene?.minAppVersion == "3.7.0", "删掉粒子")
        m.save()
    }

    /// 自带的晶体换成透光的材质，当作建模软件导出的玻璃模型
    nonisolated static func clearModel(in dir: URL) throws -> URL {
        guard let from = SceneFiles.find("crystal.glb", in: [SceneFiles.bundled].compactMap { $0 }) else { throw Failure(detail: "没有自带的模型", line: #line) }
        let raw = [UInt8](try Data(contentsOf: from))
        func word(_ at: Int) -> Int { (0..<4).reduce(0) { $0 | Int(raw[at + $1]) << (8 * $1) } }
        func bytes(_ v: Int) -> [UInt8] { (0..<4).map { UInt8(v >> (8 * $0) & 0xFF) } }
        let json = word(12)
        var text = String(decoding: raw[20..<20 + json], as: UTF8.self).replacingOccurrences(of: #"{"name":"gold","#, with:
            #"{"name":"gold","extensions":{"KHR_materials_transmission":{"transmissionFactor":0.9},"KHR_materials_ior":{"ior":1.7}},"#)
        while text.utf8.count % 4 != 0 { text += " " }
        let rest = Array(raw[(20 + json)...]), file = dir.appendingPathComponent("glassy.glb")
        try Data(raw[0..<8] + bytes(20 + text.utf8.count + rest.count) + bytes(text.utf8.count) + raw[16..<20] + Array(text.utf8) + rest).write(to: file)
        return file
    }

    /// 透光材质：加上、换预设、调数值、移除，导入时认得出来
    @MainActor static func refraction(_ root: URL) throws {
        let m = try Machine(root), vm = m.studio
        vm.newScene()
        vm.addModel(file: "crystal.glb", name: "晶体")
        try check(!vm.clearPart && vm.prop(["refract"]) == nil && vm.scene?.minAppVersion != "4.2.0", "自带的模型默认不透光")
        guard let addOn = vm.addOns.first(where: { $0.id == "refract" }) else { throw Failure(detail: "模型没有透光材质", line: #line) }
        vm.setAddOn(addOn, true)
        try check(vm.clearPart && vm.clearPreset == .gem && vm.scene?.minAppVersion == "4.2.0" && vm.modelGlass.tint != "#FFFFFF", "加上透光材质")
        for preset in SceneStudio.ClearPreset.allCases {
            vm.clearPreset = preset
            try check(vm.clearPreset == preset, "透光预设 \(preset)")
        }
        vm.setNumber(["refract", "amount"], 0.6)
        try check(vm.clearPreset == nil && vm.number(["refract", "ior"], 0) == 1.33 && vm.number(["refract", "amount"], 0) == 0.6, "调过之后是自定义")
        do { _ = try SceneTheme.load(vm.scene?.data ?? Data()) { SceneFiles.find($0, in: SceneFiles.directories(m.dir)).flatMap { try? Data(contentsOf: $0) } } } catch let e as SceneTheme.LoadError { throw Failure(detail: e.reason, line: #line) }
        vm.setAddOn(addOn, false)
        try check(!vm.clearPart && !(vm.scene?.text.contains("refract") ?? true), "移除透光材质")

        m.importModel(try clearModel(in: m.dir)) { SceneModels.check($0) }
        try check(vm.partName == "glassy" && vm.clearPart && vm.clearPreset == .own && abs(vm.modelGlass.ior - 1.7) < 0.001 && abs(vm.modelGlass.amount - 0.9) < 0.001, "导入时按文件启用透光")
        m.save()
    }
}
