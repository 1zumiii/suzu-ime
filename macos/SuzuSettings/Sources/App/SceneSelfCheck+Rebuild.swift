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
            b.behind = a.behind
            b.fixedSize = a.fixedSize
            b.trail = a.trail
            b.pulseEnabled = a.pulseEnabled
            b.motionEnabled = a.motionEnabled
            for f in SceneStudio.PartField.allCases { b.set(f, a.value(f)) }
            for f in SceneStudio.PartField.allCases { try same(a.value(f), b.value(f), "\(a.partName) \(f)") }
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
        try same(a.panelSlotsHere, b.panelSlotsHere, "底板")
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
        try same([a.ambientColor, a.markerColor], [b.ambientColor, b.markerColor], "环境光和标识颜色")
        try same([a.ambientIntensity, a.glare], [b.ambientIntensity, b.glare], "环境光和泛光")
        do {
            _ = try SceneTheme.load(b.scene!.data) { name in
                SceneFiles.find(name, in: SceneFiles.directories(target.dir)).flatMap { SceneFiles.read($0, limit: SceneFiles.maxModelBytes) }
            }
        } catch let e as SceneTheme.LoadError {
            throw Failure(detail: "\(id) 重搭后引擎不认：\(e.reason)", line: #line)
        }
    }
}
