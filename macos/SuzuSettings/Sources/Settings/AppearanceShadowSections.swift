import SwiftUI

/// 预览里的阴影：圆角矩形向四周扩展 spread 后模糊，与候选框的阴影图层一致
struct ShadowShape: View {
    let color: Color
    let cornerRadius: Double
    let spread: Double
    let blur: Double
    let x: Double
    let y: Double

    var body: some View {
        RoundedRectangle(cornerRadius: cornerRadius + spread, style: .continuous)
            .fill(color)
            .padding(-spread)
            .offset(x: x, y: y)
            .blur(radius: blur / 2)
            .allowsHitTesting(false)
    }
}

/// 外观页“基础样式”里的“阴影”和“AI 标志”两组
extension AppearanceForm {
    /// AI 标志（◇、❖）的位置
    var badgeSection: some View {
        FoldSection("AI 标志", id: "appearance.badge") {
            Toggle("显示 AI 标志", isOn: Binding(
                get: { options.showModelBadge },
                set: { v in store.updateAppearance { $0.showModelBadge = v } }
            ))
            Group {
                sliderRow(title: String(localized: "大小"),
                          value: Binding(get: { (store.appearance.badgeScale * 100).rounded() },
                                         set: { v in store.updateAppearance { $0.badgeScale = v / 100 } }),
                          range: 50...200, step: 5, unit: "%")
                offsetRow(String(localized: "水平偏移"), \.badgeOffsetX, range: AppearanceSettings.badgeOffsetRange, step: 0.5)
                offsetRow(String(localized: "垂直偏移"), \.badgeOffsetY, range: AppearanceSettings.badgeOffsetRange, step: 0.5)
            }
            .disabled(!options.showModelBadge)
        } footer: {
            Text("◇ 表示 Suzu 模型参与了这个候选，❖ 表示万象语法模型参与，两者都参与时合成一个标志。关闭后候选后面不再显示这些标志，拼音等注释照常显示。大小以注释字号为 100%，调整时标志的中心高度不变。水平偏移为正时，标志离候选词更远；垂直偏移为正时，标志向上移。")
        }
    }

    /// 候选框阴影和选中候选的阴影
    @ViewBuilder
    var shadowSection: some View {
        FoldSection("阴影", id: "appearance.shadow", summary: shadowSummary) {
            Picker("候选框阴影", selection: Binding(
                get: { PanelShadowMode(rawValue: options.shadowMode) ?? .system },
                set: { v in store.updateAppearance { $0.shadowMode = v.rawValue } }
            )) {
                Text("系统默认").tag(PanelShadowMode.system)
                Text("自定义").tag(PanelShadowMode.custom)
                Text("无").tag(PanelShadowMode.none)
            }
            .pickerStyle(.segmented)
            if options.shadowMode == PanelShadowMode.custom.rawValue {
                colorRow(String(localized: "阴影颜色"), hex: \.shadowColorHex)
                offsetRow(String(localized: "大小"), \.shadowSpread, range: AppearanceSettings.shadowSpreadRange, step: 1)
                offsetRow(String(localized: "模糊"), \.shadowRadius, range: AppearanceSettings.shadowRadiusRange, step: 1)
                offsetRow(String(localized: "水平偏移"), \.shadowOffsetX, range: AppearanceSettings.shadowOffsetRange, step: 1)
                offsetRow(String(localized: "垂直偏移"), \.shadowOffsetY, range: AppearanceSettings.shadowOffsetRange, step: 1)
            }
            Toggle("选中候选的阴影", isOn: Binding(
                get: { options.highlightShadow },
                set: { v in store.updateAppearance { $0.highlightShadow = v } }
            ))
            if options.highlightShadow {
                colorRow(String(localized: "选中阴影颜色"), hex: \.highlightShadowColorHex)
                offsetRow(String(localized: "选中阴影大小"), \.highlightShadowSpread, range: AppearanceSettings.shadowSpreadRange, step: 1)
                offsetRow(String(localized: "选中阴影模糊"), \.highlightShadowRadius, range: AppearanceSettings.shadowRadiusRange, step: 1)
                offsetRow(String(localized: "选中阴影水平偏移"), \.highlightShadowOffsetX, range: AppearanceSettings.shadowOffsetRange, step: 1)
                offsetRow(String(localized: "选中阴影垂直偏移"), \.highlightShadowOffsetY, range: AppearanceSettings.shadowOffsetRange, step: 1)
            }
        } footer: {
            Text("大小是阴影比候选框四周多出的宽度，模糊越大边缘越柔和、范围越大。阴影颜色可以带透明度，越透明阴影越淡。偏移为正时，阴影向右、向下移。选中候选的阴影画在高亮底色下面，候选框留白较小时，超出候选框的部分不显示。")
        }
    }

    private var shadowSummary: String {
        let mode: String
        switch PanelShadowMode(rawValue: options.shadowMode) ?? .system {
        case .system: mode = String(localized: "系统默认")
        case .custom: mode = String(localized: "自定义")
        case .none: mode = String(localized: "无阴影")
        }
        return options.highlightShadow ? String(localized: "\(mode)，选中候选有阴影") : mode
    }

    private func offsetRow(_ title: String, _ kp: WritableKeyPath<AppearanceSettings, Double>,
                           range: ClosedRange<Double>, step: Double) -> some View {
        sliderRow(title: title,
                  value: Binding(get: { store.appearance[keyPath: kp] },
                                 set: { v in store.updateAppearance { $0[keyPath: kp] = v } }),
                  range: range, step: step, unit: "pt")
    }
}
