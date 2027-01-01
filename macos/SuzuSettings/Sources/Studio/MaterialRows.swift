import SwiftUI

/// 属性栏里底板的材质和效果。场景里的写进场景文件，没有场景时写进外观
extension AppearanceForm {
    // MARK: 材质

    @ViewBuilder var material: some View {
        if studio.materialShown {
            // 背景关着时，这里调的是拼音行的底板
            Section(selected == .panel && studio.sceneActive && !studio.hasBoard(.panel) ? SceneStudio.title(studio.slot) : String(localized: "材质")) {
                let slots = studio.backSlots
                if selected == .panel, slots.count > 1 {
                    Picker("材质区域", selection: Binding(get: { studio.slot }, set: { studio.slot = $0 })) {
                        ForEach(slots, id: \.self) { Text(SceneStudio.title($0)).tag($0) }
                    }
                }
                MaterialPicker(studio: studio)
                if studio.hasMaterial {
                    if studio.needsLight {
                        HStack {
                            note("当前没有灯光，添加主灯可呈现材质效果。")
                            Spacer()
                            Button("添加主灯") { studio.addMainLight() }.controlSize(.small)
                        }
                    }
                    if studio.canGradient {
                        Picker("填充", selection: Binding(get: { studio.fillIsRamp }, set: { studio.fillIsRamp = $0 })) {
                            Text("纯色").tag(false)
                            Text("渐变").tag(true)
                        }
                        .pickerStyle(.segmented)
                    }
                    if studio.fillIsRamp {
                        RampRows(stops: studio.fillStops, owner: studio.rampOwner) { studio.setFill($0) }
                        materialRow(String(localized: "渐变角度"), .gradientAngle, 0...360, step: 5, unit: "°")
                    } else {
                        ColorRow(title: String(localized: "颜色"), hex: studio.boardColor, opacity: false) { studio.setBoardColor($0) }
                    }
                    materialRow(String(localized: "不透明度"), .opacity, 0...100, unit: "%")
                    Toggle("切角", isOn: Binding(get: { studio.chamfer }, set: { studio.chamfer = $0 }))
                    if studio.slot == .base, studio.frameCornerMost > 0 {
                        sliderRow(title: studio.chamfer ? String(localized: "切角大小") : String(localized: "圆角半径"),
                                  value: Binding(get: { studio.frameCorner }, set: { studio.frameCorner = $0 }), range: 0...studio.frameCornerMost, step: 0.5, unit: "pt")
                    }
                    // 物理材质细节直接归位在材质区内部，不与几何内边距混在一起
                    fold(String(localized: "表面材质")) {
                        if studio.slot == .base { frameDetails }
                        surface
                    }
                }
            }
            .disabled(!studio.materialEditable)
        }
    }

    @ViewBuilder var materialEffects: some View {
        // 背景的描边归在“边框”里，渐变归在“填充”里
        let effects = studio.boxEffects.filter { $0 != "gradient" && !(selected == .panel && $0 == "outline") }
        if studio.hasMaterial, !effects.isEmpty {
            Section("效果") {
                ForEach(effects, id: \.self) { id in
                    EffectGroup(studio: studio, title: SceneStudio.effectTitle(id), remove: { studio.setBoxEffect(id, false) }) { boxEffect(id) }
                }
            }
            .disabled(!studio.materialEditable)
        }
    }

    /// 材质不常用的几项
    @ViewBuilder var surface: some View {
        if studio.hasMaterial {
            Toggle(isOn: Binding(get: { studio.materialLit }, set: { studio.materialLit = $0 })) {
                Text("光照响应")
                Text("控制当前元素是否受场景光源影响。")
            }
            materialRow(String(localized: "光滑度"), .smooth, 0...100, unit: "%")
            materialRow(String(localized: "厚度"), .thickness, 0...20, step: 0.5, unit: "pt")
            materialRow(String(localized: "颗粒强度"), .grain, 0...100, unit: "%")
            materialRow(String(localized: "金属度"), .metal, 0...100, unit: "%")
        }
    }

