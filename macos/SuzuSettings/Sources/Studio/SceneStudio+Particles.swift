import Foundation

/// 引擎里的几组现成参数，见 particle_presets.cpp
enum ParticlePreset: String, CaseIterable, Identifiable {
    case sparks, stardust, bubbles, snow, petals

    var id: String { rawValue }
    var title: String {
        switch self {
        case .sparks: String(localized: "火花")
        case .stardust: String(localized: "星屑")
        case .bubbles: String(localized: "气泡")
        case .snow: String(localized: "飘雪")
        case .petals: String(localized: "花瓣")
        }
    }
}

extension SceneDocument {
    mutating func addParticles(_ preset: ParticlePreset, name: String) -> ScenePartID? {
        let p = apply("part.add", ["kind": .number(Double(ScenePartKind.particles.rawValue)), "preset": .string(preset.rawValue)])
        if let p { set(p, "name", name) }
        return p
    }
    /// 换成一组现成的参数，名字、前后和种子不变
    mutating func usePreset(_ p: ScenePartID, _ preset: ParticlePreset) { apply("part.preset", ["part": Self.ref(p), "preset": .string(preset.rawValue)]) }
}

/// 粒子：一直冒，或者在弹出、打字、换选、翻页时喷一批
extension SceneStudio {
    func usePreset(_ preset: ParticlePreset) {
        guard let p = part, p.kind == .particles, editable else { return }
        edit { s in
            let old = s.string(p, "name")
            s.usePreset(p, preset)
            if ParticlePreset.allCases.contains(where: { $0.title == old }) { s.set(p, "name", preset.title) }     // 自己起的名字不动
        }
    }

    /// 同样的参数，换一种随机的样子
    func reseedParticles() {
        guard let p = part, p.kind == .particles, editable else { return }
        let old = number(["seed"], 1), next = Double(Int.random(in: 1...9999))
        edit { $0.set(p, "seed", next == old ? old + 1 : next) }
    }

    /// 颜色随寿命变化时带位置，随机取色时位置不起作用
    var particleStops: [RampStop] { RampStop.pair(prop(["colors"])?.items.compactMap(\.string) ?? ["#FFFFFF"], prop(["stops"])?.items.compactMap(\.double) ?? []) }
    func setParticleStops(_ stops: [RampStop]) {
        guard let p = part, editable, let next = RampStop.clean(stops), next != particleStops else { return }
        edit { s in
            s.setProp(p, ["stops"], nil)
            s.setProp(p, ["colors"], .array(next.map { .string($0.hex) }))
            if next.count > 1 { s.setProp(p, ["stops"], .numbers(next.map(\.at))) }
        }
    }
    var particleRamp: Bool {
        get { particleStops.count > 1 }
        set {
            guard newValue != particleRamp, let first = particleStops.first else { return }
            setParticleStops(newValue ? [RampStop(hex: first.hex, at: 0), RampStop(hex: SceneHex.contrast(first.hex), at: 1)] : [first])
        }
    }

    /// 用贴图时要先有图，选中后放一颗小星星，再换成自己的
    var particleShape: String {
        get { prop(["shape"])?.string ?? "dot" }
        set {
            guard let p = part, editable, newValue != particleShape else { return }
            edit { s in
                if newValue == "picture", s.prop(p, ["rows"]) == nil, s.prop(p, ["frames"]) == nil {
                    s.setProp(p, ["palette"], .fields(["a": .string("#FFFFFF")]))
                    s.setProp(p, ["rows"], .array(["..a..", ".aaa.", "aaaaa", ".aaa.", "..a.."].map(SceneJSON.string)))
                }
                s.setProp(p, ["shape"], .string(newValue))
            }
        }
    }

    func importParticlePicture(_ url: URL) {
        guard let p = part, p.kind == .particles, editable else { return }
        do {
            let art = try SpriteArt(url)
            edit { s in
                art.replace(p, in: &s)
                s.setProp(p, ["shape"], .string("picture"))
                s.setProp(p, ["colors"], nil)     // 照图片原来的颜色
                s.setProp(p, ["stops"], nil)
            }
        } catch {
            store.notice(String(localized: "贴图导入失败：\(error.localizedDescription)"), .error)
        }
    }

    /// 至少和至多，拖过另一头时推着它一起走
    func setSpan(_ key: String, _ index: Int, _ v: Double, _ defaults: [Double]) {
        guard v.isFinite else { return }
        let other = number([key], index: 1 - index, defaults)
        if index == 0 ? v <= other : v >= other { setNumber([key], index: index, v, defaults) } else { setProp([key], .numbers([v, v])) }
    }
}
