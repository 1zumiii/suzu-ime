import SwiftUI

/// 属性栏里的阴影和“AI 标志”
extension AppearanceForm {
    /// 候选框的阴影
    var panelShadowGroup: some View {
        fold(String(localized: "阴影"), studio.shadowSummary) {
            Picker("候选框阴影", selection: Binding(
                get: { PanelShadowMode(rawValue: options.shadowMode) ?? .system },
                set: { v in store.updateAppearance { $0.shadowMode = v.rawValue } }
            )) {
                Text("系统默认").tag(PanelShadowMode.system)
                Text("自定义").tag(PanelShadowMode.custom)
                Text("无").tag(PanelShadowMode.none)
            }
            if options.shadowMode == PanelShadowMode.custom.rawValue {
                colorRow(String(localized: "阴影颜色"), hex: \.shadowColorHex)
                valueRow(String(localized: "扩展"), \.shadowSpread, range: AppearanceSettings.shadowSpreadRange)
                valueRow(String(localized: "模糊"), \.shadowRadius, range: AppearanceSettings.shadowRadiusRange)
                valueRow(String(localized: "X 偏移"), \.shadowOffsetX, range: AppearanceSettings.shadowOffsetRange)
                valueRow(String(localized: "Y 偏移"), \.shadowOffsetY, range: AppearanceSettings.shadowOffsetRange)
            }
        }
    }

    /// 选中候选的阴影
    var highlightShadowGroup: some View {
        fold(String(localized: "阴影"), studio.highlightShadowSummary) {
            Toggle("选中候选的阴影", isOn: Binding(
                get: { options.highlightShadow },
                set: { v in store.updateAppearance { $0.highlightShadow = v } }
            ))
            if options.highlightShadow {
                colorRow(String(localized: "阴影颜色"), hex: \.highlightShadowColorHex)
                valueRow(String(localized: "扩展"), \.highlightShadowSpread, range: AppearanceSettings.shadowSpreadRange)
                valueRow(String(localized: "模糊"), \.highlightShadowRadius, range: AppearanceSettings.shadowRadiusRange)
                valueRow(String(localized: "X 偏移"), \.highlightShadowOffsetX, range: AppearanceSettings.shadowOffsetRange)
                valueRow(String(localized: "Y 偏移"), \.highlightShadowOffsetY, range: AppearanceSettings.shadowOffsetRange)
            }
        }
    }
}