    @ViewBuilder private func boxEffect(_ id: String) -> some View {
        switch id {
            case "glow":
            materialRow(String(localized: "强度"), .glow, 0...300, step: 5, unit: "%")
            if let glowColor = studio.glowColor {
                ColorRow(title: String(localized: "颜色"), hex: glowColor, opacity: false) { studio.setGlowColor($0) }
            }
            case "texture": textureRows
            case "reflect":
            materialRow(String(localized: "强度"), .reflect, 0...100, unit: "%")
            if studio.needsPartLight { note("反光需要光源。请为光环或模型启用内置光源，或开启环境反射。") }
            case "outline": sceneOutline
            case "glass":
            materialRow(String(localized: "厚度"), .glassThickness, 1...40, step: 0.5, unit: "pt")
            materialRow(String(localized: "折射强度"), .glassBend, 0...100, unit: "%")
            if studio.value(.glassBend) > 0 { materialRow(String(localized: "色散强度"), .glassDispersion, 0...100, unit: "%") }
            materialRow(String(localized: "反射强度"), .glassShine, 0...400, step: 5, unit: "%")
            materialRow(String(localized: "柔和度"), .glassSoft, 0...100, unit: "%")
            materialRow(String(localized: "染色强度"), .glassTint, 0...100, unit: "%")
            ColorRow(title: String(localized: "染色颜色"), hex: studio.glassColor, opacity: false) { studio.setGlassColor($0) }
            case "shadow": surfaceShadow
            case "scanlines", "noise", "sweep": surfaceFx(id)
            default: materialRow(String(localized: "抬升高度"), .lift, 0...12, step: 0.5, unit: "pt")
        }
    }

    @ViewBuilder private var textureRows: some View {
        Picker("纹理", selection: Binding(get: { studio.texture }, set: { studio.texture = $0 })) {
            Text("圆点").tag("dot")
            Text("方格").tag("square")
            Text("蜂窝").tag("hex")
        }
        if studio.texture != "none" {
            ColorRow(title: String(localized: "纹理颜色"), hex: studio.textureColor, opacity: false) { studio.setTextureColor($0) }
            materialRow(String(localized: "纹理间距"), .dotSpacing, 4...64, step: 0.5, unit: "pt")
            if studio.texture == "dot" {
                materialRow(String(localized: "圆点半径"), .dotRadius, 0.25...4, step: 0.25, unit: "pt")
            } else {
                Picker("网格层级", selection: Binding(get: { studio.textureInFront }, set: { studio.textureInFront = $0 })) {
                    Text("文字前方").tag(true)
                    Text("文字后方").tag(false)
                }
                materialRow(String(localized: "线条宽度"), .lineWidth, 0.5...4, step: 0.25, unit: "pt")
            }
            materialRow(String(localized: "纹理强度"), .dotStrength, 0...100, unit: "%")
        }
    }

    /// 场景里底板的投影：高度由灯光决定，或者自己指定
    @ViewBuilder private var surfaceShadow: some View {
        let own = studio.shadowIsOwn
        Picker("类型", selection: Binding(get: { own }, set: { studio.shadowIsOwn = $0 })) {
            Text("跟随灯光").tag(false)
            Text("自定义").tag(true)
        }
        if own {
            ColorRow(title: String(localized: "阴影颜色"), hex: studio.shadowColor, opacity: false) { studio.setShadowColor($0) }
            sliderRow(title: String(localized: "不透明度"), value: Binding(get: { (studio.shadowNumber("opacity") * 100).rounded() }, set: { studio.setShadowNumber("opacity", $0 / 100) }),
                      range: 0...100, step: 1, unit: "%")
            shadowRow(String(localized: "模糊"), "blur", 0...40)
            shadowRow(String(localized: "扩展"), "spread", 0...20)
            VectorRow(title: String(localized: "偏移"), axes: [
                VectorAxis(label: "X", tone: .x, value: { Binding(get: { studio.shadowNumber("x") }, set: { studio.setShadowNumber("x", $0) }) }, range: -40...40, step: 0.5, unit: "pt"),
                VectorAxis(label: "Y", tone: .y, value: { Binding(get: { studio.shadowNumber("y") }, set: { studio.setShadowNumber("y", $0) }) }, range: -40...40, step: 0.5, unit: "pt"),
            ])
        } else {
            materialRow(String(localized: "高度"), .elevation, 0...24, step: 0.5, unit: "pt")
        }
    }

