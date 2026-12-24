import SwiftUI

/// 属性栏里文字的发光，候选文字和选中文字各一组
struct TextGlowRows: View {
    let studio: SceneStudio
    @ObservedObject var store: SettingsStore
    let highlighted: Bool

    private var color: WritableKeyPath<AppearanceSettings, String?> { highlighted ? \.highlightTextGlowColorHex : \.textGlowColorHex }
    private var size: WritableKeyPath<AppearanceSettings, Double?> { highlighted ? \.highlightTextGlowSize : \.textGlowSize }
    private var strength: WritableKeyPath<AppearanceSettings, Double?> { highlighted ? \.highlightTextGlowStrength : \.textGlowStrength }

    var body: some View {
        let hex = store.appearance[keyPath: color]
        Section {
            Toggle("发光", isOn: Binding(get: { hex != nil }, set: { on in
                let start = Self.start(studio.color(highlighted ? \.highlightTextColorHex : \.textColorHex))
                store.updateAppearance {
                    $0[keyPath: color] = on ? start : nil
                    if !on { $0[keyPath: size] = nil; $0[keyPath: strength] = nil }
                }
            }))
            if let hex {
                ColorRow(title: String(localized: "颜色"), hex: hex, opacity: false) { v in store.updateAppearance { $0[keyPath: color] = v } }
                AppearanceSlider(title: String(localized: "大小"),
                                 binding: { Binding(get: { store.appearance[keyPath: size] ?? AppearanceSettings.glowSizeDefault },
                                                    set: { v in store.updateAppearance { $0[keyPath: size] = v } }) },
                                 range: AppearanceSettings.glowSizeRange, step: 0.5, unit: "pt", compact: false)
                AppearanceSlider(title: String(localized: "强度"),
                                 binding: { Binding(get: { ((store.appearance[keyPath: strength] ?? 1) * 100).rounded() },
                                                    set: { v in store.updateAppearance { $0[keyPath: strength] = v / 100 } }) },
                                 range: 10...200, step: 5, unit: "%", compact: false)
            }
        }
    }

    /// 刚打开时的颜色：深色字垫浅光，浅色字用自己的颜色
    private static func start(_ text: String) -> String {
        guard let c = AppearanceSettings.nsColor(hex: text, fallback: .white).usingColorSpace(.sRGB) else { return "#FFFFFF" }
        return 0.299 * c.redComponent + 0.587 * c.greenComponent + 0.114 * c.blueComponent < 0.5 ? "#FFFFFF" : text
    }
}
