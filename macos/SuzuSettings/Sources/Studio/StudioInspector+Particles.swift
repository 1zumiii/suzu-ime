import AppKit
import SwiftUI
import UniformTypeIdentifiers

/// 属性栏里的粒子
extension AppearanceForm {
    @ViewBuilder var particleCards: some View {
        if tab == .primary {
            StudioCard(studio: studio, title: String(localized: "变换"), icon: .transform) {
                anchorRows(.particles)
                Picker("发射形状", selection: word(["from"], "point")) {
                    Text("点").tag("point")
                    Text("线").tag("span")
                    Text("边缘").tag("edge")
                }
                if from == "edge" {
                    Picker("位于", selection: word(["side"], "around")) {
                        Text("四周").tag("around")
                        Text("上边").tag("top")
                        Text("下边").tag("bottom")
                        Text("左边").tag("left")
                        Text("右边").tag("right")
                    }
                    sliderRow(title: String(localized: "前后"), value: Binding(get: { studio.value(.depth) }, set: { studio.set(.depth, $0) }), range: -200...200, step: 1, unit: "pt")
                } else {
                    placeRow
                    if from == "span" {
                        VectorRow(title: String(localized: "范围"), axes: [axis("宽", .x, "span", 0, [1, 0], 0...200, step: 5, unit: "%", k: 100), axis("高", .y, "span", 1, [1, 0], 0...200, step: 5, unit: "%", k: 100)])
                    }
                }
                advanced { whenRow }
            }
            StudioCard(studio: studio, title: String(localized: "外观"), icon: .material) { particleLook }
            addOnSection { partEffect($0, .particles) }
            AddEffectButton(studio: studio, title: "添加光影效果", tab: .primary)
        } else {
            StudioCard(studio: studio, title: String(localized: "发射"), icon: .effect("emit")) { particleEmission }
            StudioCard(studio: studio, title: String(localized: "运动"), icon: .effect("sway")) { particleMotion }
        }
    }

    private var from: String { studio.prop(["from"])?.string ?? "point" }

    @ViewBuilder private var particleLook: some View {
        HStack {
            Menu("套用预设") { ForEach(ParticlePreset.allCases) { p in Button(p.title) { studio.usePreset(p) } } }.fixedSize()
            Button("换一批") { studio.reseedParticles() }
        }
        Picker("形状", selection: Binding(get: { studio.particleShape }, set: { studio.particleShape = $0 })) {
            Text("圆点").tag("dot")
            Text("方块").tag("square")
            Text("火花条").tag("spark")
            Text("星形").tag("star")
            Text("花瓣").tag("petal")
            Text("贴图").tag("picture")
        }
        if studio.particleShape == "picture" { Button("更换图片…") { Self.pickParticle(studio) } }
        range(String(localized: "大小"), "size", [2, 4], 0.5...40, step: 0.5, unit: "pt")
        Toggle("多种颜色", isOn: Binding(get: { studio.particleRamp }, set: { studio.particleRamp = $0 }))
        if studio.particleRamp {
            RampRows(stops: studio.particleStops, owner: studio.rampOwner) { studio.setParticleStops($0) }
            flagRow(String(localized: "每个随机取一种"), ["vary"], false)
        } else {
            ColorRow(title: String(localized: "颜色"), hex: studio.particleStops[0].hex, opacity: false) { studio.setParticleStops([RampStop(hex: $0, at: 0)]) }
        }
        propRow(String(localized: "不透明度"), ["opacity"], 1, 0...1, step: 1, unit: "%")
        advanced {
            itemRow(String(localized: "开始大小"), ["scale"], 0, [1, 1], 0...4, step: 5, unit: "%")
            itemRow(String(localized: "结束大小"), ["scale"], 1, [1, 1], 0...4, step: 5, unit: "%")
            VectorRow(title: String(localized: "淡入淡出"), axes: [axis("入", .x, "fade", 0, [0.1, 0.4], 0...100, step: 5, unit: "%", k: 100), axis("出", .y, "fade", 1, [0.1, 0.4], 0...100, step: 5, unit: "%", k: 100)])
            propRow(String(localized: "闪烁"), ["twinkle"], 0, 0...1, step: 5, unit: "%")
            if studio.particleShape == "spark" { propRow(String(localized: "拖尾时长"), ["trail"], 0.04, 0...0.3, step: 0.01, unit: "s") }
            if studio.particleShape != "picture" {
                propRow(String(localized: "边缘虚化"), ["soft"], 0, 0...1, step: 5, unit: "%")
                propRow(String(localized: "镂空"), ["hollow"], 0, 0...1, step: 5, unit: "%")
            } else if (studio.prop(["frames"])?.items.count ?? 1) > 1 {
                propRow(String(localized: "播放速度"), ["fps"], 0, 0...30, step: 0.5, unit: String(localized: "帧/秒"))
            }
            propRow(String(localized: "避开文字"), ["clear_text"], 0.8, 0...1, step: 5, unit: "%")
        }
    }

