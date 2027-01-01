import SwiftUI

/// 环境反射、接触阴影，和罩在文字前面的玻璃
extension SceneDocument {
    private var environment: SceneJSON? { view["environment"] }
    func environmentNumber(_ key: String) -> Double { environment?[key]?.double ?? 0 }
    mutating func setEnvironment(_ key: String, _ value: Double) { apply("environment", ["key": .string(key), "value": .number(value)]) }
    /// 自己设的颜色，没设时为 nil
    func environmentOwnColor(_ key: String) -> String? { environment?[key]?.string.flatMap(SceneHex.opaque) }
    /// 映出来的颜色，没设时是引擎从主题的光里取到的
    func environmentColor(_ key: String) -> String { environmentOwnColor(key) ?? environment?["auto"]?[key]?.string ?? "#FFFFFF" }
    /// nil 为跟随主题的光
    mutating func setEnvironmentColor(_ key: String, _ hex: String?) { apply("environment_color", ["key": .string(key), "color": .string(hex ?? "")]) }

    var contact: Double {
        get { view["contact"]?.double ?? 0 }
        set { apply("contact", ["value": .number(newValue)]) }
    }

    private func glass(_ s: SceneSlot) -> SceneJSON? { view["slots"]?[s.rawValue]?["glass"] }
    func glassNumber(_ s: SceneSlot, _ key: String) -> Double { glass(s)?[key]?.double ?? 0 }
    func glassColor(_ s: SceneSlot) -> String { glass(s)?["color"]?.string ?? "#FFFFFF" }
    mutating func setGlass(_ s: SceneSlot, _ key: String, _ value: Double) { apply("slot.glass", slot: s, ["key": .string(key), "value": .number(value)]) }
    mutating func setGlassColor(_ s: SceneSlot, _ hex: String) { apply("slot.glass_color", slot: s, ["color": .string(hex)]) }
}

extension SceneStudio {
    enum EnvironmentField: CaseIterable { case reflection, windowTurn, windowSize, softness, contact }
    enum EnvironmentLight: String, CaseIterable { case sky, ground, window }

    var reflectsEnvironment: Bool { (scene?.environmentNumber("intensity") ?? 0) > 0 }

    func value(_ f: EnvironmentField) -> Double {
        guard let d = scene else { return 0 }
        switch f {
        case .reflection: return (d.environmentNumber("intensity") * 100).rounded()
        case .windowTurn: return d.environmentNumber("turn").rounded()
        case .windowSize: return (d.environmentNumber("size") * 100).rounded()
        case .softness: return (d.environmentNumber("soft") * 100).rounded()
        case .contact: return (d.contact * 100).rounded()
        }
    }

    func set(_ f: EnvironmentField, _ v: Double) {
        guard v.isFinite, editable, v != value(f) else { return }
        let ratio = v.rounded() / 100
        switch f {
        case .reflection: edit { $0.setEnvironment("intensity", ratio) }
        case .contact: edit { $0.contact = ratio }
        case .windowTurn: if reflectsEnvironment { edit { $0.setEnvironment("turn", v) } }
        case .windowSize: if reflectsEnvironment { edit { $0.setEnvironment("size", ratio) } }
        case .softness: if reflectsEnvironment { edit { $0.setEnvironment("soft", ratio) } }
        }
    }

    func environmentColor(_ light: EnvironmentLight) -> String { scene?.environmentColor(light.rawValue) ?? "#FFFFFF" }
    func setEnvironmentColor(_ light: EnvironmentLight, _ hex: String) {
        guard editable, reflectsEnvironment, let c = SceneHex.opaque(hex), c != environmentColor(light) else { return }
        edit { $0.setEnvironmentColor(light.rawValue, c) }
    }
    var environmentRecolored: Bool { EnvironmentLight.allCases.contains { scene?.environmentOwnColor($0.rawValue) != nil } }
    func resetEnvironmentColors() {
        guard editable, environmentRecolored else { return }
        edit { d in for light in EnvironmentLight.allCases { d.setEnvironmentColor(light.rawValue, nil) } }
    }

    var glassColor: String { scene?.glassColor(slot) ?? "#FFFFFF" }
    /// 白色染上去看不出来，还没选颜色就调强度时先给这个
    static let glassStain = "#9CC8FF"
    func setGlassTint(_ ratio: Double) {
        guard editable, boxEffects.contains("glass") else { return }
        let s = slot, plain = ratio > 0 && SceneHex.opaque(glassColor) == "#FFFFFF"
        edit { d in
            if plain { d.setGlassColor(s, Self.glassStain) }
            d.setGlass(s, "tint", ratio)
        }
    }
    func setGlassColor(_ hex: String) {
        guard editable, boxEffects.contains("glass"), let c = SceneHex.opaque(hex), c != glassColor else { return }
        let s = slot
        edit { d in
            d.setGlassColor(s, c)
            if d.glassNumber(s, "tint") <= 0 { d.setGlass(s, "tint", 0.3) }     // 强度是 0 时选什么颜色都看不出来
        }
    }
}

extension AppearanceForm {
    /// 整个场景的效果
    @ViewBuilder func surroundings(_ id: String) -> some View {
        switch id {
        case "bloom":
            sliderRow(title: String(localized: "强度"), value: Binding(get: { studio.glare }, set: { studio.glare = $0 }), range: 0...100, step: 1, unit: "%")
        case "pixelate": pixelRows
        case "hdr": dynamicRangeRows
        case "contact": environmentRow(String(localized: "强度"), .contact, 0...100, unit: "%")
        default:
            environmentRow(String(localized: "强度"), .reflection, 0...200, step: 5, unit: "%")
            if studio.reflectsEnvironment {
                environmentColor(String(localized: "天光颜色"), .sky)
                environmentColor(String(localized: "地面颜色"), .ground)
                environmentColor(String(localized: "窗光颜色"), .window)
                if studio.environmentRecolored { Button("恢复自动颜色") { studio.resetEnvironmentColors() }.controlSize(.small) }
                environmentRow(String(localized: "窗光方位"), .windowTurn, -180...180, step: 5, unit: "°")
                environmentRow(String(localized: "窗光大小"), .windowSize, 20...300, step: 5, unit: "%")
                environmentRow(String(localized: "柔和度"), .softness, 0...100, unit: "%")
            }
        }
    }

    private func environmentColor(_ title: String, _ light: SceneStudio.EnvironmentLight) -> some View {
        ColorRow(title: title, hex: studio.environmentColor(light), opacity: false) { studio.setEnvironmentColor(light, $0) }
    }

    private func environmentRow(_ title: String, _ f: SceneStudio.EnvironmentField, _ range: ClosedRange<Double>, step: Double = 1, unit: String) -> some View {
        sliderRow(title: title, value: Binding(get: { studio.value(f) }, set: { studio.set(f, $0) }), range: range, step: step, unit: unit)
    }
}