    private func shadowRow(_ title: String, _ key: String, _ range: ClosedRange<Double>) -> some View {
        sliderRow(title: title, value: Binding(get: { studio.shadowNumber(key) }, set: { studio.setShadowNumber(key, $0) }), range: range, step: 0.5, unit: "pt")
    }

    @ViewBuilder var sceneOutline: some View {
        let stroke = studio.sceneStroke, ramp = studio.outlineIsRamp
        if !stroke.parts.segmented { materialRow(String(localized: "描边宽度"), .outlineWidth, 0...8, step: 0.25, unit: "pt") }
        if let first = studio.outlineStops.first {
            ColorRow(title: ramp ? String(localized: "起始颜色") : String(localized: "颜色"), hex: first.hex, opacity: false) { studio.setOutlineFirst($0) }
            materialRow(String(localized: "不透明度"), .outlineOpacity, 0...100, unit: "%")
        }
        StrokePresets(model: stroke)
        advanced(in: "outline") {
            if studio.outline != nil {
                alignRow(Binding(get: { studio.outlineAlign }, set: { studio.outlineAlign = $0 }))
                Picker("填充", selection: Binding(get: { ramp }, set: { studio.outlineIsRamp = $0 })) {
                    Text("纯色").tag(false)
                    Text("渐变").tag(true)
                }
                .pickerStyle(.segmented)
                if ramp { RampRows(stops: studio.outlineStops, owner: studio.rampOwner) { studio.setOutlineStops($0) } }
                if studio.outlineCanFlow {
                    materialRow(String(localized: "渐变角度"), .outlineAngle, 0...360, step: 5, unit: "°")
                    materialRow(String(localized: "流动速度"), .outlineSpeed, -180...180, step: 5, unit: "°/s")
                }
                materialRow(String(localized: "泛光"), .outlineBloom, 0...400, step: 5, unit: "%")
            }
            strokeEditor(stroke)
        }
    }

    private func materialRow(_ title: String, _ f: SceneStudio.MaterialField, _ range: ClosedRange<Double>, step: Double = 1,
    unit: String) -> some View {
        sliderRow(title: title, value: Binding(get: { studio.value(f) }, set: { studio.set(f, $0) }), range: range, step: step, unit: unit)
    }

    // MARK: 没有场景时的效果

    @ViewBuilder func plainEffects(_ owner: StrokeOwner) -> some View {
        let effects = SceneStudio.plainEffects(owner).filter { studio.hasPlainEffect(owner, $0) }
        if sceneOff, !effects.isEmpty {
            Section("效果") {
                ForEach(effects, id: \.self) { id in
                    EffectGroup(studio: studio, title: SceneStudio.effectTitle(id), bare: id == "sheen", keep: EffectKeeper(id: owner.rawValue + id) { studio.keepPlainEffect(owner, id) }, remove: { studio.setPlainEffect(owner, id, false) }) { plainEffect(owner, id) }
                }
            }
        }
    }

    @ViewBuilder private func plainEffect(_ owner: StrokeOwner, _ id: String) -> some View {
        switch id {
            case "gradient":
            if owner == .panel { gradientRows(\.panelBackgroundHex, end: \.panelGradientEndHex, angle: \.panelGradientAngle, default: AppearanceSettings.panelGradientAngleDefault) }
            else { gradientRows(\.highlightBackgroundHex, end: \.highlightGradientEndHex, angle: \.highlightGradientAngle, default: 0) }
            case "outline": plainOutline(owner)
            case "sheen": EmptyView()
            default: if owner == .panel { panelShadow } else { highlightShadow }
        }
    }

