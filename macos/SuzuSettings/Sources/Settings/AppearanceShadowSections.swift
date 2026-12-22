import SwiftUI

/// 属性栏里的阴影和“AI 标志”
extension AppearanceForm {
    /// AI 标志（◇、❖）的颜色和位置
    var badgeGroup: some View {
        fold(String(localized: "AI 标志")) {
            Group {
                if studio.editable {
                    ColorRow(title: String(localized: "颜色"), hex: studio.markerColor, opacity: false) { studio.setMarkerColor($0) }
                }
                sliderRow(title: String(localized: "大小"),
                          value: Binding(get: { (store.appearance.badgeScale * 100).rounded() },
                                         set: { v in store.updateAppearance { $0.badgeScale = v / 100 } }),
                          range: 50...200, step: 5, unit: "%")
                valueRow(String(localized: "水平偏移"), \.badgeOffsetX, range: AppearanceSettings.badgeOffsetRange, step: 0.5)
                valueRow(String(localized: "垂直偏移"), \.badgeOffsetY, range: AppearanceSettings.badgeOffsetRange, step: 0.5)
            }
            .disabled(!options.showModelBadge)
            Text("◇ 表示 Suzu 模型参与了这个候选，❖ 表示万象语法模型参与，两者都参与时合成一个标志。")
                .font(.callout)
                .foregroundStyle(.secondary)
        }
    }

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
                valueRow(String(localized: "大小"), \.shadowSpread, range: AppearanceSettings.shadowSpreadRange)
                valueRow(String(localized: "模糊"), \.shadowRadius, range: AppearanceSettings.shadowRadiusRange)
                valueRow(String(localized: "水平偏移"), \.shadowOffsetX, range: AppearanceSettings.shadowOffsetRange)
                valueRow(String(localized: "垂直偏移"), \.shadowOffsetY, range: AppearanceSettings.shadowOffsetRange)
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
                valueRow(String(localized: "大小"), \.highlightShadowSpread, range: AppearanceSettings.shadowSpreadRange)
                valueRow(String(localized: "模糊"), \.highlightShadowRadius, range: AppearanceSettings.shadowRadiusRange)
                valueRow(String(localized: "水平偏移"), \.highlightShadowOffsetX, range: AppearanceSettings.shadowOffsetRange)
                valueRow(String(localized: "垂直偏移"), \.highlightShadowOffsetY, range: AppearanceSettings.shadowOffsetRange)
            }
        }
    }
}
