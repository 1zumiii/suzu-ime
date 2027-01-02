import AppKit
import SwiftUI

/// 属性栏里的场景和场景部件
extension AppearanceForm {
    @ViewBuilder
    var scene: some View {
        if tab == .primary {
            StudioCard(studio: studio, title: String(localized: "环境与光照"), icon: .scene) {
                if studio.sceneID.isEmpty {
                    Button("添加场景") { studio.newScene() }.disabled(!studio.canChange)
                }
                if studio.sceneFailed, !store.appearance.sceneTheme.isEmpty {
                    Label("场景文件缺失或无效，已按普通样式显示。", systemImage: "exclamationmark.triangle")
                        .foregroundStyle(.red)
                }
                if studio.sceneActive {
                    Picker("布局", selection: Binding(get: { studio.layoutTemplate }, set: { studio.layoutTemplate = $0 })) {
                        Text("默认").tag("")
                        Text("常规").tag("classic")
                        Text("胶囊").tag("pill")
                        Text("独立卡片").tag(SceneStudio.cardGrid)
                        Text("极简").tag("minimal_inline")
                    }
                    .disabled(!studio.editable)
                    scaleRow(String(localized: "灯光强度"), \.sceneLight)
                    scaleRow(String(localized: "投影强度"), \.sceneShadow)
                    if studio.sceneMoves { scaleRow(String(localized: "动画速度"), \.sceneSpeed) }
                    if studio.recolored { Button("恢复场景原有配色") { studio.resetColors() } }
                    Group {
                        ColorRow(title: String(localized: "环境光颜色"), hex: studio.ambientColor, opacity: false) { studio.setAmbientColor($0) }
                        sliderRow(title: String(localized: "环境光强度"), value: Binding(get: { studio.ambientIntensity }, set: { studio.ambientIntensity = $0 }),
                                  range: 0...200, step: 5, unit: "%")
                    }
                    .disabled(!studio.editable)
                }
            }
            if studio.sceneActive {
                Section {
                    advanced(SceneStudio.LayoutField.allCases.contains { studio.value($0) > 0 } ? String(localized: "已设置") : "") {
                        note("限制候选框的最小尺寸，避免缩得太小时与场景部件重叠。")
                        layoutRow(String(localized: "最小行高"), .itemHeight, 0...80)
                        layoutRow(String(localized: "最小候选间距"), .itemGap, 0...40)
                        layoutRow(String(localized: "最小候选内边距"), .itemPadding, 0...40)
                        layoutRow(String(localized: "横排最小行距"), .rowGap, 0...60)
                        layoutRow(String(localized: "竖排最小行距"), .columnGap, 0...60)
                        layoutRow(String(localized: "翻页箭头向外偏移"), .pagerShift, 0...40)
                        Toggle("紧凑", isOn: Binding(get: { studio.value(.compact) > 0 }, set: { studio.set(.compact, $0 ? 1 : 0) }))
                    }
                }
                .disabled(!studio.editable)
            }
            if studio.hasOtherScenes { otherScenes }
            if !studio.sceneID.isEmpty {
                Section { Button("移除场景") { studio.removeScene() }.disabled(!studio.canChange) }
            }
        } else if studio.sceneActive {
            addOnSection { surroundings($0) }
            emptyEffectHint(!studio.addOns.contains(where: studio.hasAddOn), text: "还没有后期效果，可添加泛光、接触阴影、环境反射、像素化或高动态范围。")
            AddEffectButton(studio: studio, title: "添加后期效果", tab: .secondary)
        }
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
        if studio.part?.kind == .particles {
            particleCards
        } else if let p = studio.part {
            if tab == .primary {
                StudioCard(studio: studio, title: String(localized: "变换"), icon: .transform) {
                    anchorRows(p.kind)
                    if p.kind != .light { placeRow }
                    if p.kind != .model, p.kind != .sprite {
                        ColorRow(title: String(localized: "颜色"), hex: studio.partColor(p), opacity: false) { studio.setPartColor($0) }
                    }
                    partBasics(p.kind)
                    advanced { partDetails(p.kind) }
                }
                addOnSection(filter: { !SceneStudio.isMotionAddOn($0.id) }) { partEffect($0, p.kind) }
                AddEffectButton(studio: studio, title: "添加光影效果", tab: .primary)
            } else {
                let hasMotion = studio.addOns.contains { studio.hasAddOn($0) && SceneStudio.isMotionAddOn($0.id) }
                addOnSection(
                    filter: { SceneStudio.isMotionAddOn($0.id) },
                    play: { id in
                        switch id {
                        case "on_appear": return { studio.playAction?(0) }
                        case "on_select": return { studio.playAction?(1) }
                        case "on_page": return { studio.playAction?(2) }
                        default: return nil
                        }
                    }
                ) { partEffect($0, p.kind) }
                emptyEffectHint(!hasMotion, text: "还没有动画，可添加旋转、摆动、触发动画或状态机。")
                AddEffectButton(studio: studio, title: "添加动画", tab: .secondary)
            }
        }
    }

