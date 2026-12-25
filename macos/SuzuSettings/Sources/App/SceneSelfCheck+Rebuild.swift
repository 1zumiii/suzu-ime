import AppKit

extension SceneSelfCheck {
    private typealias Material = SceneStudio.MaterialField

    /// 现成主题能用的东西，绘境里都要能调：从空白场景起，把每个控件拨成和主题一样的读数
    static func rebuild(_ theme: (id: String, text: String), _ root: URL) throws {
        let id = theme.id
        let source = try Machine(root, scene: theme), target = try Machine(root), a = source.studio, b = target.studio
        for key in [\AppearanceSettings.panelBackgroundHex, \.highlightBackgroundHex, \.textColorHex, \.highlightTextColorHex,
                    \.labelColorHex, \.commentColorHex] as [SceneStudio.ColorKey] { b.setColor(key, SceneHex.opaque(a.color(key))!) }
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
        for s in [SceneSlot.panel, .item, .header] { b.setBoard(s, a.hasBoard(s)) }
        try same(a.panelSlotsHere, b.panelSlotsHere, "背景")
        for s in a.panelSlotsHere + [.selected] {
            for vm in [a, b] {
                vm.select(s == .selected ? .highlight : .panel)
                if s != .selected { vm.slot = s }
            }
            if b.hasOwnColor { b.setMaterialColor(a.materialColor) }
            func copy() { for f in Material.allCases { b.set(f, a.value(f)) } }
            copy()
            b.chamfer = a.chamfer
            b.hasDots = a.hasDots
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
            try same([a.chamfer, a.hasDots, a.gradientEnabled], [b.chamfer, b.hasDots, b.gradientEnabled], "\(s) 开关")
            try same([a.gradient?.color, a.outline?.from, a.outline?.to] + a.outlineMiddle, [b.gradient?.color, b.outline?.from, b.outline?.to] + b.outlineMiddle, "\(s) 颜色")
        }

        b.setAmbientColor(a.ambientColor)
        b.ambientIntensity = a.ambientIntensity
        b.glare = a.glare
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
        }
    }
}