    @ViewBuilder private func gradientRows(_ from: WritableKeyPath<AppearanceSettings, String>, end: SceneStudio.OwnColorKey,
        angle: WritableKeyPath<AppearanceSettings, Double?>, default standard: Double) -> some View {
        ownColor(String(localized: "结束颜色"), end) { studio.color(from) }
        sliderRow(title: String(localized: "渐变角度"),
            value: Binding(get: { let v = store.appearance[keyPath: angle] ?? standard; return v < 0 ? v + 360 : v },
            set: { v in store.updateAppearance { $0[keyPath: angle] = v == standard ? nil : v } }),
            range: 0...360, step: 5, unit: "°")
    }

    @ViewBuilder func plainOutline(_ owner: StrokeOwner) -> some View {
        let model = studio.stroke(owner), title = String(localized: "描边颜色")
        // 旧样式只分四边粗细，这里只让已有的外观还能调
        let old = owner == .panel && options.borderPerSide && !options.borderSegmented
        if owner == .panel {
            if !options.borderSegmented, !old { borderRow(String(localized: "描边宽度"), \.borderWidth) }
            colorRow(title, hex: \.borderColorHex)
        } else {
            if !options.highlightBorderSegmented { borderRow(String(localized: "描边宽度"), \.highlightStrokeWidth) }
            colorRow(title, hex: \.highlightStrokeHex)
        }
        StrokePresets(model: model)
        advanced(in: "outline") {
            if old { borderSides }
            strokeEditor(model)
        }
    }

    private var borderSides: some View {
        let keys: [(cell: StrokeModel.Cell, key: WritableKeyPath<AppearanceSettings, Double>)] =
        [(.top, \.borderTop), (.right, \.borderRight), (.bottom, \.borderBottom), (.left, \.borderLeft)]
        return SideSliders(sides: {
            let a = store.appearance
            return keys.map { k in
                let v = a[keyPath: k.key]
                return SideSliders.Side(cell: k.cell, title: k.cell.title, on: v > 0,
                    value: v > 0 ? "\(NumericField.format(v, step: 0.5)) pt" : String(localized: "无"))
            }
        }) { side in
            guard let k = keys.first(where: { $0.cell == side.cell }) else { return AnyView(EmptyView()) }
            return AnyView(borderRow(side.title, k.key))
        }
    }

    private func strokeEditor(_ model: StrokeModel) -> StrokeEditor {
        StrokeEditor(model: model) { title, value, range, step, unit in
            AnyView(sliderRow(title: title, value: value, range: range, step: step, unit: unit))
        }
    }

    private func borderRow(_ title: String, _ kp: WritableKeyPath<AppearanceSettings, Double>) -> some View {
        valueRow(title, kp, range: AppearanceSettings.borderRange, step: 0.5)
    }

    @ViewBuilder private var panelShadow: some View {
        Picker("类型", selection: Binding(get: { PanelShadowMode(rawValue: options.shadowMode) ?? .system },
            set: { v in store.updateAppearance { $0.shadowMode = v.rawValue } })) {
            Text("系统默认").tag(PanelShadowMode.system)
            Text("自定义").tag(PanelShadowMode.custom)
        }
        if options.shadowMode == PanelShadowMode.custom.rawValue {
            colorRow(String(localized: "阴影颜色"), hex: \.shadowColorHex)
            valueRow(String(localized: "扩展"), \.shadowSpread, range: AppearanceSettings.shadowSpreadRange)
            valueRow(String(localized: "模糊"), \.shadowRadius, range: AppearanceSettings.shadowRadiusRange)
            VectorRow(title: String(localized: "偏移"), axes: [
                VectorAxis(label: "X", tone: .x, value: { Binding(get: { store.appearance.shadowOffsetX }, set: { v in store.updateAppearance { $0.shadowOffsetX = v } }) }, range: AppearanceSettings.shadowOffsetRange, step: 1, unit: "pt"),
                VectorAxis(label: "Y", tone: .y, value: { Binding(get: { store.appearance.shadowOffsetY }, set: { v in store.updateAppearance { $0.shadowOffsetY = v } }) }, range: AppearanceSettings.shadowOffsetRange, step: 1, unit: "pt"),
            ])
        }
    }