    /// 每种部件常用的几项（多轴项采用紧凑 VectorRow）
    @ViewBuilder
    private func partBasics(_ kind: ScenePartKind) -> some View {
        switch kind {
        case .light:
            partRow(String(localized: "亮度"), .strength, 0...300, step: 5, unit: "%")
            partRow(String(localized: "Z 轴高度"), .height, 5...500, step: 5, unit: "pt")
            VectorRow(title: String(localized: "光源尺寸"), axes: [
                partAxis("宽", .x, .lightWidth, 0...400, step: 10, unit: "pt"),
                partAxis("高", .y, .lightHeight, 0...400, step: 10, unit: "pt"),
            ])
            partRow(String(localized: "光追阴影"), .shadow, 0...100, step: 5, unit: "%")
        case .model:
            VectorRow(title: String(localized: "旋转"), axes: [
                partAxis("X", .x, .tilt, -90...90, step: 1, unit: "°"),
                partAxis("Y", .y, .yaw, -180...180, step: 5, unit: "°"),
                partAxis("Z", .z, .roll, -180...180, step: 5, unit: "°"),
            ])
            partRow(String(localized: "大小"), .size, 8...128, unit: "pt")
        case .ring:
            scaleRows
            partRow(String(localized: "线宽"), .line, 0.25...12, step: 0.25, unit: "pt")
            partRow(String(localized: "旋转角度"), .tilt, -90...90, unit: "°")
        case .sprite: spriteBasics
        case .particles: EmptyView()     // 见 particleCards
        case .halo:
            if studio.fixedSize { partRow(String(localized: "大小"), .diameter, 10...300, step: 2, unit: "pt") } else { scaleRows }
            partRow(String(localized: "不透明度"), .opacity, 0...100, unit: "%")
            Toggle(isOn: Binding(get: { studio.fixedSize }, set: { studio.fixedSize = $0 })) {
                Text("固定尺寸")
                Text("关闭后，尺寸随候选框缩放。")
            }
        }
    }

    /// 横向、纵向的位置，和候选框表面的前后距离
    var placeRow: some View {
        VectorRow(title: String(localized: "位置"), axes: [placeAxis(0), placeAxis(1), partAxis("Z", .z, .depth, -200...200, unit: "pt")])
    }

    private func placeAxis(_ axis: Int) -> VectorAxis {
        let unit = studio.placeUnit(axis), ring = studio.part?.kind == .ring
        return VectorAxis(
            label: axis == 0 ? "X" : "Y",
            tone: axis == 0 ? .x : .y,
            value: { Binding(get: { studio.place(axis, unit) }, set: { studio.setPlace(axis, unit, $0) }) },
            range: unit == .distance ? -200...200 : ring ? -100...200 : 1...99,
            step: unit == .distance ? 1 : 0.5,
            unit: unit == .distance ? "pt" : "%"
        )
    }

