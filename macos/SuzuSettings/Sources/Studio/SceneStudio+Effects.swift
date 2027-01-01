import AppKit

/// 一种能单独加上、移除的效果。keeps：调到 0 也还在，移除才消失
struct AddOn: Identifiable {
    let id: String
    var bare = false      // 没有参数，只有一行名字
    var keeps = true
    let on: () -> Bool
    let set: (Bool) -> Void
}

extension SceneStudio {
    // MARK: 候选词、场景和部件的效果

    /// 选中的候选词、场景或部件可以有的效果，加上时用一套看得出来的初值。规则与 Windows 相同
    var addOns: [AddOn] {
        if selected == .background { return backgroundAddOns }
        guard sceneActive, scene != nil else { return [] }
        func amount(_ id: String, _ f: PartField, _ start: Double) -> AddOn { AddOn(id: id, on: { self.value(f) != 0 }, set: { self.set(f, $0 ? start : 0) }) }
        func surrounding(_ id: String, _ f: EnvironmentField, _ start: Double) -> AddOn { AddOn(id: id, on: { self.value(f) > 0 }, set: { self.set(f, $0 ? start : 0) }) }
        switch selected {
        case .item:
            return pours ? [] : [AddOn(id: "emphasis", on: { self.selectPulseEnabled }, set: { self.selectPulseEnabled = $0 }),
                                 AddOn(id: "tremble", on: { self.tremorEnabled }, set: { self.tremorEnabled = $0 })]
        case .scene:
            return [AddOn(id: "bloom", on: { self.glare > 0 }, set: { self.glare = $0 ? 30 : 0 }), surrounding("contact", .contact, 50), surrounding("environment", .reflection, 100),
                    AddOn(id: "pixelate", keeps: false, on: { self.pixelated }, set: { self.pixelated = $0 }),
                    AddOn(id: "hdr", keeps: false, on: { self.usesHDR }, set: { self.usesHDR = $0 })]
        case .part:
            guard let kind = part?.kind else { return [] }
            if kind == .particles { return [amount("bloom", .bloom, 100)] }
            let solid = kind == .model || kind == .ring
            var out: [AddOn] = solid ? [amount("turn", .turn, 30)] : []
            if kind == .model { out += [AddOn(id: "refract", keeps: false, on: { self.clearPart }, set: { self.clearPart = $0 }), amount("react", .react, 90)] }
            if solid { out += [amount("soft_shadow", .shadow, 50), amount("bloom", .bloom, 100)] }
            if kind == .ring {
                out.append(amount("ring_glow", .ringGlow, 6))
                if hasArc { out.append(AddOn(id: "trail", bare: true, keeps: false, on: { self.trail }, set: { self.trail = $0 })) }
            }
            if kind == .sprite { out.append(amount("bloom", .bloom, 100)) }
            if kind == .light || kind == .halo { out.append(AddOn(id: "breathe", keeps: false, on: { self.pulseEnabled }, set: { self.pulseEnabled = $0 })) }
            if kind != .ring { out.append(AddOn(id: "sway", keeps: false, on: { self.motionEnabled }, set: { self.motionEnabled = $0 })) }
            if solid { out.append(AddOn(id: "light", keeps: false, on: { self.partLightEnabled }, set: { self.partLightEnabled = $0 })) }
            return out + partPropAddOns
        default: return []
        }
    }

    /// 使用场景时背景由场景画，图片不显示，加了也看不出来
    private var backgroundAddOns: [AddOn] {
        guard !store.appearance.backgroundImage.isEmpty, !sceneActive else { return [] }
        return [AddOn(id: "scroll", keeps: false, on: { self.store.appearance.backgroundScroll && self.store.appearance.backgroundFit == SkinFit.height.rawValue }, set: { on in
            self.store.updateAppearance {
                $0.backgroundScroll = on
                if on { $0.backgroundFit = SkinFit.height.rawValue }     // 滚动只在按高度裁切下有意义
            }
        }), AddOn(id: "tint", on: { self.store.appearance.backgroundMaskOpacity > 0 }, set: { on in self.store.updateAppearance { $0.backgroundMaskOpacity = on ? 0.3 : 0 } })]
    }
    var addOnsEditable: Bool { selected == .background ? canChange : editable }

