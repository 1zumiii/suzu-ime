import SwiftUI

/// 渐变的一个色标。hex 是 #RRGGBB，at 是位置，0～1
struct RampStop: Equatable, Sendable {
    var hex: String
    var at: Double

    static let most = 4

    /// 外观文件里的写法：#FF0000@0,#0000FF@1。写错时为空
    static func parse(_ text: String) -> [RampStop] {
        var r = SuzuRenderRamp()
        guard suzu_render_parse_ramp(text, &r) != 0 else { return [] }
        let colors = [r.colors.0, r.colors.1, r.colors.2, r.colors.3], stops = [r.stops.0, r.stops.1, r.stops.2, r.stops.3]
        return (0..<Int(r.count)).map { RampStop(hex: String(format: "#%02X%02X%02X", colors[$0].r, colors[$0].g, colors[$0].b), at: (Double(stops[$0]) * 1000).rounded() / 1000) }
    }

    static func write(_ stops: [RampStop]) -> String {
        stops.map { "\($0.hex)@\(String(format: "%g", ($0.at * 1000).rounded() / 1000))" }.joined(separator: ",")
    }

    /// 颜色统一写法，位置由小到大；有认不出的颜色时为 nil
    static func clean(_ stops: [RampStop]) -> [RampStop]? {
        var last = 0.0, out: [RampStop] = []
        for s in stops.prefix(most) {
            guard let hex = SceneHex.opaque(s.hex), s.at.isFinite else { return nil }
            last = max(last, (s.at.clamped(to: 0...1) * 1000).rounded() / 1000)
            out.append(RampStop(hex: hex, at: last))
        }
        return out.isEmpty ? nil : out
    }

    /// 场景里的颜色和位置；没写位置时均匀排开
    static func pair(_ colors: [String], _ stops: [Double]) -> [RampStop] {
        colors.enumerated().map { i, hex in
            RampStop(hex: SceneHex.opaque(hex) ?? "#FFFFFF", at: stops.count == colors.count ? stops[i] : colors.count < 2 ? 0 : Double(i) / Double(colors.count - 1))
        }
    }

    /// 在 at 处加一个色标，颜色取那里现在的样子
    static func adding(_ stops: [RampStop], at: Double) -> (stops: [RampStop], index: Int)? {
        guard stops.count > 1, stops.count < most else { return nil }
        let i = stops.firstIndex { $0.at > at } ?? stops.count
        let hex: String
        if i == 0 { hex = stops[0].hex } else if i == stops.count { hex = stops[i - 1].hex } else {
            let a = stops[i - 1], b = stops[i]
            hex = SceneHex.mix(a.hex, b.hex, (at - a.at) / max(b.at - a.at, 0.001))
        }
        var out = stops
        out.insert(RampStop(hex: hex, at: at), at: i)
        return (out, i)
    }

    /// 最宽的空当正中
    static func widestGap(_ stops: [RampStop]) -> Double {
        let gaps = zip(stops, stops.dropFirst()).map { ($1.at - $0.at, ($0.at + $1.at) / 2) }
        return gaps.max { $0.0 < $1.0 }?.1 ?? 0.5
    }
}

extension SceneHex {
    private static func bytes(_ hex: String) -> [Double] {
        let v = opaque(hex).flatMap { UInt32($0.dropFirst(), radix: 16) } ?? 0xFFFFFF
        return [v >> 16, v >> 8, v].map { Double($0 & 0xFF) }
    }

    static func mix(_ a: String, _ b: String, _ t: Double) -> String {
        let v = zip(bytes(a), bytes(b)).map { Int(($0 + ($1 - $0) * t.clamped(to: 0...1)).rounded()) }
        return String(format: "#%02X%02X%02X", v[0], v[1], v[2])
    }

    static func isDark(_ hex: String) -> Bool {
        let v = bytes(hex)
        return 0.299 * v[0] + 0.587 * v[1] + 0.114 * v[2] < 127.5
    }

    /// 与这个颜色分得出来的另一端：深色往亮走，浅色往暗走
    static func contrast(_ hex: String) -> String { mix(hex, isDark(hex) ? "#FFFFFF" : "#000000", 0.5) }

    /// 带透明度的颜色换一个不透明度，percent 为 0～100
    static func withOpacity(_ hex: String, _ percent: Double) -> String {
        let c = opaque(hex) ?? "#FFFFFF"
        return percent >= 100 ? c : c + String(format: "%02X", Int((max(0, percent) * 2.55).rounded()))
    }
    /// 换颜色，原来的不透明度不变
    static func recolor(_ hex: String, _ to: String) -> String { withOpacity(to, (alpha(hex) * 100).rounded()) }
}

extension SceneStudio {
    /// 渐变条调的是哪个元素的哪种状态，换了就放开选中的色标
    var rampOwner: String { "\(selected)|\(slot)|\(itemActive)|\(pagerDisabled)" }
}

