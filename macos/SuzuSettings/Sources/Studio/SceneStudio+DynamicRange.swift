import SwiftUI

/// 高动态范围：在线性浮点里合成，屏幕有余量时高光可以比白色更亮
extension SceneStudio {
    var usesHDR: Bool {
        get { scene?.sceneProp(["hdr"]) != nil }
        set { if newValue != usesHDR, editable { edit { $0.setSceneProp(["hdr"], newValue ? .fields(["strength": .number(0.5)]) : nil) } } }
    }
    /// 高光用掉屏幕多少余量，百分比
    var hdrStrength: Double {
        get { ((scene?.sceneProp(["hdr", "strength"])?.double ?? 0.5) * 100).rounded() }
        set { if usesHDR, editable, newValue.isFinite, newValue != hdrStrength { edit { $0.setSceneProp(["hdr", "strength"], .number(newValue.rounded() / 100)) } } }
    }
}

extension AppearanceForm {
    @ViewBuilder var dynamicRangeRows: some View {
        sliderRow(title: String(localized: "高光强度"), value: Binding(get: { studio.hdrStrength }, set: { studio.hdrStrength = $0 }), range: 0...100, step: 5, unit: "%")
        if studio.showsHDR { note("当前屏幕正以高动态范围显示。") }
    }
}
