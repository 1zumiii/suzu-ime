import AppKit
import SwiftUI

/// 属性栏里的场景和场景部件
extension AppearanceForm {
    @ViewBuilder
    var scene: some View {
        Section {
            if studio.sceneID.isEmpty {
                Button("添加场景") { studio.newScene() }.disabled(!studio.canChange)
            }
            if studio.sceneFailed, !store.appearance.sceneTheme.isEmpty {
                Label("场景文件缺失或无效，已按普通样式显示。", systemImage: "exclamationmark.triangle")
                    .foregroundStyle(.red)
            }
            if studio.sceneActive {
                scaleRow(String(localized: "灯光强度"), \.sceneLight)
                scaleRow(String(localized: "投影强度"), \.sceneShadow)
                if studio.sceneMoves { scaleRow(String(localized: "动画速度"), \.sceneSpeed) }
                if studio.recolored { Button("恢复场景原有配色") { studio.resetColors() } }
            }
        }
        if studio.sceneActive {
            Section {
                Picker("布局", selection: Binding(get: { studio.layoutTemplate }, set: { studio.layoutTemplate = $0 })) {
                    Text("默认").tag("")
                    Text("常规").tag("classic")
                    Text("胶囊").tag("pill")
                    Text("独立卡片").tag(SceneStudio.cardGrid)
                    Text("极简").tag("minimal_inline")
                }
                fold(String(localized: "环境光与泛光")) {
                    ColorRow(title: String(localized: "环境光颜色"), hex: studio.ambientColor, opacity: false) { studio.setAmbientColor($0) }
                    sliderRow(title: String(localized: "环境光强度"),
                              value: Binding(get: { studio.ambientIntensity }, set: { studio.ambientIntensity = $0 }),
                              range: 0...200, step: 5, unit: "%")
                    sliderRow(title: String(localized: "泛光"),
                              value: Binding(get: { studio.glare }, set: { studio.glare = $0 }),
                              range: 0...100, step: 1, unit: "%")
                }
                surroundings
                fold(String(localized: "最小间距"), studio.layoutSummary) {
                    layoutRow(String(localized: "最小行高"), .itemHeight, 0...80)
                    layoutRow(String(localized: "最小候选间距"), .itemGap, 0...40)
                    layoutRow(String(localized: "最小条目内边距"), .itemPadding, 0...40)
                    layoutRow(String(localized: "横排最小行距"), .rowGap, 0...60)
                    layoutRow(String(localized: "竖排最小行距"), .columnGap, 0...60)
                    layoutRow(String(localized: "翻页箭头向外偏移"), .pagerShift, 0...40)
                }
            }
            .disabled(!studio.editable)
        }
        if !studio.sceneID.isEmpty {
            Section { Button("移除场景") { studio.removeScene() }.disabled(!studio.canChange) }
        }
        if studio.hasOtherScenes { otherScenes }
    }

    /// 换掉主题后，自己做过的场景还在，从这里找回
    private var otherScenes: some View {
        Section {
            fold(String(localized: "历史场景")) {
                HStack {
                    Picker("场景效果", selection: Binding(get: { studio.entry?.id ?? "" }, set: { id in
                        if let e = studio.entries.first(where: { $0.id == id }) { studio.selectScene(e.target) }
                    })) {
                        ForEach(studio.entries) { Text($0.title).tag($0.id) }
                    }
                    if let entry = studio.entry, !entry.target.isEmpty {
                        Menu { SceneMenuItems(studio: studio, entry: entry, task: $task) } label: { Label("场景操作", systemImage: "ellipsis") }
                            .labelStyle(.iconOnly)
                            .menuIndicator(.hidden)
                            .fixedSize()
                            .help("场景操作")
                    }
                }
                .sceneTasks(studio, $task)
            }
        }
        .disabled(!studio.canChange)
    }

    private func scaleRow(_ title: String, _ kp: WritableKeyPath<AppearanceSettings, Double>) -> some View {
        sliderRow(title: title,
                  value: Binding(get: { (store.appearance[keyPath: kp] * 100).rounded() },
                                 set: { v in store.updateAppearance { $0[keyPath: kp] = v / 100 } }),
                  range: 0...200, step: 5, unit: "%")
    }

