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
                && raw("reflect") == 0 && ($0.glow > 0) == glows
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
            d.setMaterial(s, "reflect", 0)
            d.setGlow(s, p.glow)
            if p.roughness < 1 || p.thickness > 0 { _ = Self.lightUp(&d, &ambient) } else { dropAutoLight(&d) }
        }
        if p.opacity < 1 { set(.opacity as MaterialField, p.opacity * 100) } else if before == glass { set(.opacity as MaterialField, 100) }
        noteLight(ambient)
    }

    /// 当前材质要有灯才看得出来，而场景里没有
    var needsLight: Bool {
        hasMaterial && editable && scene!.unlit
            && !reflectsEnvironment && (raw("roughness") < 1 || raw("thickness") > 0 || raw("grain") > 0 || raw("metal") > 0)
    }

    /// 反光映的是光环或模型自带的灯，和周围的环境。两样都没有时提示
    var needsPartLight: Bool {
        hasMaterial && editable && raw("reflect") > 0 && !reflectsEnvironment && scene?.hasPartLight != true
    }

    enum MaterialField: CaseIterable {
        case smooth, thickness, grain, metal, reflect, glow, opacity, elevation, lift
        case outlineWidth, outlineOpacity, outlineBloom, outlineAngle, outlineSpeed, gradientAngle, dotSpacing, dotRadius, lineWidth, dotStrength
        case glassThickness, glassBend, glassDispersion, glassShine, glassSoft, glassTint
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
        case .reflect: return (raw("reflect") * 100).rounded()
        case .glow: return (d.glow(s) * 100).rounded()
        case .opacity: return (raw("opacity") * 100).rounded()
        case .elevation: return d.slotNumber(s, "elevation")
        case .lift: return canLift ? d.slotNumber(s, "lift") : 0
        case .outlineWidth: return outline == nil ? 0 : d.outlineNumber(s, "width", 1)
        case .outlineOpacity: return outline == nil ? 100 : (d.outlineNumber(s, "opacity", 1) * 100).rounded()
        case .outlineBloom: return outline == nil ? 0 : (d.outlineNumber(s, "bloom", 0) * 100).rounded()
        case .outlineSpeed: return outline == nil ? 0 : d.outlineNumber(s, "speed", 0)
        case .outlineAngle: return outline == nil ? 0 : d.outlineNumber(s, "angle", 0).rounded()
        case .gradientAngle: return (gradient?.angle ?? 0).rounded()
        case .dotSpacing: return d.dotsNumber(s, "spacing")
        case .dotRadius: return d.dotsNumber(s, "radius")
        case .lineWidth: return d.dotsNumber(s, "radius") * 2
        case .dotStrength: return (d.dotsNumber(s, "strength") * 100).rounded()
        case .glassThickness: return d.glassNumber(s, "thickness")
        case .glassBend: return (d.glassNumber(s, "bend") * 100).rounded()
        case .glassDispersion: return (d.glassNumber(s, "dispersion") * 100).rounded()
        case .glassShine: return (d.glassNumber(s, "shine") * 100).rounded()
        case .glassSoft: return (d.glassNumber(s, "soft") * 100).rounded()
        case .glassTint: return (d.glassNumber(s, "tint") * 100).rounded()
        }
    }

    func set(_ f: MaterialField, _ v: Double) {
        guard v.isFinite, v != value(f), hasMaterial, editable else { return }
        let s = slot, ratio = (v * 100).rounded() / 10000
        // 没有灯时看不出质感的变化，界面上会提示（needsLight），不自动补
        func surface(_ key: String, _ x: Double) { edit { $0.setMaterial(s, key, x) } }
        func glass(_ key: String, _ x: Double) { if boxEffects.contains("glass") { edit { $0.setGlass(s, key, x) } } }
        switch f {
        case .smooth: surface("roughness", ((100 - v) * 100).rounded() / 10000)
        case .thickness: surface("thickness", v)
        case .grain: surface("grain", ratio)
        case .metal: edit { $0.setMaterial(s, "metal", ratio) }
        case .reflect: edit { $0.setMaterial(s, "reflect", ratio, keep: true) }
        case .glow: edit { $0.setGlow(s, ratio, keep: true) }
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
        case .outlineBloom: edit { $0.setOutline(s, "bloom", ratio.clamped(to: 0...8)) }
        case .outlineSpeed: setSpeed(.outline(s), v)
        case .outlineAngle: edit { $0.setOutline(s, "angle", v) }
        case .gradientAngle: edit { $0.setGradientAngle(s, v) }
        case .dotSpacing: edit { $0.setDots(s, "spacing", v) }
        case .dotRadius: edit { $0.setDots(s, "radius", v) }
        case .lineWidth: edit { $0.setDots(s, "radius", v / 2) }
        case .dotStrength: edit { $0.setDots(s, "strength", ratio) }
        case .glassThickness: glass("thickness", v)
        case .glassBend: glass("bend", ratio)
        case .glassDispersion: glass("dispersion", ratio)
        case .glassShine: glass("shine", ratio)
        case .glassSoft: glass("soft", ratio)
        case .glassTint: setGlassTint(ratio)
        }
    }

    /// 候选卡片和输入码底板自己的颜色。整块底板和选中框的颜色在配色里；没有整块底板时，卡片用底板的颜色
    var hasOwnColor: Bool {
        guard hasMaterial, let scene else { return false }
        switch slot {
        case .item: return scene.hasSlot(.panel)
        case .header: return scene.hasSlot(.panel) || !recolored
        case .base, .pager: return true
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

    /// 选中的部位受不受光
    var materialLit: Bool {
        get { !hasMaterial || scene!.isLit(slot) }
        set { if hasMaterial, editable, newValue != materialLit { let s = slot; edit { $0.setLit(s, newValue) } } }
    }
    var partLit: Bool {
        get { part.map { scene?.isLit($0) ?? true } ?? true }
        set { if let p = part, p.kind == .model, newValue != partLit { editParts(p, shared: false) { $0.setLit($1, newValue) } } }
    }

    /// 网挡在文字和光的前面
    /// 纹理的颜色。没设时，前面的网是黑的，后面的纹理提亮底色
    var textureColor: String { hasMaterial ? scene!.textureColor(slot) ?? (textureInFront ? "#000000" : "#FFFFFF") : "#FFFFFF" }
    func setTextureColor(_ hex: String) {
        guard hasMaterial, editable, let c = SceneHex.opaque(hex), c != textureColor else { return }
        let s = slot
        edit { $0.setTextureColor(s, c) }
    }

    var textureInFront: Bool {
        get { hasMaterial && scene!.textureInFront(slot) }
        set { if hasMaterial, editable, newValue != textureInFront { let s = slot; edit { $0.setTextureInFront(s, newValue) } } }
    }

    var texture: String {
        get { hasMaterial ? scene!.texture(slot) : "none" }
        set { if hasMaterial, editable, newValue != texture { let s = slot; edit { $0.setTexture(s, newValue) } } }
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

    // MARK: 场景最小间距

    enum LayoutField: String, CaseIterable {
        case itemHeight = "item_height"
        case itemGap = "item_gap"
        case itemPadding = "item_padding"
        case rowGap = "row_gap"
        case columnGap = "column_gap"
        case pagerShift = "pager_shift"
        case compact
    }

    func value(_ f: LayoutField) -> Double { scene?.layoutNumber(f.rawValue) ?? 0 }

    func set(_ f: LayoutField, _ v: Double) {
        guard v.isFinite, v != value(f), editable else { return }
        edit { $0.setLayout(f.rawValue, v) }
    }

    var layoutSummary: String {
        LayoutField.allCases.contains { value($0) > 0 } ? String(localized: "已设置") : String(localized: "无")
    }

    // MARK: 部件自带的灯（模型和光环）

    var partLightEnabled: Bool {
        get { part.map { scene?.hasPartLight($0) == true } ?? false }
        set {
            guard let p = part, p.kind == .model || p.kind == .ring, newValue != partLightEnabled else { return }
            edit { $0.setPartLight(p, newValue) }
        }
    }

    var partLightColor: String { part.flatMap { scene?.partLightColor($0) } ?? "#FFFFFF" }

    func setPartLightColor(_ hex: String) {
        guard let p = part, partLightEnabled, let c = SceneHex.opaque(hex), c != partLightColor else { return }
        edit { $0.setPartLightColor(p, c) }
    }

    var partLightPulseEnabled: Bool {
        get { part.map { scene?.hasPartLightPulse($0) == true } ?? false }
        set {
            guard let p = part, partLightEnabled, newValue != partLightPulseEnabled else { return }
            edit { $0.setPartLightPulse(p, newValue) }
        }
    }

    var partLightSummary: String {
        partLightEnabled ? String(localized: "已开启") : String(localized: "无")
    }

    // MARK: 换选动效

    var selectStyle: String {
        get { scene?.selectStyle ?? "jump" }
        set {
            guard editable, newValue != selectStyle else { return }
            edit { $0.selectStyle = newValue }
        }
    }

    var selectFeel: String {
        get { scene?.selectFeel ?? "smooth" }
        set {
            guard editable, newValue != selectFeel else { return }
            edit { $0.selectFeel = newValue }
        }
    }

    enum SelectField: CaseIterable {
        case duration, rise, fade, pulseDuration, pulseBloom, pulseGlow, pulseScale
    }

    func value(_ f: SelectField) -> Double {
        guard let d = scene else { return 0 }
        switch f {
        case .duration: return (d.selectNumber("duration", 0.18) * 100).rounded() / 100
        case .rise: return (d.selectNumber("rise", 0.05) * 100).rounded() / 100
        case .fade: return (d.selectNumber("fade", 0.35) * 100).rounded() / 100
        case .pulseDuration: return (d.selectPulseNumber("duration", 0.25) * 100).rounded() / 100
        case .pulseBloom: return (d.selectPulseNumber("outline_bloom", 0) * 100).rounded()
        case .pulseGlow: return (d.selectPulseNumber("glow", 0) * 100).rounded()
        case .pulseScale: return (d.selectPulseNumber("scale", 0) * 100).rounded()
        }
    }

    func set(_ f: SelectField, _ v: Double) {
        guard v.isFinite, v != value(f), editable else { return }
        let ratio = (v * 100).rounded() / 10000
        switch f {
        case .duration: edit { $0.setSelectNumber("duration", v.clamped(to: 0.01...2)) }
        case .rise: edit { $0.setSelectNumber("rise", v.clamped(to: 0.01...2)) }
        case .fade: edit { $0.setSelectNumber("fade", v.clamped(to: 0.01...2)) }
        case .pulseDuration: edit { $0.setSelectPulse("duration", v.clamped(to: 0.01...2)) }
        case .pulseBloom: edit { $0.setSelectPulse("outline_bloom", ratio.clamped(to: 0...8)) }
        case .pulseGlow: edit { $0.setSelectPulse("glow", ratio.clamped(to: 0...8)) }
        case .pulseScale: edit { $0.setSelectPulse("scale", ratio.clamped(to: 0...0.25)) }
        }
    }

    var selectPulseEnabled: Bool {
        get { value(.pulseBloom) > 0 || value(.pulseGlow) > 0 || value(.pulseScale) > 0 }
        set {
            guard editable, newValue != selectPulseEnabled else { return }
            if newValue {
                edit { $0.setSelectPulse("outline_bloom", 1.2) }
            } else {
                edit {
                    $0.setSelectPulse("outline_bloom", 0)
                    $0.setSelectPulse("glow", 0)
                    $0.setSelectPulse("scale", 0)
                }
            }
        }
    }

    // MARK: 微颤

    enum TremorField: String, CaseIterable { case amount, flicker, rate }

    func value(_ f: TremorField) -> Double {
        let v = scene?.tremorNumber(f.rawValue) ?? 0
        return f == .flicker ? (v * 100).rounded() : (v * 100).rounded() / 100
    }

    func set(_ f: TremorField, _ v: Double) {
        guard v.isFinite, v != value(f), editable else { return }
        edit { $0.setTremor(f.rawValue, f == .flicker ? v / 100 : v) }
    }

    var tremorEnabled: Bool {
        get { value(.amount as TremorField) > 0 || value(.flicker as TremorField) > 0 }
        set {
            guard editable, newValue != tremorEnabled else { return }
            edit {
                $0.setTremor("amount", newValue ? 0.5 : 0)
                $0.setTremor("flicker", newValue ? 0.2 : 0)
            }
        }
    }

    // MARK: 药液

    /// 像素装置由药液表示选中，换选设置只有药液这一组
    var pours: Bool { scene?.pourNumber("rise") != nil }

    enum PourField: String, CaseIterable { case fill = "rise", flow, drain, linger, stir, calm }

    func value(_ f: PourField) -> Double {
        let v = scene?.pourNumber(f.rawValue) ?? 0
        return f == .stir ? (v * 100).rounded() : (v * 100).rounded() / 100
    }

    func set(_ f: PourField, _ v: Double) {
        guard v.isFinite, v != value(f), editable else { return }
        edit { $0.setPour(f.rawValue, f == .stir ? v / 100 : v) }
    }
}
