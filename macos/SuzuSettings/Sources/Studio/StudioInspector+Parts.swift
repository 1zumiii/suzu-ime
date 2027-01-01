import AppKit
import SwiftUI
import UniformTypeIdentifiers

/// 属性栏里部件的通用属性、贴图、底板花样和像素化
extension AppearanceForm {
    // MARK: 挂在哪

    @ViewBuilder func anchorRows(_ kind: ScenePartKind) -> some View {
        LabeledContent("锚点") {
            Picker("锚点", selection: Binding(get: { studio.anchor }, set: { studio.anchor = $0 })) {
                Text("候选框").tag("panel")
                Text("选中项").tag("selected")
                if kind.perCandidate { Text("每个候选").tag("item") }
                Text("拼音行").tag("header")
                Text("翻页箭头").tag("pager")
            }
            .labelsHidden()
            .frame(maxWidth: .infinity, alignment: .leading)
            centerButton("align.horizontal.center", String(localized: "水平居中"), axis: 0)
            centerButton("align.vertical.center", String(localized: "垂直居中"), axis: 1)
        }
        if studio.anchor == "selected", kind != .particles {
            propRow(String(localized: "跟随时长"), ["follow"], 0, 0...2, step: 0.01, unit: "s")
        }
    }

    private func centerButton(_ symbol: String, _ title: String, axis: Int) -> some View {
        Button { studio.centerPart(axis: axis) } label: {
            Label(title, systemImage: symbol)
                .labelStyle(.iconOnly)
                .font(.system(size: 11))
                .foregroundStyle(.secondary)
                .frame(width: 26, height: StudioLook.row)
                .studioField()
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .help(title)
    }

    @ViewBuilder var whenRow: some View {
        Picker("显示时机", selection: word(["when"], "always")) {
            Text("始终").tag("always")
            Text("横排").tag("horizontal")
            Text("竖排").tag("vertical")
        }
    }

    // MARK: 贴图

    @ViewBuilder var spriteBasics: some View {
        propRow(String(localized: "像素大小"), ["unit"], 2, 0.25...20, step: 0.25, unit: "pt")
        partOpacity
        if studio.spriteFrames > 1 { propRow(String(localized: "播放速度"), ["fps"], 0, 0...30, step: 0.5, unit: String(localized: "帧/秒")) }
        Button("更换图片…") { Self.pickSprite(studio, replacing: true) }
    }

    @MainActor static func pickSprite(_ studio: SceneStudio, replacing: Bool) {
        let panel = NSOpenPanel()
        panel.allowedContentTypes = [.png, .gif, .webP, .bmp, .tiff]
        panel.message = String(localized: "请选择图片或动图，超过 128×64 像素时会缩小。")
        panel.begin { response in
            guard response == .OK, let url = panel.url else { return }
            studio.importSprite(url, replacing: replacing)
        }
    }

    // MARK: 模型的形状

    @ViewBuilder var modelShape: some View {
        propRow(String(localized: "透视"), ["perspective"], 0, 0...1, step: 1, unit: "%")
        shapeRows([], .model)
    }

    /// 压扁拉长与弯曲，平时的形状和动作共用。贴图只有横竖两个方向
    @ViewBuilder private func shapeRows(_ path: [String], _ kind: ScenePartKind) -> some View {
        if kind.shaped {
            let axes: [VectorAxis] = [
                itemAxis("宽", .x, path + ["squash"], 0, [1, 1, 1], 0.05...3, step: 5, unit: "%"),
                itemAxis("高", .y, path + ["squash"], 1, [1, 1, 1], 0.05...3, step: 5, unit: "%"),
            ] + (kind == .model ? [itemAxis("厚", .z, path + ["squash"], 2, [1, 1, 1], 0.05...3, step: 5, unit: "%")] : [])
            VectorRow(title: String(localized: "各方向缩放"), axes: axes)
        }
        if kind == .model {
            VectorRow(title: String(localized: "弯曲"), axes: [
                itemAxis("前", .x, path + ["bend"], 0, [0, 0], -180...180, step: 1, unit: "°"),
                itemAxis("侧", .y, path + ["bend"], 1, [0, 0], -180...180, step: 1, unit: "°"),
            ])
        }
    }

    private func itemAxis(_ label: String, _ tone: VectorAxis.Tone, _ path: [String], _ index: Int, _ defaults: [Double], _ range: ClosedRange<Double>, step: Double, unit: String) -> VectorAxis {
        let s = shown(range, unit)
        return VectorAxis(
            label: label,
            tone: tone,
            value: { Binding(get: { (studio.number(path, index: index, defaults) * s.k * 100).rounded() / 100 }, set: { studio.setNumber(path, index: index, ($0 * 100).rounded() / 100 / s.k, defaults) }) },
            range: s.range,
            step: step,
            unit: unit
        )
    }

    // MARK: 效果

    @ViewBuilder func partProp(_ id: String, _ kind: ScenePartKind) -> some View {
        switch id {
        case "selected_look":
            poseRows(["selected"], kind)
            propRow(String(localized: "过渡时长"), ["ease"], 0.12, 0...2, step: 0.01, unit: "s")
            advanced(in: id) { poseDetails(["selected"], kind) }
        case "on_appear", "on_select", "on_page":
            let path = ["on", String(id.dropFirst(3))]
            poseRows(path, kind)
            if id != "on_appear" { propRow(String(localized: "进入时长"), path + ["rise"], 0.1, 0...2, step: 0.01, unit: "s") }
            propRow(id == "on_appear" ? String(localized: "时长") : String(localized: "恢复时长"), path + ["fall"], 0.25, 0.01...3, step: 0.01, unit: "s")
            Picker("缓动", selection: word(path + ["feel"], "smooth")) {
                Text("平滑").tag("smooth")
                Text("回弹").tag("bounce")
                Text("快速").tag("snappy")
            }
            if id != "on_appear" { flagRow(String(localized: "反向切换时镜像"), path + ["directional"], false) }
            advanced(in: id) {
                propRow(String(localized: "延迟"), path + ["delay"], 0, 0...2, step: 0.01, unit: "s")
                if studio.anchor == "item" { propRow(String(localized: "依次延迟"), path + ["stagger"], 0, 0...0.5, step: 0.01, unit: "s") }
                poseDetails(path, kind)
            }
        case "states": stateRows(id, kind)
        case "route": routeRows(id)
        default: stretchRows(id)
        }
    }

    /// 样子里常用的几项。动作和选中共用
    @ViewBuilder func poseRows(_ path: [String], _ kind: ScenePartKind) -> some View {
        VectorRow(title: String(localized: "位移"), axes: [
            itemAxis("X", .x, path + ["move"], 0, [0, 0], -100...100, step: 0.5, unit: "pt"),
            itemAxis("Y", .y, path + ["move"], 1, [0, 0], -100...100, step: 0.5, unit: "pt"),
        ])
        propRow(String(localized: "缩放"), path + ["scale"], 1, 0...3, step: 5, unit: "%")
        if kind == .model {
            VectorRow(title: String(localized: "旋转"), axes: [
                itemAxis("X", .x, path + ["turn"], 0, [0, 0, 0], -360...360, step: 1, unit: "°"),
                itemAxis("Y", .y, path + ["turn"], 1, [0, 0, 0], -360...360, step: 1, unit: "°"),
                itemAxis("Z", .z, path + ["turn"], 2, [0, 0, 0], -360...360, step: 1, unit: "°"),
            ])
        } else if kind.shaped {
            itemRow(String(localized: "Z 轴旋转"), path + ["turn"], 2, [0, 0, 0], -360...360, step: 1, unit: "°")
        }
        propRow(String(localized: "亮度"), path + ["bright"], 1, 0...4, step: 5, unit: "%")
    }

    @ViewBuilder func poseDetails(_ path: [String], _ kind: ScenePartKind) -> some View {
        shapeRows(path, kind)
        propRow(String(localized: "不透明度"), path + ["opacity"], 1, 0...1, step: 1, unit: "%")
        propColor(String(localized: "染色"), path + ["tint"], "#FFFFFF")
        propRow(String(localized: "发光强度"), path + ["glow", "intensity"], 0, 0...5, step: 5, unit: "%")
        if studio.number(path + ["glow", "intensity"], 0) > 0 { propColor(String(localized: "发光颜色"), path + ["glow", "color"], "#FFFFFF") }
    }

    @ViewBuilder private func routeRows(_ id: String) -> some View {
        Picker("路线", selection: word(["route", "along"], "top")) {
            Text("上边").tag("top")
            Text("下边").tag("bottom")
            Text("左边").tag("left")
            Text("右边").tag("right")
            Text("环绕").tag("around")
        }
        sliderRow(title: String(localized: "周期（0 为静止）"), value: Binding(get: { studio.number(["route", "period"], 6) }, set: { studio.setNumber(["route", "period"], $0 > 0 ? max($0, 0.5) : 0) }),
                  range: 0...60, step: 0.5, unit: "s")
        flagRow(String(localized: "往返"), ["route", "back"], true)
        flagRow(String(localized: "返回时翻转"), ["route", "flip"], false)
        advanced(in: id) {
            propRow(String(localized: "端点边距"), ["route", "inset"], 0, -100...200, step: 1, unit: "pt")
            propRow(String(localized: "起始位置"), ["route", "start"], 0, 0...1, step: 1, unit: "%")
        }
    }

    @ViewBuilder private func stretchRows(_ id: String) -> some View {
        let axis = studio.prop(["stretch", "axis"])?.string ?? "x"
        Picker("方向", selection: word(["stretch", "axis"], "x")) {
            Text("水平").tag("x")
            Text("垂直").tag("y")
            Text("双向").tag("both")
        }
        Picker("中段", selection: word(["stretch", "middle"], "stretch")) {
            Text("拉伸").tag("stretch")
            Text("重复").tag("repeat")
        }
        if axis != "y" { itemRow(String(localized: "宽度增减"), ["stretch", "pad"], 0, [0, 0], -100...200, step: 1, unit: "pt") }
        if axis != "x" { itemRow(String(localized: "高度增减"), ["stretch", "pad"], 1, [0, 0], -100...200, step: 1, unit: "pt") }
        advanced(in: id) {
            if axis != "y" {
                itemRow(String(localized: "宽度比例"), ["stretch", "fit"], 0, [1, 1], 0...4, step: 5, unit: "%")
                cutRow(String(localized: "中段左边界"), "cut_x", 0)
                cutRow(String(localized: "中段右边界"), "cut_x", 1)
            }
            if axis != "x" {
                itemRow(String(localized: "高度比例"), ["stretch", "fit"], 1, [1, 1], 0...4, step: 5, unit: "%")
                cutRow(String(localized: "中段上边界"), "cut_y", 0)
                cutRow(String(localized: "中段下边界"), "cut_y", 1)
            }
        }
    }

    // MARK: 底板花样与像素化

    @ViewBuilder func surfaceFx(_ id: String) -> some View {
        switch id {
        case "scanlines":
            surfaceRow(String(localized: "强度"), "lines", "strength", 0.2, 0...1, step: 1, unit: "%")
            surfaceRow(String(localized: "间距"), "lines", "spacing", 3, 1...40, step: 0.5, unit: "pt")
            surfaceRow(String(localized: "线宽"), "lines", "width", 1, 0.25...20, step: 0.25, unit: "pt")
            surfaceRow(String(localized: "移动速度"), "lines", "speed", 0, -200...200, step: 1, unit: "pt/s")
            surfaceTint("lines", "#000000")
        case "noise":
            surfaceRow(String(localized: "强度"), "noise", "strength", 0.1, 0...1, step: 1, unit: "%")
            surfaceRow(String(localized: "颗粒大小"), "noise", "size", 1, 0.5...10, step: 0.5, unit: "pt")
            surfaceRow(String(localized: "刷新频率"), "noise", "rate", 0, 0...30, step: 1, unit: "Hz")
        default:
            surfaceRow(String(localized: "强度"), "sweep", "strength", 0.25, 0...1, step: 1, unit: "%")
            surfaceRow(String(localized: "宽度"), "sweep", "width", 0.2, 0.02...2, step: 1, unit: "%")
            surfaceRow(String(localized: "角度"), "sweep", "angle", 0, -180...180, step: 5, unit: "°")
            sliderRow(title: String(localized: "周期（0 为静止）"), value: Binding(get: { studio.surfaceNumber("sweep", "period", 0) }, set: { studio.setSurface("sweep", "period", $0 > 0 ? max($0, 0.5) : 0) }),
                      range: 0...60, step: 0.5, unit: "s")
            if studio.surfaceNumber("sweep", "period", 0) == 0 { surfaceRow(String(localized: "位置"), "sweep", "at", 0.5, 0...1, step: 1, unit: "%") }
            surfaceTint("sweep", "#FFFFFF")
        }
    }

    @ViewBuilder var pixelRows: some View {
        sliderRow(title: String(localized: "像素大小"), value: Binding(get: { studio.pixelNumber("cell", 2) }, set: { studio.setPixel("cell", $0) }), range: 0.5...12, step: 0.25, unit: "pt")
        Toggle("文字像素", isOn: Binding(get: { studio.pixelNumber("text", 0) > 0 }, set: { studio.setPixel("text", $0 ? 16 : 0) }))
        if studio.pixelNumber("text", 0) > 0 {
            sliderRow(title: String(localized: "每字格数"), value: Binding(get: { studio.pixelNumber("text", 16) < 8 ? 12 : studio.pixelNumber("text", 16) }, set: { studio.setPixel("text", $0.rounded()) }), range: 8...32, step: 1, unit: "")
        }
        sliderRow(title: String(localized: "明暗级数"), value: Binding(get: { studio.pixelNumber("levels", 8) }, set: { studio.setPixel("levels", $0.rounded()) }), range: 2...64, step: 1, unit: "")
    }

    // MARK: 一行

    /// 单位是 % 时，文件里存的是比例，range 也按比例给
    private func shown(_ range: ClosedRange<Double>, _ unit: String) -> (range: ClosedRange<Double>, k: Double) {
        unit == "%" ? (range.lowerBound * 100...range.upperBound * 100, 100) : (range, 1)
    }
    private func row(_ title: String, _ range: ClosedRange<Double>, _ step: Double, _ unit: String, get: @escaping () -> Double, set: @escaping (Double) -> Void) -> some View {
        let s = shown(range, unit)
        return sliderRow(title: title, value: Binding(get: { (get() * s.k * 100).rounded() / 100 }, set: { set(($0 * 100).rounded() / 100 / s.k) }), range: s.range, step: step, unit: unit)
    }
    func propRow(_ title: String, _ path: [String], _ fallback: Double, _ range: ClosedRange<Double>, step: Double, unit: String) -> some View {
        row(title, range, step, unit, get: { studio.number(path, fallback) }, set: { studio.setNumber(path, $0) })
    }
    func itemRow(_ title: String, _ path: [String], _ index: Int, _ defaults: [Double], _ range: ClosedRange<Double>, step: Double, unit: String) -> some View {
        row(title, range, step, unit, get: { studio.number(path, index: index, defaults) }, set: { studio.setNumber(path, index: index, $0, defaults) })
    }
    private func cutRow(_ title: String, _ key: String, _ index: Int) -> some View {
        row(title, 0...1, 1, "%", get: { studio.number(["stretch", key], index: index, [0.4, 0.6]) }, set: { studio.setCut(key, index, $0) })
    }
    private func surfaceRow(_ title: String, _ group: String, _ key: String, _ fallback: Double, _ range: ClosedRange<Double>, step: Double, unit: String) -> some View {
        row(title, range, step, unit, get: { studio.surfaceNumber(group, key, fallback) }, set: { studio.setSurface(group, key, $0) })
    }
    private func surfaceTint(_ group: String, _ fallback: String) -> some View {
        ColorRow(title: String(localized: "颜色"), hex: studio.surfaceColor(group, fallback), opacity: false) { studio.setSurfaceColor(group, $0) }
    }
    func propColor(_ title: String, _ path: [String], _ fallback: String) -> some View {
        ColorRow(title: title, hex: studio.prop(path)?.string.flatMap(SceneHex.opaque) ?? fallback, opacity: false) { if let c = SceneHex.opaque($0) { studio.setProp(path, .string(c)) } }
    }
    func flagRow(_ title: String, _ path: [String], _ fallback: Bool) -> some View {
        Toggle(title, isOn: Binding(get: { studio.prop(path)?.bool ?? fallback }, set: { studio.setProp(path, .bool($0)) }))
    }
    func word(_ path: [String], _ fallback: String) -> Binding<String> {
        Binding(get: { studio.prop(path)?.string ?? fallback }, set: { studio.setProp(path, .string($0)) })
    }
}