    private func partAxis(_ label: String, _ tone: VectorAxis.Tone, _ f: SceneStudio.PartField, _ range: ClosedRange<Double>, step: Double = 1, unit: String) -> VectorAxis {
        VectorAxis(label: label, tone: tone, value: { Binding(get: { studio.value(f) }, set: { studio.set(f, $0) }) }, range: range, step: step, unit: unit)
    }

    @ViewBuilder
    private func partDetails(_ kind: ScenePartKind) -> some View {
        if !studio.linkedParts.isEmpty {
            Toggle(isOn: Binding(get: { studio.linked }, set: { studio.linked = $0 })) {
                Text("重合的图层一起调整")
                Text(studio.linkSummary)
            }
        }
        if kind == .model {
            Toggle(isOn: Binding(get: { studio.partLit }, set: { studio.partLit = $0 })) {
                Text("光照响应")
                Text("关闭后不受场景灯光影响。")
            }
            if !studio.clearPart { partRow(String(localized: "宝石质感"), .gem, 0...100, unit: "%") }     // 透光后明暗来自折射
            modelShape
        }
        whenRow
        if kind == .ring {
            partRow(String(localized: "纵深"), .ringDepth, 0...100, unit: "%")
            partRow(String(localized: "前侧不透明度"), .front, 0...100, unit: "%")
            partRow(String(localized: "后侧不透明度"), .back, 0...100, unit: "%")
            if studio.hasArc { partRow(String(localized: "圆弧角度"), .arc, 10...360, step: 5, unit: "°") }
            partRow(String(localized: "起始角度"), .ringStart, -180...360, step: 5, unit: "°")
            partRow(String(localized: "分段数"), .ringCount, 1...36, unit: "")
            partRow(String(localized: "刻度长度（0 表示线条）"), .ringTicks, 0...20, step: 0.5, unit: "pt")
        }
    }

    @ViewBuilder
    func partEffect(_ id: String, _ kind: ScenePartKind) -> some View {
        switch id {
        case "turn": partRow(String(localized: "旋转速度"), .turn, -180...180, unit: "°/s")
        case "react": partRow(String(localized: "每次转动"), .react, -360...360, step: 5, unit: "°")
        case "soft_shadow": partRow(String(localized: "强度"), .shadow, 0...100, unit: "%")
        case "bloom": partRow(String(localized: "强度"), .bloom, 0...400, step: 5, unit: "%")
        case "ring_glow": partRow(String(localized: "大小"), .ringGlow, 0...24, step: 0.5, unit: "pt")
        case "breathe":
            partRow(String(localized: "呼吸幅度"), .pulseAmount, 5...100, step: 5, unit: "%")
            partRow(String(localized: "呼吸周期"), .pulsePeriod, 0.5...20, step: 0.5, unit: "s")
            advanced(in: id) { partRow(String(localized: "呼吸相位"), .pulsePhase, -180...360, step: 5, unit: "°") }
        case "sway":
            let light = kind == .light
            let ampAxes: [VectorAxis] = [
                partAxis("X", .x, .motionX, light ? -100...100 : -300...300, step: light ? 5 : 1, unit: light ? "%" : "pt"),
                partAxis("Y", .y, .motionY, -100...100, step: light ? 5 : 1, unit: light ? "%" : "pt"),
            ] + (light ? [] : [partAxis("Z", .z, .motionZ, -200...200, step: 1, unit: "pt")])
            VectorRow(title: String(localized: "振幅"), axes: ampAxes)
            partRow(String(localized: "摆动周期"), .motionPeriod, 0.5...20, step: 0.5, unit: "s")
            advanced(in: id) {
                let phaseAxes: [VectorAxis] = [
                    partAxis("X", .x, .motionPhaseX, -180...360, step: 5, unit: "°"),
                    partAxis("Y", .y, .motionPhaseY, -180...360, step: 5, unit: "°"),
                ] + (light ? [] : [partAxis("Z", .z, .motionPhaseZ, -180...360, step: 5, unit: "°")])
                VectorRow(title: String(localized: "相位"), axes: phaseAxes)
            }
        case "refract": clearRows
        case "light":
            ColorRow(title: String(localized: "颜色"), hex: studio.partLightColor, opacity: false) { studio.setPartLightColor($0) }
            partRow(String(localized: "亮度"), .partLightStrength, 0...500, step: 5, unit: "%")
            partRow(String(localized: "高度"), .partLightHeight, 1...200, step: 1, unit: "pt")
            Toggle("呼吸", isOn: Binding(get: { studio.partLightPulseEnabled }, set: { studio.partLightPulseEnabled = $0 }))
            if studio.partLightPulseEnabled {
                partRow(String(localized: "呼吸幅度"), .partLightPulseAmount, 5...100, step: 5, unit: "%")
                partRow(String(localized: "呼吸周期"), .partLightPulsePeriod, 0.5...20, step: 0.5, unit: "s")
                advanced(in: id) { partRow(String(localized: "呼吸相位"), .partLightPulsePhase, -180...360, step: 5, unit: "°") }
            }
        default: partProp(id, kind)
        }
    }