    @ViewBuilder private var highlightShadow: some View {
        colorRow(String(localized: "阴影颜色"), hex: \.highlightShadowColorHex)
        valueRow(String(localized: "扩展"), \.highlightShadowSpread, range: AppearanceSettings.shadowSpreadRange)
        valueRow(String(localized: "模糊"), \.highlightShadowRadius, range: AppearanceSettings.shadowRadiusRange)
        VectorRow(title: String(localized: "偏移"), axes: [
            VectorAxis(label: "X", tone: .x, value: { Binding(get: { store.appearance.highlightShadowOffsetX }, set: { v in store.updateAppearance { $0.highlightShadowOffsetX = v } }) }, range: AppearanceSettings.shadowOffsetRange, step: 1, unit: "pt"),
            VectorAxis(label: "Y", tone: .y, value: { Binding(get: { store.appearance.highlightShadowOffsetY }, set: { v in store.updateAppearance { $0.highlightShadowOffsetY = v } }) }, range: AppearanceSettings.shadowOffsetRange, step: 1, unit: "pt"),
        ])
    }
}

extension SceneStudio {
    private func gradientEnd(_ owner: StrokeOwner) -> OwnColorKey { owner == .panel ? \.panelGradientEndHex : \.highlightGradientEndHex }

    /// 没有场景时有没有这种效果。调到 0 的，在移除之前仍算有
    func hasPlainEffect(_ owner: StrokeOwner, _ id: String) -> Bool {
        let a = store.appearance
        if keptEffects.contains(owner.rawValue + id) { return true }
        switch id {
            case "gradient": return a[keyPath: gradientEnd(owner)] != nil
            case "sheen": return a.glassSheen == true
            case "outline": return a.highlightStrokeWidth > 0 || a.stroke(owner).widest > 0
            default: return owner == .panel ? a.shadowMode != PanelShadowMode.none.rawValue : a.highlightShadow
        }
    }

    /// 调它的数值时留住，到 0 也还在
    func keepPlainEffect(_ owner: StrokeOwner, _ id: String) {
        if id != "sheen", !keptEffects.contains(owner.rawValue + id), hasPlainEffect(owner, id) { keptEffects.insert(owner.rawValue + id) }
    }

    func setPlainEffect(_ owner: StrokeOwner, _ id: String, _ on: Bool) {
        if on, id != "sheen" { keptEffects.insert(owner.rawValue + id) } else { keptEffects.remove(owner.rawValue + id) }
        let end = gradientEnd(owner), from = color(owner == .panel ? \.panelBackgroundHex : \.highlightBackgroundHex)
        store.updateAppearance { a in
            switch id {
                case "gradient":
                a[keyPath: end] = on ? Self.shaded(from) : nil
                if !on { if owner == .panel { a.panelGradientAngle = nil } else { a.highlightGradientAngle = nil } }
                case "outline":
                if !on { a.highlightBorderSegmented = nil }
                a.highlightStrokeWidth = on ? 1 : 0
                case "sheen": a.glassSheen = on ? true : nil
                default:
                if owner == .panel { a.shadowMode = (on ? PanelShadowMode.system : .none).rawValue } else { a.highlightShadow = on }
            }
        }
    }

    /// 渐变刚加上时的另一端：比原来的颜色暗一些，看得出来
    static func shaded(_ hex: String) -> String {
        guard let c = AppearanceSettings.nsColor(hex: hex, fallback: .white).usingColorSpace(.sRGB) else { return "#C0C0C0" }
        let v = [c.redComponent, c.greenComponent, c.blueComponent].map { Int(($0 * 0.75 * 255).rounded()) }
        return String(format: "#%02X%02X%02X", v[0], v[1], v[2])
    }
}