    @ViewBuilder private var particleEmission: some View {
        propRow(String(localized: "每秒数量"), ["rate"], 0, 0...120, step: 1, unit: "")
        propRow(String(localized: "弹出时"), ["burst", "appear"], 0, 0...120, step: 1, unit: "")
        propRow(String(localized: "打字时"), ["burst", "type"], 0, 0...120, step: 1, unit: "")
        propRow(String(localized: "换选时"), ["burst", "select"], 0, 0...120, step: 1, unit: "")
        propRow(String(localized: "翻页时"), ["burst", "page"], 0, 0...120, step: 1, unit: "")
        advanced(in: "emit") { propRow(String(localized: "喷发时长"), ["burst", "over"], 0, 0...3, step: 0.05, unit: "s") }
        note("同时最多显示 400 个，超出时先出现的先消失。")
    }

    @ViewBuilder private var particleMotion: some View {
        range(String(localized: "寿命"), "life", [0.6, 1.2], 0.05...12, step: 0.05, unit: "s")
        range(String(localized: "初速"), "speed", [20, 60], 0...800, step: 1, unit: "pt/s")
        propRow(String(localized: "方向"), ["direction"], -90, -180...180, step: 5, unit: "°")
        if from == "edge" {
            Toggle(isOn: Binding(get: { studio.prop(["outward"])?.bool ?? false }, set: { studio.setProp(["outward"], .bool($0)) })) {
                Text("朝外发射")
                Text("方向从每条边的外侧量起，0° 为正对外侧。")
            }
        }
        propRow(String(localized: "张角"), ["spread"], 360, 0...360, step: 5, unit: "°")
        propRow(String(localized: "重力"), ["gravity"], 0, -1000...1000, step: 5, unit: "")
        propRow(String(localized: "阻力"), ["drag"], 0, 0...12, step: 0.1, unit: "")
        advanced(in: "motion") {
            propRow(String(localized: "左右摆幅"), ["sway", "amplitude"], 0, 0...60, step: 0.5, unit: "pt")
            if studio.number(["sway", "amplitude"], 0) > 0 { propRow(String(localized: "摆动周期"), ["sway", "period"], 2, 0.2...20, step: 0.1, unit: "s") }
            range(String(localized: "自转"), "spin", [0, 0], -1440...1440, step: 5, unit: "°/s")
            propRow(String(localized: "翻转"), ["tumble"], 0, 0...4, step: 0.05, unit: String(localized: "圈/秒"))
        }
    }

    @MainActor static func pickParticle(_ studio: SceneStudio) {
        let panel = NSOpenPanel()
        panel.allowedContentTypes = [.png, .gif, .webP, .bmp, .tiff]
        panel.message = String(localized: "请选择图片或动图，超过 128×64 像素时会缩小。")
        panel.begin { response in
            guard response == .OK, let url = panel.url else { return }
            studio.importParticlePicture(url)
        }
    }

    /// 每个粒子在两个数之间随机取
    private func range(_ title: String, _ key: String, _ defaults: [Double], _ limits: ClosedRange<Double>, step: Double, unit: String) -> some View {
        func end(_ label: String, _ tone: VectorAxis.Tone, _ i: Int) -> VectorAxis {
            VectorAxis(label: label, tone: tone, value: { Binding(get: { (studio.number([key], index: i, defaults) * 100).rounded() / 100 }, set: { studio.setSpan(key, i, ($0 * 100).rounded() / 100, defaults) }) },
                       range: limits, step: step, unit: unit)
        }
        return VectorRow(title: title, axes: [end("小", .x, 0), end("大", .y, 1)])
    }

    private func axis(_ label: String, _ tone: VectorAxis.Tone, _ key: String, _ i: Int, _ defaults: [Double], _ range: ClosedRange<Double>, step: Double, unit: String, k: Double = 1) -> VectorAxis {
        VectorAxis(label: label, tone: tone, value: { Binding(get: { (studio.number([key], index: i, defaults) * k * 100).rounded() / 100 }, set: { studio.setNumber([key], index: i, ($0 * 100).rounded() / 100 / k, defaults) }) },
                   range: range, step: step, unit: unit)
    }
}
