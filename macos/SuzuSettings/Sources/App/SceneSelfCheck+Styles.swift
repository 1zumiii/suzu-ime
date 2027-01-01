import AppKit

/// 文字的填充、描边等整组跟随的样式，四角圆角，边框“无”，渐变色标和能加上移除的效果
extension SceneSelfCheck {
    static func styles(_ root: URL) throws {
        try textStyles(root)
        try fillImage(root)
        try plainBoards(root)
        try sceneBoards(root)
        try addOns(root)
        try pace()
    }

    private static func module(_ id: String) throws -> NodeModule {
        guard let m = NodeTable.modules.first(where: { $0.id == id }) else { throw Failure(detail: "没有 \(id)", line: #line) }
        return m
    }

    private static func textStyles(_ root: URL) throws {
        let m = try Machine(root), vm = m.studio, outline = try module("outline"), shadow = try module("shadow")
        try check(NodeTable.modules.filter { $0.tier == .extra }.map(\.id).first == "outline", "描边在“＋”里排第一")
        func look(_ node: TextNode, _ active: Bool) -> TextStyles.Look? { TextStyles(m.store.appearance, in: m.dir).look(node, active: active) }

        vm.select(.text)
        vm.setTextColor("#202020")
        vm.addEffect(outline)
        try check(vm.effect(outline) == .own && vm.effectNumber(outline, "width") == 1 && vm.effectColor(outline) == "#FFFFFF", "深色字加白边")
        vm.setEffect(outline, "width", .number(2))
        vm.setItemActive(true)
        try check(vm.effect(outline) == .inherited && vm.effectNumber(outline, "width") == 2 && look(.text, true)?.style.edge_width == 2, "选中跟随平时的描边")
        // 只改一项，其余先抄过来
        vm.setEffect(outline, "color", .string("#FF0000"))
        try check(vm.effect(outline) == .own && vm.effectNumber(outline, "width") == 2 && look(.text, true)?.style.edge_color.r == 255, "改颜色不丢宽度")
        try check(look(.text, false)?.style.edge_color.g == 255, "平时的描边不变")
        vm.select(.label)
        try check(vm.effect(outline) == .inherited && vm.effectColor(outline) == "#FF0000", "序号跟随选中的文字")
        vm.removeEffect(outline)
        try check(vm.effect(outline) == .off && look(.label, true) == nil, "移除跟随来的就是关闭")
        vm.followEffect(outline)
        try check(vm.effect(outline) == .inherited, "恢复跟随")

        vm.setItemActive(false)
        vm.select(.text)
        vm.addEffect(shadow)
        try check(vm.effectColor(shadow) == "#00000099" && vm.effectNumber(shadow, "y") == 1 && vm.effectNumber(shadow, "blur") == 2, "投影的初值")
        vm.setEffect(shadow, "x", .number(-16))
        vm.set(vm.param("offset_x")!, .number(-3))
        try check(vm.effectNumber(shadow, "x") == -16 && vm.number(vm.param("offset_x")!) == -3, "往左、往上的偏移照实显示")
        vm.setEffect(shadow, "x", .number(0))
        vm.set(vm.param("offset_x")!, nil)
        vm.setTextFill("linear")
        try check(vm.textStops.count == 2 && vm.textStops[0].hex == "#202020" && look(.text, false)?.style.fill == 1, "渐变从原来的颜色起")
        vm.textStops = RampStop.adding(vm.textStops, at: 0.25)!.stops
        try check(vm.textStops.map(\.at) == [0, 0.25, 1], "加色标")
        try check(TextStyles(m.store.appearance, in: m.dir).look(.text, active: true)?.style.fill == 0, "填充不跟随")
        vm.set(vm.param("italic")!, .bool(true))
        vm.set(vm.param("letter_spacing")!, .number(1.5))
        m.save()
        let read = AppearanceSettings.load(from: m.dir), style = CandidateStyle(read, scene: nil, in: m.dir)
        try check(read == m.store.appearance && style.slanted.contains(.text) && style.gaps[.text] == 1.5, "斜体和字间距存下来")
        // 三端共用的键名对得上，数值不会被收走
        guard let back = AppearanceCore.call("to_package", ["flat": AppearanceCore.flat(read)])?["package"] ?? AppearanceCore.call("to_package", ["flat": AppearanceCore.flat(read)]) else {
            throw Failure(detail: "外观包转不过去", line: #line)
        }
        try check(back.text(indented: false).contains("textFillRamp"), "外观包里没有渐变")

        // 发光还跟着很弱的强度时换颜色，改用自己的强度
        let glow = try module("glow")
        vm.addEffect(glow)
        vm.setEffect(glow, "strength", .number(0.2))
        vm.setItemActive(true)
        vm.setEffect(glow, "color", .string("#00FF00"))
        try check(vm.effectNumber(glow, "strength") == 1, "换颜色后看得见")
    }

    /// 填充图片跟着外观包走
    private static func fillImage(_ root: URL) throws {
        let m = try Machine(root), skins = SkinImages.directory(in: m.dir)
        try FileManager.default.createDirectory(at: skins, withIntermediateDirectories: true)
        guard let bits = PixelBuffer(width: 4, height: 4) else { throw Failure(detail: "画不出图片", line: #line) }
        bits.context.setFillColor(CGColor(srgbRed: 1, green: 0, blue: 0, alpha: 1))
        bits.context.fill(CGRect(x: 0, y: 0, width: 4, height: 4))
        guard let png = bits.context.makeImage().flatMap(ThemePreview.png) else { throw Failure(detail: "画不出图片", line: #line) }
        try png.write(to: skins.appendingPathComponent("04-fill-a.png"))
        m.store.updateAppearance { $0.nodeStyles = ["highlightTextFill": .text("image"), "highlightTextFillImage": .text("04-fill-a.png")] }
        try check(TextStyles(m.store.appearance, in: m.dir).look(.text, active: true)?.image?.width == 4, "填充图片读得到")
        m.save()
        let zip = m.dir.appendingPathComponent("theme.zip")
        try ThemeArchive.export(m.store.appearance, from: m.dir, to: zip)
        let names = try ThemeArchive.read(zip).images.keys
        try check(names.contains { $0.contains("04-highlight-text") }, "主题包里的图片：\(names)")
        let other = m.dir.appendingPathComponent("other")
        let copy = try ThemeArchive.cloneImages(m.store.appearance, from: m.dir, into: other)
        try check(FillImage.load(copy.fillImages["highlightTextFillImage"] ?? "", in: other)?.width == 4, "换主题时图片一起过去")
        // 没有图片时按纯色写字
        try check(TextStyles(m.store.appearance, in: m.dir.appendingPathComponent("none")).look(.text, active: true) == nil, "图片不在时")
    }

    private static func plainBoards(_ root: URL) throws {
        let m = try Machine(root) { $0.borderWidth = 2; $0.cornerRadius = 30 }, vm = m.studio
        try check(m.store.appearance.cornerRadius == 30 && vm.borderInUse == .line, "圆角到 40")
        vm.select(.base)
        vm.pickBorder(.none)
        try check(m.store.appearance.borderWidth == 0 && vm.borderInUse == .none && vm.borderShown == .none, "去掉边框")
        vm.settle()
        vm.undo()
        try check(m.store.appearance.borderWidth == 2 && vm.borderShown == .line, "撤销后换回线条")
        vm.pickBorder(.none)
        vm.pickBorder(.line)
        try check(m.store.appearance.borderWidth == 1, "没有边框时选线条就画一条")

        vm.select(.highlight)
        vm.setCorner(.highlight, 2, 0)
        vm.setCorner(.panel, 0, 12)
        vm.highlightShown = false
        m.save()
        let read = AppearanceSettings.load(from: m.dir), config = CandidateStyle(read, scene: nil).config
        try check(!read.showsHighlight && config.show_highlight == 0 && vm.effectsToAdd.isEmpty, "选中底板关掉")
        try check(config.corners_pt.0 == 12 && config.corners_pt.1 == -1 && config.hl_corners_pt.2 == 0, "四角圆角")
        vm.highlightShown = true
        try check(m.store.appearance.nodeStyles?["showHighlight"] == nil, "打开后不留多余的键")
        try check(InspectorActions.reset(m.store.appearance, .highlight, sceneOff: true).ownCorners(.highlight) == [-1, -1, -1, -1], "重置圆角")

        // 背景和边框各重置各的
        var framed = AppearanceSettings()
        framed.borderWidth = 3; framed.borderColorHex = "#FF0000"; framed.cornerRadius = 30
        let back = InspectorActions.reset(framed, .panel, sceneOff: true)
        try check(back.borderWidth == 3 && back.borderColorHex == "#FF0000" && back.cornerRadius != 30, "重置背景不动边框")
        let line = InspectorActions.reset(framed, .base, sceneOff: true)
        try check(line.borderWidth == 0 && line.borderColorHex != "#FF0000" && line.cornerRadius == 30, "重置边框")
    }

    private static func sceneBoards(_ root: URL) throws {
        let m = try Machine(root) { $0.borderWidth = 1.5 }, vm = m.studio
        vm.newScene()
        vm.select(.base)
        try check(vm.borderShown == .line, "空白场景接过来的描边")
        vm.pickBorder(.none)
        try check(!vm.hasLine && vm.borderInUse == .none, "场景里去掉边框")
        vm.pickBorder(.line)
        try check(vm.hasLine, "场景里画回一条")
        vm.setBoard(.base, true)
        vm.pickBorder(.solid)
        vm.frameWidth = 6
        try equal([6, 6, 6, 6], (0..<4).map(vm.side))
        vm.pickBorder(.none)
        try check(!vm.hasBoard(.base) && !vm.hasLine, "实体边框一起去掉")

        vm.select(.highlight)
        vm.setBoardColor("#336699")
        vm.fillIsRamp = true
        try check(vm.fillStops.count == 2 && vm.fillStops[0].hex == "#336699", "填充换成渐变：\(vm.fillStops)")
        vm.setFill([RampStop(hex: "#FF0000", at: 0), RampStop(hex: "#00FF00", at: 0.3), RampStop(hex: "#0000FF", at: 1)])
        try check(vm.fillStops.map(\.hex) == ["#FF0000", "#00FF00", "#0000FF"] && vm.fillStops[1].at == 0.3 && !vm.boxEffectsToAdd.contains("gradient"), "三个色标：\(vm.fillStops)")
        vm.fillIsRamp = false
        try check(vm.fillStops.count == 1 && vm.boardColor == "#FF0000", "换回纯色")

        // 加上描边、改成渐变，再移除，不能留下读不到的值
        if !vm.boxEffects.contains("outline") { vm.setBoxEffect("outline", true) }
        vm.setOutlineFirst("#112233")
        vm.outlineIsRamp = true
        try check(vm.outlineStops.count == 2 && vm.outlineStops[0].hex == "#112233" && vm.outlineCanFlow, "描边渐变")
        vm.setBoxEffect("outline", false)
        try check(vm.outline == nil && vm.outlineStops.isEmpty && vm.value(.outlineWidth) == 0 && !vm.outlineIsRamp && vm.outlineAlign == "inside", "移除描边")
        vm.setOutlineFirst("#FFFFFF")
        try check(vm.outline == nil, "没有描边时改颜色不起作用")

        vm.setBoxEffect("shadow", true)
        vm.shadowIsOwn = true
        vm.setShadowNumber("blur", 9)
        vm.setShadowNumber("x", -3)
        vm.setShadowColor("#223344")
        try check(vm.shadowNumber("blur") == 9 && vm.shadowNumber("x") == -3 && vm.shadowColor == "#223344", "自己指定的投影")
        vm.shadowIsOwn = false
        try check(!vm.shadowIsOwn, "投影改回跟随灯光")
        vm.setBoxEffect("glass", true)
        vm.set(.glassTint, 0)
        vm.setGlassColor("#88CCFF")
        try check(vm.value(.glassTint) == 30, "玻璃染色从 30% 起")
        vm.set(.glassTint, 50)
        try check(vm.glassColor == "#88CCFF", "选过的染色颜色不动")
        vm.setBoxEffect("glass", false)
        vm.setBoxEffect("glass", true)
        vm.set(.glassTint, 50)
        try check(vm.value(.glassTint) == 50 && vm.glassColor == SceneStudio.glassStain, "没选颜色时调强度，先给一个看得出来的")
        vm.setBoxEffect("lift", true)
        vm.set(.lift, 0)
        vm.setBoxEffect("outline", true)
        vm.set(.outlineWidth, 0)
        try check(vm.boxEffects.contains("lift") && vm.boxEffects.contains("outline"), "抬升和描边调到 0 仍留着")
        vm.highlightShown = false
        try check(!vm.hasBoard(.selected) && !vm.hasMaterial && vm.effectsToAdd.isEmpty, "场景里关掉选中底板")
        vm.highlightShown = true
        try check(vm.hasBoard(.selected), "再打开")
        m.save()
    }

    /// 场景、候选词和部件的效果：加上有初值，调到 0 仍留着，移除才没有
    private static func addOns(_ root: URL) throws {
        let m = try Machine(root), vm = m.studio
        vm.newScene()
        for kind in ScenePartKind.allCases where kind != .model { vm.addPart(kind) }
        vm.addModel(file: "crystal.glb", name: "crystal")
        for target in [CanvasTarget.item, .scene] + vm.structure.map(\.target).filter({ $0.part != nil }) {
            vm.select(target)
            try check(!vm.addOns.isEmpty, "\(target) 没有可加的效果")
            for id in vm.addOns.map(\.id) {
                func now() throws -> AddOn { guard let e = vm.addOns.first(where: { $0.id == id }) else { throw Failure(detail: "\(target) 的 \(id) 不见了", line: #line) }; return e }
                try vm.setAddOn(now(), false)
                try check(!vm.hasAddOn(now()) && vm.effectsToAdd.contains { $0.id == id }, "\(target) 移除 \(id)")
                try vm.setAddOn(now(), true)
                try check(now().on() && !vm.effectsToAdd.contains { $0.id == id }, "\(target) 加上 \(id)")
            }
        }
        vm.select(.scene)
        vm.glare = 0
        try check(vm.addOns.first.map(vm.hasAddOn) == true, "泛光调到 0 仍留着")
        vm.setAddOn(vm.addOns[0], false)
        try check(vm.addOns.first.map(vm.hasAddOn) == false, "移除泛光")
        // 主题里原来就有的，拖动时才记下来
        vm.glare = 30
        vm.keepAddOn(vm.addOns[0])
        vm.glare = 0
        try check(vm.hasAddOn(vm.addOns[0]), "原有的泛光调到 0 仍留着")
        vm.setAddOn(vm.addOns[0], false)
        vm.keepAddOn(vm.addOns[0])
        try check(!vm.hasAddOn(vm.addOns[0]), "没有的效果不会被留住")
        let plain = try Machine(root.appendingPathComponent("plain")), blur = try module("blur")
        plain.store.updateAppearance { $0.highlightStrokeWidth = 2 }
        plain.studio.keepPlainEffect(.highlight, "outline")
        plain.store.updateAppearance { $0.highlightStrokeWidth = 0 }
        try check(plain.studio.hasPlainEffect(.highlight, "outline"), "没有场景时原有的描边调到 0 仍留着")
        plain.studio.setPlainEffect(.highlight, "outline", false)
        try check(!plain.studio.hasPlainEffect(.highlight, "outline"), "移除描边")
        plain.studio.select(.text)
        plain.studio.addEffect(blur)
        plain.studio.setEffect(blur, "blur", .number(0))
        try check(plain.studio.effect(blur) == .own, "文字模糊调到 0 仍留着")
    }

    /// 与 Windows 的 Pace 相同的取法
    private static func pace() throws {
        func pace(_ period: Double, _ words: Int, _ speed: Double = 1) -> [Int] {
            let p = ThemePreview.pace("{\"halos\":[{\"pulse\":{\"period\":\(period)}}],\"rings\":[{\"motion\":{\"period\":1}}]}", words: words, speed: speed)
            return [p.hold, p.rounds]
        }
        try equal([40, 1], [ThemePreview.pace("{}", words: 5).hold, ThemePreview.pace("{}", words: 5).rounds])
        try equal([40, 1], pace(4, 5))
        try equal([40, 2], pace(8, 5))
        try equal([40, 2], pace(4, 5, 0.5))
        try equal([40, 1], pace(20, 5))
        try equal([20, 1], pace(2, 5))
        try equal([30, 1], pace(1.5, 5))     // 录两个来回
        try equal([40, 1], pace(4, 5, 0))
    }
}
