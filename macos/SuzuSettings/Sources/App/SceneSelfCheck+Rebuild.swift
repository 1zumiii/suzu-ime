import AppKit

extension SceneSelfCheck {
    private typealias Material = SceneStudio.MaterialField

    /// 现成主题能用的东西，绘境里都要能调：从空白场景起，把每个控件拨成和主题一样的读数
    static func rebuild(_ theme: (id: String, text: String), _ root: URL) throws {
        let id = theme.id
        let source = try Machine(root, scene: theme), target = try Machine(root), a = source.studio, b = target.studio
        for key in [\AppearanceSettings.panelBackgroundHex, \.highlightBackgroundHex, \.textColorHex, \.highlightTextColorHex,
                    \.labelColorHex, \.commentColorHex, \.pagerColorHex] as [SceneStudio.ColorKey] { b.setColor(key, SceneHex.opaque(a.color(key))!) }
        b.newScene()
        let origin = a.scene!, size = CGSize(width: 424, height: 68)
        func same<T: Equatable>(_ x: T, _ y: T, _ what: String) throws { try check(x == y, "\(id) \(what)：要 \(x)，得到 \(y)") }

        // 灯先放，免得改材质时自动补一盏。种类的顺序就是灯在最前
        for p in origin.parts {
            a.select(.part(p))
            if p.kind == .model { b.addModel(file: origin.string(p, "file"), name: a.partName) } else { b.addPart(p.kind) }
            b.linked = false
            b.followsSelected = a.followsSelected
            b.fixedSize = a.fixedSize
            b.trail = a.trail
            b.pulseEnabled = a.pulseEnabled
            b.motionEnabled = a.motionEnabled
            b.partLightEnabled = a.partLightEnabled
            if a.partLightEnabled {
                b.setPartLightColor(a.partLightColor)
                b.partLightPulseEnabled = a.partLightPulseEnabled
            }
            for f in SceneStudio.PartField.allCases { b.set(f, a.value(f)) }
            for f in SceneStudio.PartField.allCases { try same(a.value(f), b.value(f), "\(a.partName) \(f)") }
            try same([a.partLightEnabled, a.partLightPulseEnabled], [b.partLightEnabled, b.partLightPulseEnabled], "\(a.partName) 自带灯开关")
            if a.partLightEnabled { try same(a.partLightColor, b.partLightColor, "\(a.partName) 自带灯颜色") }
            b.setPartColor(a.partColor(p))
            b.partName = a.partName
            func at(_ key: String, _ i: Int, _ fallback: Double) -> Double { origin.number(p, key, fallback, index: i) }
            b.movePart(b.part!, to: CGPoint(x: at("position", 0, 0.5) * size.width + at("offset", 0, 0),
                                            y: at("position", 1, 0.5) * size.height + at("offset", 1, 0)), in: size)
        }

        a.select(.panel)
        b.select(.panel)
        b.layoutTemplate = a.layoutTemplate
        for s in [SceneSlot.panel, .item, .header, .base, .pager] { b.setBoard(s, a.hasBoard(s)) }
        try same(a.panelSlotsHere, b.panelSlotsHere, "背景")
        b.setColor(\.panelBackgroundHex, SceneHex.opaque(a.color(\.panelBackgroundHex))!)   // 开关背景会改它
        for i in 0..<4 { b.setSide(i, a.side(i)) }
        b.frameAlign = a.frameAlign
        b.frameFills = a.frameFills
        if a.scene?.frameCorner != nil { b.frameCorner = a.frameCorner }
        b.frameHoldsPager = a.frameHoldsPager
        try same([a.frameHoldsPager], [b.frameHoldsPager], "边框包住箭头")
        try same(a.frameAlign, b.frameAlign, "边框描边方式")
        try same([a.frameFills], [b.frameFills], "边框填缝")
        for s in a.panelSlotsHere + [.selected] {
            for vm in [a, b] {
                if s == .selected { vm.select(.highlight) } else { vm.slot = s }
            }
            if b.hasOwnColor { b.setMaterialColor(a.materialColor) }
            func copy() { for f in Material.allCases { b.set(f, a.value(f)) } }
            for e in ["glow", "gradient", "texture", "reflect", "outline", "shadow", "glass", "lift"] { b.setBoxEffect(e, a.boxEffects.contains(e)) }
            copy()
            b.chamfer = a.chamfer
            b.outlineAlign = a.outlineAlign
            try same(a.outlineAlign, b.outlineAlign, "\(s) 描边方式")
            b.texture = a.texture
            if let hex = a.scene?.textureColor(a.slot) { b.setTextureColor(hex) }
            if a.texture != "none", a.texture != "dot" { b.textureInFront = a.textureInFront }
            b.gradientEnabled = a.gradientEnabled
            if let end = a.gradient?.color { b.setGradientColor(end) }
            if let line = a.outline {
                b.setOutlineColor(end: false, line.from)
                b.setOutlineColor(end: true, line.to)
                while !b.outlineMiddle.isEmpty { b.removeOutlineMiddle() }
                for (i, hex) in a.outlineMiddle.enumerated() { b.addOutlineMiddle(); b.setOutlineMiddle(at: i, hex) }
            }
            copy()   // 渐变和点阵打开以后，方向、点距等才有地方写
            for f in Material.allCases { try same(a.value(f), b.value(f), "\(s) \(f)") }
            try same(a.boxEffects, b.boxEffects, "\(s) 效果")
            try same([a.chamfer, a.gradientEnabled], [b.chamfer, b.gradientEnabled], "\(s) 开关")
            try same(a.texture, b.texture, "\(s) 纹理")
            try same([a.gradient?.color, a.outline?.from, a.outline?.to] + a.outlineMiddle, [b.gradient?.color, b.outline?.from, b.outline?.to] + b.outlineMiddle, "\(s) 颜色")
        }

        // 换选动效
        a.select(.item)
        b.select(.item)
        b.selectStyle = a.selectStyle
        b.selectFeel = a.selectFeel
        b.selectPulseEnabled = a.selectPulseEnabled
        b.tremorEnabled = a.tremorEnabled
        for f in SceneStudio.SelectField.allCases where a.value(f) != b.value(f) { b.set(f, a.value(f)) }
        for f in SceneStudio.TremorField.allCases where a.tremorEnabled { b.set(f, a.value(f)) }
        try same([a.selectStyle, a.selectFeel], [b.selectStyle, b.selectFeel], "换选方式")
        try same(SceneStudio.SelectField.allCases.map(a.value), SceneStudio.SelectField.allCases.map(b.value), "换选参数")
        if a.tremorEnabled { try same(SceneStudio.TremorField.allCases.map(a.value), SceneStudio.TremorField.allCases.map(b.value), "震颤") }

        b.setAmbientColor(a.ambientColor)
        b.ambientIntensity = a.ambientIntensity
        b.glare = a.glare
        for f in SceneStudio.EnvironmentField.allCases { b.set(f, a.value(f)) }
        for f in SceneStudio.EnvironmentField.allCases { try same(a.value(f), b.value(f), "环境 \(f)") }
        b.setMarkerColor(a.markerColor)
        for f in SceneStudio.LayoutField.allCases { b.set(f, a.value(f)) }
        for f in SceneStudio.LayoutField.allCases { try same(a.value(f), b.value(f), "最小间距 \(f)") }
        try same([a.ambientColor, a.markerColor], [b.ambientColor, b.markerColor], "环境光和标识颜色")
        try same([a.ambientIntensity, a.glare], [b.ambientIntensity, b.glare], "环境光与泛光")
        do {
            _ = try SceneTheme.load(b.scene!.data) { name in
                SceneFiles.find(name, in: SceneFiles.directories(target.dir)).flatMap { SceneFiles.read($0, limit: SceneFiles.maxModelBytes) }
            }
        } catch let e as SceneTheme.LoadError {
            throw Failure(detail: "\(id) 重搭后引擎不认：\(e.reason)", line: #line)
        }
        if id == "celestial_orrery" {
            try same(b.scene!.minAppVersion, "3.3.0", "天界仪轨最低版本")
            b.set(.itemHeight, 37.5)
            b.set(.itemPadding, 10.5)
            try same([b.value(.itemHeight), b.value(.itemPadding)], [37.5, 10.5], "最小间距读写")
            try same(b.layoutSummary, "已设置", "最小间距摘要")
            b.set(.itemHeight, 0)
            b.set(.itemPadding, 0)
            try same(b.layoutSummary, "无", "清空最小间距")
            // 反光映的是部件自带的灯，不是主灯
            let plain = try Machine(root), vm = plain.studio
            vm.newScene()
            vm.select(.panel)
            vm.set(.reflect as Material, 50)
            try check(!vm.needsLight && vm.needsPartLight, "仅有反光时不提示加主灯，提示开自带灯")
            vm.addPart(.ring)
            vm.partLightEnabled = true
            vm.select(.panel)
            try check(!vm.needsPartLight, "光环开自带灯后反光提示消失")
            try surroundings(root)
            // 换选动效：从空白调出“滑过去 + 边缘亮一下”和“原地亮起 + 残辉”
            let tr = try Machine(root), tv = tr.studio
            tv.newScene()
            tv.select(.highlight)
            tv.selectStyle = "slide"
            tv.selectFeel = "bounce"
            tv.set(.duration, 0.18)
            tv.selectPulseEnabled = true
            tv.set(.pulseBloom, 120)
            tv.set(.pulseScale, 4)
            try same(tv.scene!.minAppVersion, "3.3.0", "换选动效最低版本")
            try same(tv.selectStyle, "slide", "换选方式滑过去")
            try same([tv.value(.duration), tv.value(.pulseBloom), tv.value(.pulseScale)], [0.18, 120, 4], "滑动与亮一下读数")
            _ = try SceneTheme.load(tv.scene!.data) { _ in nil }
            tv.selectStyle = "glow"
            tv.set(.rise, 0.05)
            tv.set(.fade, 0.35)
            tv.selectPulseEnabled = false
            try same([tv.value(.rise), tv.value(.fade)], [0.05, 0.35], "原地亮起读数")
            _ = try SceneTheme.load(tv.scene!.data) { _ in nil }
            try check(!tv.pours, "普通场景不出现药液设置")
            tv.selectStyle = "jump"
            _ = try SceneTheme.load(tv.scene!.data) { _ in nil }
            // 受光和边框
            tv.materialLit = false
            try check(!tv.materialLit && tv.scene!.text.contains("lit"), "选中项关掉光照响应")
            tv.materialLit = true
            tv.select(.panel)
            tv.setBoard(.base, true)
            tv.slot = .base
            try check(tv.selected == .base && tv.border == .solid && tv.frameBars(in: CGSize(width: 300, height: 40)).count == 4, "边框可以单独选中")
            try check(tv.frameAlign == "outside" && tv.frameBars(in: CGSize(width: 300, height: 40))[0] == CGRect(x: -4, y: -4, width: 308, height: 4), "新加的边框长在外面")
            try check(tv.frameFills, "新加的边框填满缝隙")
            tv.frameFills = false
            try check(!tv.frameFills, "关掉填缝")
            tv.frameAlign = "inside"
            try check(tv.frameBars(in: CGSize(width: 300, height: 40))[0] == CGRect(x: 0, y: 0, width: 300, height: 4), "内部描边")
            tv.setSide(1, 0)
            tv.setSide(3, 0)
            try check(tv.frameBars(in: CGSize(width: 300, height: 40)).count == 2, "只留上下两边")
            tv.setSide(0, 9)
            try check(tv.slot == .base && tv.hasOwnColor && tv.side(0) == 9 && tv.side(2) == 4, "四边粗细")
            _ = try SceneTheme.load(tv.scene!.data) { _ in nil }
            tv.setBoard(.base, false)
            tv.select(.highlight)
            // 微颤和网
            tv.tremorEnabled = true
            tv.set(.amount as SceneStudio.TremorField, 0.75)
            tv.set(.flicker as SceneStudio.TremorField, 30)
            tv.texture = "hex"
            tv.set(.lineWidth as Material, 1.5)
            try check(tv.textureInFront, "网默认挡在文字前面")
            tv.textureInFront = false
            try check(!tv.textureInFront && !tv.scene!.text.contains("front"), "网挪到文字后面")
            try same([tv.value(.amount as SceneStudio.TremorField), tv.value(.flicker as SceneStudio.TremorField), tv.value(.rate as SceneStudio.TremorField), tv.value(.lineWidth as Material)], [0.75, 30, 8, 1.5], "微颤和网线读数")
            try check(try SceneTheme.load(tv.scene!.data) { _ in nil }.animated, "微颤要开定时器")
            tv.tremorEnabled = false
            tv.texture = "none"
            try check(!tv.scene!.text.contains("tremor") && !tv.scene!.text.contains("dots"), "关掉微颤和网")
        }
    }

    /// 从空白开出环境反射、接触阴影、玻璃覆层和旋转过渡，再逐项关掉
    private static func surroundings(_ root: URL) throws {
        func same<T: Equatable>(_ got: T, _ want: T, _ what: String) throws { try check(got == want, "\(what)：\(got) 应为 \(want)") }
        let m = try Machine(root), vm = m.studio
        vm.newScene()
        vm.set(.contact, 60)
        vm.set(.reflection, 80)
        vm.set(.windowSize, 150)
        vm.set(.softness, 20)
        vm.setEnvironmentColor(.sky, "#112233")
        try same(SceneStudio.EnvironmentField.allCases.map(vm.value), [80, 0, 150, 20, 60], "环境读写")
        try check(vm.environmentRecolored && vm.environmentColor(.sky) == "#112233", "天光颜色")
        vm.resetEnvironmentColors()
        try check(!vm.environmentRecolored && vm.environmentColor(.sky) != "#112233", "恢复自动颜色")
        try same(vm.scene!.minAppVersion, "3.4.0", "环境反射的最低版本")
        vm.set(.reflection, 0)
        vm.set(.contact, 0)
        try check(vm.scene!.minAppVersion != "3.4.0", "关掉后旧版也能打开")
        vm.select(.highlight)
        vm.setBoxEffect("glass", true)
        vm.set(.glassBend as Material, 0)
        vm.set(.glassTint as Material, 30)
        vm.setGlassColor("#AABBCC")
        try same([vm.value(.glassThickness as Material), vm.value(.glassBend as Material), vm.value(.glassTint as Material)], [6, 0, 30], "玻璃读写")
        try same(vm.glassColor, "#AABBCC", "玻璃颜色")
        vm.set(.glassDispersion as Material, 40)
        try check(vm.value(.glassDispersion as Material) == 40 && vm.scene!.minAppVersion == "4.1.1", "玻璃色散")
        vm.set(.glassDispersion as Material, 0)
        try same(vm.scene!.minAppVersion, "3.4.0", "没有色散时的最低版本")
        vm.setBoxEffect("glass", false)
        try check(!vm.boxEffects.contains("glass") && vm.boxEffectsToAdd.contains("glass"), "移除玻璃")
    }
}
