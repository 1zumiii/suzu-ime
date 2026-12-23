import Foundation

/// 绘境里选中部位的材质、渐变、点阵和描边
extension SceneStudio {
    private func raw(_ key: String) -> Double { hasMaterial ? scene!.materialNumber(slot, key) : 0 }

    /// 当前是哪一套材质，对不上任何一套时为 nil（自定义）
    var materialIndex: Int? {
        guard hasMaterial else { return 0 }
        let glows = scene!.glow(slot) > 0
        return Self.materials.firstIndex {
            $0.roughness == raw("roughness") && $0.thickness == raw("thickness") && $0.grain == raw("grain") && $0.metal == raw("metal")
                && ($0.glow > 0) == glows
        }
    }

    func setMaterial(_ index: Int) {
        guard Self.materials.indices.contains(index), index != materialIndex, materialShown, materialEditable else { return }
        let p = Self.materials[index], s = slot
        // 从玻璃换走时恢复不透明；自己调过的不动
        let before = hasMaterial ? value(.opacity as MaterialField) : 100
        let glass = Self.materials.map(\.opacity).min()! * 100
        var ambient: Double?
        edit { d in
            d.setMaterial(s, "roughness", p.roughness)
            d.setMaterial(s, "thickness", p.thickness)
            d.setMaterial(s, "grain", p.grain)
            d.setMaterial(s, "metal", p.metal)
            d.setGlow(s, p.glow)
            if p.roughness < 1 || p.thickness > 0 { _ = Self.lightUp(&d, &ambient) } else { dropAutoLight(&d) }
        }
        if p.opacity < 1 { set(.opacity as MaterialField, p.opacity * 100) } else if before == glass { set(.opacity as MaterialField, 100) }
        noteLight(ambient)
    }

    /// 当前材质要有灯才看得出来，而场景里没有
    var needsLight: Bool {
        hasMaterial && editable && scene!.unlit && (raw("roughness") < 1 || raw("thickness") > 0 || raw("grain") > 0 || raw("metal") > 0)
    }

    enum MaterialField: CaseIterable {
        case smooth, thickness, grain, metal, glow, opacity, elevation, lift
        case outlineWidth, outlineOpacity, outlineAngle, outlineSpeed, gradientAngle, dotSpacing, dotRadius, dotStrength
    }

    func value(_ f: MaterialField) -> Double {
        if f == .opacity, let key = recoloredKey { return (SceneHex.alpha(color(key)) * 100).rounded() }
        guard hasMaterial, let d = scene else { return f == .opacity || f == .outlineOpacity ? 100 : 0 }
        let s = slot
        switch f {
        case .smooth: return ((1 - raw("roughness")) * 100).rounded()
        case .thickness: return raw("thickness")
        case .grain: return (raw("grain") * 100).rounded()
        case .metal: return (raw("metal") * 100).rounded()
        case .glow: return (d.glow(s) * 100).rounded()
        case .opacity: return (raw("opacity") * 100).rounded()
        case .elevation: return d.slotNumber(s, "elevation")
        case .lift: return canLift ? d.slotNumber(s, "lift") : 0
        case .outlineWidth: return outline == nil ? 0 : d.outlineNumber(s, "width", 1)
        case .outlineOpacity: return outline == nil ? 100 : (d.outlineNumber(s, "opacity", 1) * 100).rounded()
        case .outlineSpeed: return outline == nil ? 0 : d.outlineNumber(s, "speed", 0)
        case .outlineAngle: return outline == nil ? 0 : d.outlineNumber(s, "angle", 0).rounded()
        case .gradientAngle: return (gradient?.angle ?? 0).rounded()
        case .dotSpacing: return d.dotsNumber(s, "spacing")
        case .dotRadius: return d.dotsNumber(s, "radius")
        case .dotStrength: return (d.dotsNumber(s, "strength") * 100).rounded()
        }
    }

    func set(_ f: MaterialField, _ v: Double) {
        guard v.isFinite, v != value(f), hasMaterial, editable else { return }
        let s = slot, ratio = (v * 100).rounded() / 10000
        // 没有灯时看不出质感的变化，界面上会提示（needsLight），不自动补
        func surface(_ key: String, _ x: Double) { edit { $0.setMaterial(s, key, x) } }
        switch f {
        case .smooth: surface("roughness", ((100 - v) * 100).rounded() / 10000)
        case .thickness: surface("thickness", v)
        case .grain: surface("grain", ratio)
        case .metal: edit { $0.setMaterial(s, "metal", ratio) }
        case .glow: edit { $0.setGlow(s, ratio) }
        case .opacity:
            if let key = recoloredKey {
                let hex = SceneHex.opaque(color(key)) ?? "#FFFFFF"
                setColor(key, v >= 100 ? hex : hex + String(format: "%02X", Int((v * 2.55).rounded())))
            } else {
                edit { $0.setMaterial(s, "opacity", ratio) }
            }
        case .elevation: edit { $0.setSlot(s, "elevation", v) }
        case .lift: if canLift { edit { $0.setSlot(s, "lift", v) } }
        case .outlineWidth: edit { $0.setOutlineWidth(s, v) }
        case .outlineOpacity: edit { $0.setOutline(s, "opacity", ratio) }
        case .outlineSpeed: setSpeed(.outline(s), v)
        case .outlineAngle: edit { $0.setOutline(s, "angle", v) }
        case .gradientAngle: edit { $0.setGradientAngle(s, v) }
        case .dotSpacing: edit { $0.setDots(s, "spacing", v) }
        case .dotRadius: edit { $0.setDots(s, "radius", v) }
        case .dotStrength: edit { $0.setDots(s, "strength", ratio) }
        }
    }