    @ViewBuilder
    var part: some View {
        if let p = studio.part {
            Section {
                NameField(title: "名称", value: studio.partName) { studio.partName = $0 }
                Toggle("显示", isOn: Binding(get: { studio.isShown(p) }, set: { studio.setShown(p, $0) }))
                if !studio.linkedParts.isEmpty {
                    Toggle(isOn: Binding(get: { studio.linked }, set: { studio.linked = $0 })) {
                        Text("联动重合图层")
                        Text(studio.linkSummary)
                    }
                }
            }
            Section {
                if p.kind != .model {
                    ColorRow(title: String(localized: "颜色"), hex: studio.partColor(p), opacity: false) { studio.setPartColor($0) }
                }
                partBasics(p.kind)
                if p.kind != .light { partRow(String(localized: "Z 轴位置"), .depth, -200...200, unit: "pt") }
                Picker("锚点", selection: Binding(get: { studio.followsSelected }, set: { studio.followsSelected = $0 })) {
                    Text("候选框").tag(false)
                    Text("选中项").tag(true)
                }
                LabeledContent("对齐") {
                    HStack(spacing: 6) {
                        Button("水平居中") { studio.centerPart(axis: 0) }
                        Button("垂直居中") { studio.centerPart(axis: 1) }
                    }
                    .controlSize(.small)
                }
                if p.kind == .model || p.kind == .ring {
                    partRow(String(localized: "柔和阴影"), .shadow, 0...100, unit: "%")
                    partRow(String(localized: "泛光"), .bloom, 0...400, step: 5, unit: "%")
                    if p.kind == .model {
                        Toggle(isOn: Binding(get: { studio.partLit }, set: { studio.partLit = $0 })) {
                            Text("光照响应")
                            Text("控制当前元素是否受场景光源影响。")
                        }
                        partRow(String(localized: "宝石质感"), .gem, 0...100, unit: "%")
                    }
                    if p.kind == .ring { partRow(String(localized: "纵深"), .ringDepth, 0...100, unit: "%") }
                }
                partDetails(p.kind)
                if p.kind == .model || p.kind == .ring { partLightGroup }
                if p.kind != .ring { motionGroup(p.kind) }
            }
        }
    }

    /// 每种部件常用的几项
    @ViewBuilder
    private func partBasics(_ kind: ScenePartKind) -> some View {
        switch kind {
        case .light:
            partRow(String(localized: "亮度"), .strength, 0...300, step: 5, unit: "%")
            partRow(String(localized: "Z 轴高度"), .height, 5...500, step: 5, unit: "pt")
        case .model:
            partRow(String(localized: "大小"), .size, 8...128, unit: "pt")
            partRow(String(localized: "旋转速度"), .turn, -180...180, unit: "°/s")
            partRow(String(localized: "旋转过渡"), .react, -360...360, step: 5, unit: "°")
        case .ring:
            scaleRows
            partRow(String(localized: "线宽"), .line, 0.25...12, step: 0.25, unit: "pt")
            partRow(String(localized: "旋转角度"), .tilt, -90...90, unit: "°")
            partRow(String(localized: "旋转速度"), .turn, -180...180, unit: "°/s")
        case .halo:
            if studio.fixedSize { partRow(String(localized: "大小"), .diameter, 10...300, step: 2, unit: "pt") } else { scaleRows }
            partRow(String(localized: "不透明度"), .opacity, 0...100, unit: "%")
            Toggle(isOn: Binding(get: { studio.fixedSize }, set: { studio.fixedSize = $0 })) {
                Text("固定尺寸")
                Text("关闭后，尺寸随候选框缩放。")
            }
        }
    }