    var partOpacity: some View { partRow(String(localized: "不透明度"), .opacity, 0...100, unit: "%") }

    @ViewBuilder
    private var scaleRows: some View {
        VectorRow(title: String(localized: "尺寸比例"), axes: [
            partAxis("宽", .x, .scaleX, 20...250, step: 1, unit: "%"),
            partAxis("高", .y, .scaleY, 20...250, step: 1, unit: "%"),
        ])
    }

    private func partRow(_ title: String, _ f: SceneStudio.PartField, _ range: ClosedRange<Double>, step: Double = 1, unit: String) -> some View {
        sliderRow(title: title, value: Binding(get: { studio.value(f) }, set: { studio.set(f, $0) }), range: range, step: step, unit: unit)
    }

    private func layoutRow(_ title: String, _ f: SceneStudio.LayoutField, _ range: ClosedRange<Double>) -> some View {
        sliderRow(title: title, value: Binding(get: { studio.value(f) }, set: { studio.set(f, $0) }), range: range, step: 0.5, unit: "pt")
    }

    // MARK: 切换动画

    var transitionStyle: some View {
        Picker("切换方式", selection: Binding(get: { studio.selectStyle }, set: { studio.selectStyle = $0 })) {
            Text("无动画").tag("jump")
            Text("滑动").tag("slide")
            Text("原位点亮").tag("glow")
        }
    }

    /// 切换动画的细节。像素装置由药液表示选中，用的是另一套参数
    @ViewBuilder var transitionDetails: some View {
        if studio.pours {
            pourRow(String(localized: "注入"), .fill, 0.05...2)
            pourRow(String(localized: "流动"), .flow, 0.05...2)
            pourRow(String(localized: "消退"), .drain, 0.05...2)
            pourRow(String(localized: "余韵"), .linger, 0.05...4)
            pourRow(String(localized: "晃动"), .stir, 0...200, step: 5, unit: "%")
            if studio.value(.stir) > 0 { pourRow(String(localized: "平静"), .calm, 0.05...4) }
        } else if studio.selectStyle == "slide" {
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
    }

    @ViewBuilder func transitionEffect(_ id: String) -> some View {
        if id == "emphasis" {
            selectRow(String(localized: "持续时长"), .pulseDuration, 0.05...1.0, step: 0.01, unit: "s")
            selectRow(String(localized: "描边泛光"), .pulseBloom, 0...400, step: 5, unit: "%")
            selectRow(String(localized: "自发光"), .pulseGlow, 0...300, step: 5, unit: "%")
            selectRow(String(localized: "缩放幅度"), .pulseScale, 0...25, step: 1, unit: "%")
        } else {
            tremorRow(String(localized: "位移"), .amount, 0...2, step: 0.25, unit: "pt")
            tremorRow(String(localized: "闪烁"), .flicker, 0...100, step: 5, unit: "%")
            tremorRow(String(localized: "频率"), .rate, 1...20, step: 1, unit: "Hz")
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