/// 能拖色标的渐变条带。点空白处加一个色标，点色标选中它，下面改它的颜色和位置。打开时一个都不选
struct RampRows: View {
    let stops: [RampStop]
    let owner: String
    let set: ([RampStop]) -> Void
    @State private var picked: Int?
    @State private var known: Int?      // 自己增删之后该有几个，对不上就是在别处改的

    var body: some View {
        if stops.count > 1 {
            let i = picked.flatMap { stops.indices.contains($0) ? $0 : nil }
            RampStrip(stops: stops, picked: i, pick: pick, move: move, add: add)
                .onChange(of: owner) { picked = nil }
                .onChange(of: stops.count) { _, count in
                    if count != known { picked = nil }
                    known = nil
                }
            if let i {
                ColorRow(title: String(localized: "色标颜色"), hex: stops[i].hex, opacity: false) { hex in
                    var next = stops
                    next[i].hex = hex
                    set(next)
                }
                AppearanceSlider(title: String(localized: "色标位置"), binding: { Binding(get: { (stops[i].at * 100).rounded() }, set: { move(i, $0 / 100) }) },
                                 range: 0...100, step: 1, unit: "%", compact: false)
                    .id(i)
            } else {
                Text("点选色标后可修改颜色和位置").font(.callout).foregroundStyle(.secondary)
            }
            HStack(spacing: 6) {
                Spacer()
                Button("添加色标") { add(RampStop.widestGap(stops)) }.disabled(stops.count >= RampStop.most)
                Button("移除色标") {
                    guard let i else { return }
                    var next = stops
                    next.remove(at: i)
                    pick(max(0, i - 1))
                    known = next.count
                    set(next)
                }
                .disabled(i == nil || stops.count <= 2)
            }
            .controlSize(.small)
        }
    }

    private func pick(_ i: Int) {
        guard i != picked else { return }
        NumericField.commitPending()
        picked = i
    }

    /// 不越过两边的色标
    private func move(_ i: Int, _ at: Double) {
        guard stops.indices.contains(i) else { return }
        var next = stops
        next[i].at = at.clamped(to: (i > 0 ? stops[i - 1].at : 0)...(i + 1 < stops.count ? stops[i + 1].at : 1))
        if next != stops { set(next) }
    }

    private func add(_ at: Double) {
        guard let next = RampStop.adding(stops, at: at.clamped(to: 0...1)) else { return }
        pick(next.index)
        known = next.stops.count
        set(next.stops)
    }
}

private struct RampStrip: View {
    let stops: [RampStop]
    let picked: Int?
    let pick: (Int) -> Void
    let move: (Int, Double) -> Void
    let add: (Double) -> Void
    @State private var from: Double?     // 拖动开始时色标的位置
    private static let knob: CGFloat = 16

    var body: some View {
        GeometryReader { g in
            let width = max(1, g.size.width - Self.knob)
            ZStack(alignment: .leading) {
                RoundedRectangle(cornerRadius: 5)
                    .fill(LinearGradient(stops: stops.map { .init(color: Self.color($0.hex), location: $0.at) }, startPoint: .leading, endPoint: .trailing))
                    .overlay { RoundedRectangle(cornerRadius: 5).strokeBorder(.primary.opacity(0.15)) }
                    .frame(width: width, height: 14)
                    .contentShape(Rectangle())
                    .gesture(SpatialTapGesture().onEnded { add($0.location.x / width) })
                    .offset(x: Self.knob / 2)
                ForEach(stops.indices, id: \.self) { i in
                    Circle()
                        .fill(Self.color(stops[i].hex))
                        .overlay { Circle().strokeBorder(.white, lineWidth: 2) }
                        .overlay { Circle().strokeBorder(i == picked ? AnyShapeStyle(.tint) : AnyShapeStyle(.primary.opacity(0.35)), lineWidth: i == picked ? 2 : 1).padding(-1) }
                        .frame(width: Self.knob, height: Self.knob)
                        .offset(x: stops[i].at * width)
                        .zIndex(i == picked ? 1 : 0)
                        .gesture(DragGesture(minimumDistance: 0, coordinateSpace: .global).onChanged { d in
                            pick(i)
                            let start = from ?? stops[i].at
                            if from == nil { from = start }
                            if d.translation.width != 0 { move(i, start + d.translation.width / width) }
                        }.onEnded { _ in from = nil })
                        .accessibilityLabel("色标 \(i + 1)")
                        .accessibilityValue("\(Int((stops[i].at * 100).rounded()))%")
                        .accessibilityAddTraits(i == picked ? [.isButton, .isSelected] : .isButton)
                        .accessibilityAction { pick(i) }
                }
            }
            .frame(maxHeight: .infinity)
        }
        .frame(height: 22)
        .help("拖动色标调整位置，点击空白处添加色标")
    }

    private static func color(_ hex: String) -> Color { Color(nsColor: AppearanceSettings.nsColor(hex: hex, fallback: .white)) }
}