    @ViewBuilder
    private func partDetails(_ kind: ScenePartKind) -> some View {
        switch kind {
        case .light:
            fold(String(localized: "光源尺寸")) {
                partRow(String(localized: "光源宽度"), .lightWidth, 0...400, step: 10, unit: "pt")
                partRow(String(localized: "光源高度"), .lightHeight, 0...400, step: 10, unit: "pt")
            }
        case .model:
            fold(String(localized: "旋转")) {
                partRow(String(localized: "Y 轴旋转"), .yaw, -180...180, step: 5, unit: "°")
                partRow(String(localized: "Z 轴旋转"), .roll, -180...180, step: 5, unit: "°")
                partRow(String(localized: "X 轴旋转"), .tilt, -90...90, unit: "°")
            }
        case .ring:
            fold(String(localized: "线条样式")) {
                partRow(String(localized: "前侧不透明度"), .front, 0...100, unit: "%")
                partRow(String(localized: "后侧不透明度"), .back, 0...100, unit: "%")
                partRow(String(localized: "外发光"), .ringGlow, 0...24, step: 0.5, unit: "pt")
                if studio.hasArc {
                    partRow(String(localized: "圆弧角度"), .arc, 10...360, step: 5, unit: "°")
                    Toggle("拖尾", isOn: Binding(get: { studio.trail }, set: { studio.trail = $0 }))
                }
                partRow(String(localized: "分段数"), .ringCount, 1...36, unit: "")
                partRow(String(localized: "起始角度"), .ringStart, -180...360, step: 5, unit: "°")
                partRow(String(localized: "刻度长度（0 表示线条）"), .ringTicks, 0...20, step: 0.5, unit: "pt")
            }
        case .halo:
            EmptyView()
        }
    }

    private var partLightGroup: some View {
        fold(String(localized: "内置光源"), studio.partLightSummary) {
            Toggle("启用", isOn: Binding(get: { studio.partLightEnabled }, set: { studio.partLightEnabled = $0 }))
            if studio.partLightEnabled {
                ColorRow(title: String(localized: "颜色"), hex: studio.partLightColor, opacity: false) { studio.setPartLightColor($0) }
                partRow(String(localized: "亮度"), .partLightStrength, 0...500, step: 5, unit: "%")
                partRow(String(localized: "高度"), .partLightHeight, 1...200, step: 1, unit: "pt")
                Toggle("呼吸", isOn: Binding(get: { studio.partLightPulseEnabled }, set: { studio.partLightPulseEnabled = $0 }))
                if studio.partLightPulseEnabled {
                    partRow(String(localized: "呼吸幅度"), .partLightPulseAmount, 5...100, step: 5, unit: "%")
                    partRow(String(localized: "呼吸周期"), .partLightPulsePeriod, 0.5...20, step: 0.5, unit: "s")
                    partRow(String(localized: "呼吸相位"), .partLightPulsePhase, -180...360, step: 5, unit: "°")
                }
            }
        }
    }

    private func motionGroup(_ kind: ScenePartKind) -> some View {
        fold(String(localized: "动画"), studio.motionSummary) {
            if kind != .model {
                Toggle("呼吸", isOn: Binding(get: { studio.pulseEnabled }, set: { studio.pulseEnabled = $0 }))
                if studio.pulseEnabled {
                    partRow(String(localized: "呼吸幅度"), .pulseAmount, 5...100, step: 5, unit: "%")
                    partRow(String(localized: "呼吸周期"), .pulsePeriod, 0.5...20, step: 0.5, unit: "s")
                    partRow(String(localized: "呼吸相位"), .pulsePhase, -180...360, step: 5, unit: "°")
                }
            }
            Toggle("摆动", isOn: Binding(get: { studio.motionEnabled }, set: { studio.motionEnabled = $0 }))
            if studio.motionEnabled {
                let light = kind == .light
                partRow(String(localized: "X 轴振幅"), .motionX, light ? -100...100 : -300...300, step: light ? 5 : 1, unit: light ? "%" : "pt")
                partRow(String(localized: "Y 轴振幅"), .motionY, -100...100, step: light ? 5 : 1, unit: light ? "%" : "pt")
                if !light { partRow(String(localized: "Z 轴振幅"), .motionZ, -200...200, unit: "pt") }
                partRow(String(localized: "摆动周期"), .motionPeriod, 0.5...20, step: 0.5, unit: "s")
                partRow(String(localized: "X 轴相位"), .motionPhaseX, -180...360, step: 5, unit: "°")
                partRow(String(localized: "Y 轴相位"), .motionPhaseY, -180...360, step: 5, unit: "°")
                if !light { partRow(String(localized: "Z 轴相位"), .motionPhaseZ, -180...360, step: 5, unit: "°") }
            }
        }
    }

    @ViewBuilder
    private var scaleRows: some View {
        partRow(String(localized: "宽度"), .scaleX, 20...250, unit: "%")
        partRow(String(localized: "高度"), .scaleY, 20...250, unit: "%")
    }

    private func partRow(_ title: String, _ f: SceneStudio.PartField, _ range: ClosedRange<Double>, step: Double = 1, unit: String) -> some View {
        sliderRow(title: title, value: Binding(get: { studio.value(f) }, set: { studio.set(f, $0) }), range: range, step: step, unit: unit)
    }