    private func keptName(_ e: AddOn) -> String { "\(scene?.baseID ?? "")|\(selected)|\(e.id)" }
    func hasAddOn(_ e: AddOn) -> Bool { e.on() || e.keeps && keptEffects.contains(keptName(e)) }
    /// 调它的数值时留住，到 0 也还在
    func keepAddOn(_ e: AddOn) {
        if e.keeps, addOnsEditable, !keptEffects.contains(keptName(e)), e.on() { keptEffects.insert(keptName(e)) }
    }
    func setAddOn(_ e: AddOn, _ on: Bool) {
        guard addOnsEditable else { return }
        if on { if e.keeps { keptEffects.insert(keptName(e)) } } else { keptEffects.remove(keptName(e)) }
        if e.on() != on { e.set(on) }
    }

    // MARK: 选中底板

    /// 选中的候选有没有底板。有场景时记在场景里
    var highlightShown: Bool {
        get { sceneActive ? hasBoard(.selected) : store.appearance.showsHighlight }
        set {
            guard newValue != highlightShown else { return }
            if sceneActive { if editable { edit { $0.setSlot(.selected, on: newValue) } } } else { setNode("showHighlight", newValue ? nil : .flag(false)) }
        }
    }

    /// 四个角单独设的圆角，nil 为跟随
    func setCorner(_ owner: StrokeOwner, _ index: Int, _ v: Double?) {
        setNode((owner == .panel ? "corner" : "highlightCorner") + ["TopLeft", "TopRight", "BottomRight", "BottomLeft"][index], v.map(NodeValue.number))
    }

    func setNode(_ key: String, _ v: NodeValue?) {
        guard store.appearance.nodeStyles?[key] != v else { return }
        store.updateAppearance { a in
            var styles = a.nodeStyles ?? [:]
            styles[key] = v
            a.nodeStyles = styles
        }
    }

    // MARK: 边框的种类

    /// 候选框的描边看得见
    var hasLine: Bool {
        guard sceneActive else {
            let a = store.appearance
            if a.borderSegmented == true { return a.stroke(.panel).widest > 0 }
            return a.borderPerSide ? max(a.borderTop, a.borderRight, a.borderBottom, a.borderLeft) > 0 : a.borderWidth > 0
        }
        guard let scene, scene.outlineColors(.panel) != nil, scene.outlineNumber(.panel, "opacity", 1) > 0 else { return false }
        let parts = scene.stroke(.panel)
        return (parts.segmented ? parts.widest : scene.outlineNumber(.panel, "width", 1)) > 0
    }

    /// 属性栏里正在看哪一种。看着“无”时撤销或换了主题，边框又有了，就换到那一种
    var borderShown: BorderKind { border == .none ? borderInUse : border }

    /// 选“无”去掉正在用的边框；没有边框时选“线条”就画一条。实体和贴图还要在下面启用、挑图片
    func pickBorder(_ kind: BorderKind) {
        let now = borderInUse
        select(kind == .image ? .frame : .base)
        border = kind
        if kind == .none { removeBorder(now) } else if kind == .line, now == .none { addLine() }
    }