    /// 候选卡片和输入码底板自己的颜色。整块底板和选中框的颜色在配色里；没有整块底板时，卡片用底板的颜色
    var hasOwnColor: Bool {
        guard hasMaterial, let scene else { return false }
        switch slot {
        case .item: return scene.hasSlot(.panel)
        case .header: return scene.hasSlot(.panel) || !recolored
        case .panel, .selected: return false
        }
    }
    var materialColor: String { hasMaterial ? scene!.mainColor(slot) : "#FFFFFF" }
    func setMaterialColor(_ hex: String) {
        guard hasOwnColor, editable, let c = SceneHex.opaque(hex), c != materialColor else { return }
        let s = slot
        edit { $0.setMainColor(s, c) }
    }

    /// 发光的颜色。颜色跟随用户配色或已改过配色时，光就是背景颜色，不单独列出
    var glowColor: String? {
        hasMaterial && !hasOwnColor && ownsColors && recoloredKey == nil ? scene?.glowColor(slot).flatMap(SceneHex.opaque) : nil
    }
    func setGlowColor(_ hex: String) {
        guard editable, let now = glowColor, let c = SceneHex.opaque(hex), c != now else { return }
        let s = slot
        edit { $0.setGlowColor(s, c) }
    }

    /// 改过场景配色的部位，引擎不画渐变
    var canGradient: Bool { hasMaterial && recoloredKey == nil }
    var gradient: (color: String, angle: Double)? { canGradient ? scene?.gradient(slot) : nil }
    var gradientEnabled: Bool {
        get { gradient != nil }
        set {
            guard canGradient, editable, newValue != gradientEnabled else { return }
            let s = slot
            let from = followsUserColors && !hasOwnColor
                ? SceneHex.opaque(color(s == .selected ? \.highlightBackgroundHex : \.panelBackgroundHex)) ?? "#FFFFFF" : materialColor
            edit { $0.setGradient(s, on: newValue, from: from) }
        }
    }
    func setGradientColor(_ hex: String) {
        guard editable, let now = gradient, let c = SceneHex.opaque(hex), c != now.color else { return }
        let s = slot
        edit { $0.setGradientColor(s, c) }
    }

    var hasDots: Bool {
        get { hasMaterial && scene!.hasDots(slot) }
        set { if hasMaterial, editable, newValue != hasDots { let s = slot; edit { $0.setDots(s, on: newValue) } } }
    }

    /// 这个部位的颜色由外观里的自定义配色盖住了场景的，不透明度也在那个颜色里
    private var recoloredKey: ColorKey? {
        guard recolored, onSurface, let scene else { return nil }
        if slot == .selected { return \.highlightBackgroundHex }
        return slot == .panel || !scene.hasSlot(.panel) ? \.panelBackgroundHex : nil
    }

    var chamfer: Bool {
        get { hasMaterial && scene!.isChamfer(slot) }
        set { if hasMaterial, editable, newValue != chamfer { let s = slot; edit { $0.setChamfer(s, newValue) } } }
    }
    var canLift: Bool { hasMaterial && slot == .selected }
    var outline: (from: String, to: String)? { hasMaterial ? scene!.outlineColors(slot) : nil }

    func setOutlineColor(end: Bool, _ hex: String) {
        guard let c = SceneHex.opaque(hex), let now = outline, editable, c != SceneHex.opaque(end ? now.to : now.from) else { return }
        let s = slot
        edit { $0.setOutlineColor(s, end: end, c) }
    }

    /// 有不同的颜色时，才能绕着边缘流动、才有方向
    var outlineCanFlow: Bool { outline != nil && (scene!.outlineIsGradient(slot) || value(.outlineSpeed) != 0) }

    /// 描边两端之间的颜色，最多加到两个
    var outlineMiddle: [String] { outline == nil ? [] : scene!.outlineMiddle(slot).map { SceneHex.opaque($0) ?? "#FFFFFF" } }
    var canAddOutlineMiddle: Bool { outline != nil && outlineMiddle.count < 2 }
    func addOutlineMiddle() { if canAddOutlineMiddle { setOutlineMiddle(outlineMiddle + ["#FFFFFF"]) } }
    func removeOutlineMiddle() { if !outlineMiddle.isEmpty { setOutlineMiddle(Array(outlineMiddle.dropLast())) } }
    func setOutlineMiddle(at index: Int, _ hex: String) {
        var next = outlineMiddle
        guard next.indices.contains(index), let c = SceneHex.opaque(hex), c != next[index] else { return }
        next[index] = c
        setOutlineMiddle(next)
    }
    private func setOutlineMiddle(_ colors: [String]) {
        guard editable else { return }
        let s = slot
        edit { $0.setOutlineMiddle(s, colors) }
    }
}