    private func layoutRow(_ title: String, _ f: SceneStudio.LayoutField, _ range: ClosedRange<Double>) -> some View {
        sliderRow(title: title, value: Binding(get: { studio.value(f) }, set: { studio.set(f, $0) }), range: range, step: 0.5, unit: "pt")
    }

    @ViewBuilder
    var selectTransitionGroup: some View {
        if studio.pours {
            Section("切换动画") {
                pourRow(String(localized: "注入"), .fill, 0.05...2)
                pourRow(String(localized: "流动"), .flow, 0.05...2)
                pourRow(String(localized: "消退"), .drain, 0.05...2)
                pourRow(String(localized: "余韵"), .linger, 0.05...4)
                pourRow(String(localized: "晃动"), .stir, 0...200, step: 5, unit: "%")
                if studio.value(.stir) > 0 { pourRow(String(localized: "平静"), .calm, 0.05...4) }
            }
            .disabled(!studio.editable)
        } else if studio.scene != nil {
            Section("切换动画") {
                Picker("切换方式", selection: Binding(get: { studio.selectStyle }, set: { studio.selectStyle = $0 })) {
                    Text("无动画").tag("jump")
                    Text("滑动").tag("slide")
                    Text("原位点亮").tag("glow")
                }
                if studio.selectStyle == "slide" {
                    selectRow(String(localized: "时长"), .duration, 0.05...1.0, step: 0.01, unit: "s")
                    Picker("缓动", selection: Binding(get: { studio.selectFeel }, set: { studio.selectFeel = $0 })) {
                        Text("平滑").tag("smooth")
                        Text("回弹").tag("bounce")
                        Text("快速").tag("snappy")
                    }
                } else if studio.selectStyle == "glow" {
                    selectRow(String(localized: "点亮时长"), .rise, 0.02...0.5, step: 0.01, unit: "s")
                    selectRow(String(localized: "余辉时长"), .fade, 0.05...1.5, step: 0.05, unit: "s")
                }
                Toggle("强调效果", isOn: Binding(get: { studio.selectPulseEnabled }, set: { studio.selectPulseEnabled = $0 }))
                if studio.selectPulseEnabled {
                    selectRow(String(localized: "持续时长"), .pulseDuration, 0.05...1.0, step: 0.01, unit: "s")
                    selectRow(String(localized: "描边泛光"), .pulseBloom, 0...400, step: 5, unit: "%")
                    selectRow(String(localized: "自发光"), .pulseGlow, 0...300, step: 5, unit: "%")
                    selectRow(String(localized: "缩放幅度"), .pulseScale, 0...25, step: 1, unit: "%")
                }
            }
            .disabled(!studio.editable)
            Section("选中动画") {
                Toggle("震颤", isOn: Binding(get: { studio.tremorEnabled }, set: { studio.tremorEnabled = $0 }))
                if studio.tremorEnabled {
                    tremorRow(String(localized: "位移"), .amount, 0...2, step: 0.25, unit: "pt")
                    tremorRow(String(localized: "闪烁"), .flicker, 0...100, step: 5, unit: "%")
                    tremorRow(String(localized: "频率"), .rate, 1...20, step: 1, unit: "Hz")
                }
            }
            .disabled(!studio.editable)
        }
    }

    private func tremorRow(_ title: String, _ f: SceneStudio.TremorField, _ range: ClosedRange<Double>, step: Double, unit: String) -> some View {
        sliderRow(title: title, value: Binding(get: { studio.value(f) }, set: { studio.set(f, $0) }), range: range, step: step, unit: unit)
    }

    private func pourRow(_ title: String, _ f: SceneStudio.PourField, _ range: ClosedRange<Double>, step: Double = 0.01, unit: String = "s") -> some View {
        sliderRow(title: title, value: Binding(get: { studio.value(f) }, set: { studio.set(f, $0) }), range: range, step: step, unit: unit)
    }

    private func selectRow(_ title: String, _ f: SceneStudio.SelectField, _ range: ClosedRange<Double>, step: Double, unit: String) -> some View {
        sliderRow(title: title, value: Binding(get: { studio.value(f) }, set: { studio.set(f, $0) }), range: range, step: step, unit: unit)
    }
}