    private func removeBorder(_ now: BorderKind) {
        if sceneActive {
            if editable, hasLine || hasBoard(.base) {
                edit { d in
                    if d.hasSlot(.base) { d.setSlot(.base, on: false) }
                    if d.outlineColors(.panel) != nil { d.setOutlineWidth(.panel, 0) }     // 颜色留着，再选“线条”时还是它
                }
            }
        } else if hasLine {
            store.updateAppearance { a in
                for k in [\AppearanceSettings.borderWidth, \.borderTop, \.borderRight, \.borderBottom, \.borderLeft] { a[keyPath: k] = 0 }
                if a.borderSegmented == true {
                    for k in [\AppearanceSettings.borderCornerTopLeft, \.borderCornerTopRight, \.borderCornerBottomRight, \.borderCornerBottomLeft] { a[keyPath: k] = 0 }
                }
            }
        }
        if borderInUse == .image { store.clearFrame() }
    }

    private func addLine() {
        if !sceneActive {
            stroke(.panel).whole()
            store.updateAppearance { $0.borderPerSide = false; $0.borderWidth = 1 }
        } else if editable, hasBoard(.panel) {
            edit { d in
                d.setOutlineWidth(.panel, 1)
                if d.outlineNumber(.panel, "opacity", 1) <= 0 { d.setOutline(.panel, "opacity", 1) }
            }
        }
    }

    /// 实体边框四边一起
    var frameWidth: Double {
        get { (0..<4).map(side).max()! }
        set {
            guard editable, hasBoard(.base), newValue.isFinite, (0..<4).contains(where: { side($0) != newValue }) else { return }
            edit { d in for i in 0..<4 { d.setSide(i, newValue) } }
        }
    }

    // MARK: 填充和描边的渐变

    private var boardColorKey: ColorKey { slot == .selected ? \.highlightBackgroundHex : \.panelBackgroundHex }
    private var fillStartsWithUserColor: Bool { hasMaterial && !hasOwnColor && followsUserColors }

    /// 填充的颜色，纯色时只有一个
    var fillStops: [RampStop] {
        guard hasMaterial, let scene else { return [] }
        var own = canGradient ? scene.fillStops(slot) : []
        if own.isEmpty { own = [RampStop(hex: boardColor, at: 0)] }
        if fillStartsWithUserColor { own[0].hex = boardColor }
        return own
    }

    func setFill(_ stops: [RampStop]) {
        guard canGradient, editable, let next = RampStop.clean(stops), next != fillStops else { return }
        if fillStartsWithUserColor, next[0].hex != fillStops[0].hex { setBoardColor(next[0].hex) }
        let s = slot
        edit { $0.setFillStops(s, next) }
    }

    /// 纯色和渐变之间切换。刚换成渐变时，另一端先用压暗的颜色
    var fillIsRamp: Bool {
        get { fillStops.count > 1 }
        set {
            guard newValue != fillIsRamp, let first = fillStops.first else { return }
            setFill(newValue ? [RampStop(hex: first.hex, at: 0), RampStop(hex: Self.shaded(first.hex), at: 1)] : [first])
        }
    }

    /// 这块底板看上去的颜色
    var boardColor: String { hasOwnColor ? materialColor : SceneHex.opaque(color(boardColorKey)) ?? "#FFFFFF" }

    /// 改配色里的颜色，它自己的透明度不变。自己的场景用自己的配色时改在场景里，渐变才留得住
    func setBoardColor(_ hex: String) {
        guard let c = SceneHex.opaque(hex), c != boardColor else { return }
        if hasOwnColor { setMaterialColor(c); return }
        if isOwn, ownsColors, canGradient {
            let s = slot
            edit { $0.setMainColor(s, c) }
        } else {
            setColor(boardColorKey, SceneHex.recolor(color(boardColorKey), c))
        }
    }

    var outlineStops: [RampStop] { hasMaterial ? scene?.outlineStops(slot) ?? [] : [] }
    var outlineIsRamp: Bool {
        get { hasMaterial && scene?.outlineIsGradient(slot) == true }
        set {
            guard newValue != outlineIsRamp, let first = outlineStops.first else { return }
            setOutlineStops(newValue ? [RampStop(hex: first.hex, at: 0), RampStop(hex: SceneHex.contrast(first.hex), at: 1)] : [first])
        }
    }
    func setOutlineStops(_ stops: [RampStop]) {
        guard outline != nil, editable, let next = RampStop.clean(stops), next != outlineStops else { return }
        let s = slot
        edit { $0.setOutlineStops(s, next) }
    }
    /// 描边的颜色一直能改：渐变时改的是第一个色标
    func setOutlineFirst(_ hex: String) {
        guard let c = SceneHex.opaque(hex), var next = Optional(outlineIsRamp ? outlineStops : Array(outlineStops.prefix(1))), !next.isEmpty, next[0].hex != c else { return }
        next[0].hex = c
        setOutlineStops(next)
    }

    // MARK: 底板自己的投影

    /// 投影自己指定，不看灯光
    var shadowIsOwn: Bool {
        get { hasMaterial && scene?.ownShadow(slot) != nil }
        set { if hasMaterial, editable, newValue != shadowIsOwn { let s = slot; edit { $0.setOwnShadow(s, newValue) } } }
    }
    func shadowNumber(_ key: String) -> Double { scene?.ownShadow(slot)?[key]?.double ?? 0 }
    func setShadowNumber(_ key: String, _ v: Double) {
        if shadowIsOwn, editable, v.isFinite, v != shadowNumber(key) { let s = slot; edit { $0.setOwnShadow(s, key, v) } }
    }
    var shadowColor: String { scene?.ownShadow(slot)?["color"]?.string.flatMap(SceneHex.opaque) ?? "#000000" }
    func setShadowColor(_ hex: String) {
        if shadowIsOwn, editable, let c = SceneHex.opaque(hex), c != shadowColor { let s = slot; edit { $0.setOwnShadowColor(s, c) } }
    }
}

extension SceneDocument {
    /// 填充的颜色和位置，没有渐变时只有一个
    func fillStops(_ s: SceneSlot) -> [RampStop] {
        guard hasSlot(s) else { return [] }
        let g = view["slots"]?[s.rawValue]?["material"]?["gradient"], colors = g?["colors"]?.items.compactMap(\.string) ?? []
        return colors.count > 1 ? RampStop.pair(colors, g?["stops"]?.items.compactMap(\.double) ?? []) : RampStop.pair([mainColor(s)], [])
    }
    mutating func setFillStops(_ s: SceneSlot, _ stops: [RampStop]) { apply("material.ramp", slot: s, Self.ramp(stops)) }

    func outlineStops(_ s: SceneSlot) -> [RampStop] {
        let line = view["slots"]?[s.rawValue]?["outline"]
        return RampStop.pair(line?["colors"]?.items.compactMap(\.string) ?? [], line?["stops"]?.items.compactMap(\.double) ?? [])
    }
    mutating func setOutlineStops(_ s: SceneSlot, _ stops: [RampStop]) { apply("outline.ramp", slot: s, Self.ramp(stops)) }

    private static func ramp(_ stops: [RampStop]) -> KeyValuePairs<String, SceneJSON> {
        ["colors": .array(stops.map { .string($0.hex) }), "stops": .numbers(stops.map(\.at))]
    }

    /// 自己指定的投影，跟随灯光时为 nil
    func ownShadow(_ s: SceneSlot) -> SceneJSON? { view["slots"]?[s.rawValue]?["shadow"].flatMap { $0.isObject ? $0 : nil } }
    mutating func setOwnShadow(_ s: SceneSlot, _ on: Bool) { apply("slot.shadow", slot: s, ["on": .bool(on)]) }
    mutating func setOwnShadow(_ s: SceneSlot, _ key: String, _ v: Double) { apply("slot.shadow_number", slot: s, ["key": .string(key), "value": .number(v)]) }
    mutating func setOwnShadowColor(_ s: SceneSlot, _ hex: String) { apply("slot.shadow_color", slot: s, ["color": .string(hex)]) }
}
