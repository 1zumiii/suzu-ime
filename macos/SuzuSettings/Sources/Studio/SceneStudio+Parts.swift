import CoreGraphics
import Foundation

/// 部件的通用属性：挂在哪、选中时的样子、动作、路线、伸缩，以及贴图、底板花样和像素化。
/// 都按路径读写场景文件，没写的由调用处给引擎的默认值
extension SceneDocument {
    private static func dig(_ node: SceneJSON?, _ path: [String]) -> SceneJSON? { path.reduce(node) { n, key in n.flatMap { $0.isObject ? $0[key] : Int(key).flatMap { i in n!.items.indices.contains(i) ? n!.items[i] : nil } } } }
    private static func path(_ p: [String]) -> SceneJSON { .array(p.map(SceneJSON.string)) }

    func prop(_ p: ScenePartID, _ path: [String]) -> SceneJSON? { Self.dig(at(p), path) }
    func prop(_ s: SceneSlot, _ path: [String]) -> SceneJSON? { Self.dig(root["slots"]?[s.rawValue], path) }
    func sceneProp(_ path: [String]) -> SceneJSON? { Self.dig(root, path) }

    /// nil 即删掉，回到默认
    mutating func setProp(_ p: ScenePartID, _ path: [String], _ v: SceneJSON?) {
        apply("part.put", ["part": Self.ref(p), "path": Self.path(path), "value": v ?? .null])
    }
    /// 改数组里的一个数
    mutating func setProp(_ p: ScenePartID, _ path: [String], index: Int, _ v: Double, defaults: [Double]) {
        apply("part.put", ["part": Self.ref(p), "path": Self.path(path), "value": .number(v), "index": .number(Double(index)), "defaults": .numbers(defaults)])
    }
    mutating func setProp(_ s: SceneSlot, _ path: [String], _ v: SceneJSON?) { apply("slot.put", slot: s, ["path": Self.path(path), "value": v ?? .null]) }
    mutating func setSceneProp(_ path: [String], _ v: SceneJSON?) { apply("scene.put", ["path": Self.path(path), "value": v ?? .null]) }
}

extension SceneStudio {
    // MARK: 部件

    func prop(_ path: [String]) -> SceneJSON? { part.flatMap { scene?.prop($0, path) } }
    func setProp(_ path: [String], _ v: SceneJSON?) {
        guard let p = part, editable, v != prop(path) else { return }
        if inState(path) { return setInState(path, v) }
        edit { $0.setProp(p, path, v) }
    }

    /// 位置的两种记法：落在锚点范围里的按比例，贴着边、按固定距离离开的按距离。光环只有比例，灯光不在这里
    enum PlaceUnit { case ratio, distance }
    /// axis 为 0 是横向、1 是纵向
    func placeUnit(_ axis: Int) -> PlaceUnit {
        guard let p = part, let s = scene, p.kind != .ring else { return .ratio }
        let at = s.number(p, "position", 0.5, index: axis)
        return s.number(p, "offset", 0, index: axis) == 0 && at > 0 && at < 1 ? .ratio : .distance
    }
    /// 比例是 0～100，距离往右往下为正
    func place(_ axis: Int, _ unit: PlaceUnit) -> Double {
        guard let p = part, let s = scene else { return 0 }
        return unit == .ratio ? (s.number(p, "position", 0.5, index: axis) * 1000).rounded() / 10 : s.number(p, "offset", 0, index: axis)
    }
    /// 联动的部件移动同样多
    func setPlace(_ axis: Int, _ unit: PlaceUnit, _ v: Double) {
        guard let p = part, editable, v.isFinite, v != place(axis, unit) else { return }
        let key = unit == .ratio ? "position" : "offset", fallback = unit == .ratio ? 0.5 : 0
        let by = unit == .ratio ? v / 100 - (scene?.number(p, key, fallback, index: axis) ?? 0) : v - place(axis, unit)
        editParts(p) { s, q in
            let next = s.number(q, key, fallback, index: axis) + by
            s.set(q, key, index: axis, (next * 1000).rounded() / 1000, defaults: [fallback, fallback])
        }
    }

    func number(_ path: [String], _ fallback: Double) -> Double { prop(path)?.double ?? fallback }
    func setNumber(_ path: [String], _ v: Double) { if v.isFinite { setProp(path, .number(v)) } }

    func number(_ path: [String], index: Int, _ defaults: [Double]) -> Double {
        let list = prop(path)?.items.compactMap(\.double) ?? []
        return list.count == defaults.count ? list[index] : defaults[index]
    }
    func setNumber(_ path: [String], index: Int, _ v: Double, _ defaults: [Double]) {
        guard let p = part, editable, v.isFinite, v != number(path, index: index, defaults) else { return }
        if inState(path) {
            var list = defaults.indices.map { number(path, index: $0, defaults) }
            list[index] = v
            return setInState(path, .numbers(list))
        }
        edit { $0.setProp(p, path, index: index, v, defaults: defaults) }
    }

    /// 挂在哪：panel、selected、item、pager、header
    var anchor: String {
        get { part.map { scene?.string($0, "anchor", "panel") ?? "panel" } ?? "panel" }
        set { if let p = part, newValue != anchor { editParts(p) { $0.setProp($1, ["anchor"], .string(newValue)) } } }
    }

    /// 中段的一头，拖过另一头时推着它一起走
    func setCut(_ key: String, _ index: Int, _ v: Double) {
        let other = number(["stretch", key], index: 1 - index, [0.4, 0.6])
        if index == 0 ? v <= other : v >= other {
            setNumber(["stretch", key], index: index, v, [0.4, 0.6])
        } else if v.isFinite {
            setProp(["stretch", key], .numbers([v, v]))
        }
    }

    /// 属性栏里能加上的通用效果，加上时给一套看得出来的初值
    var partPropAddOns: [AddOn] {
        guard let kind = part?.kind, kind != .particles else { return [] }
        func group(_ id: String, _ path: [String], _ start: KeyValuePairs<String, SceneJSON>) -> AddOn {
            AddOn(id: id, keeps: false, on: { self.prop(path) != nil }, set: { self.setProp(path, $0 ? .fields(start) : nil) })
        }
        var out: [AddOn] = []
        if anchor == "item" { out.append(group("selected_look", ["selected"], ["scale": .number(1.15), "bright": .number(1.4)])) }
        out += [group("on_appear", ["on", "appear"], ["move": .numbers([0, 8]), "opacity": .number(0), "fall": .number(0.25)]),
                group("on_select", ["on", "select"], kind == .light ? ["bright": .number(2)] : ["move": .numbers([0, -4])]),
                group("on_page", ["on", "page"], kind == .light ? ["bright": .number(1.5)] : ["scale": .number(1.2)]),
                AddOn(id: "states", keeps: false, on: { self.prop(["states"]) != nil }, set: { self.setStates(on: $0) })]
        if kind == .model || kind == .sprite {
            out += [group("route", ["route"], ["along": .string("top")]),
                    group("stretch", ["stretch"], ["axis": .string("x")])]
        }
        return out
    }

    // MARK: 贴图

    var spriteFrames: Int { max(1, prop(["frames"])?.items.count ?? 1) }

    func addSprite(_ art: SpriteArt?, name: String = "") {
        addPart(.sprite)
        guard let art, part?.kind == .sprite else { return }
        replaceSprite(art)
        if !name.isEmpty { partName = name }
    }

    func replaceSprite(_ art: SpriteArt) {
        guard let p = part, p.kind == .sprite, editable else { return }
        edit { art.replace(p, in: &$0) }
    }

    func importSprite(_ url: URL, replacing: Bool) {
        do {
            let art = try SpriteArt(url)
            if replacing { replaceSprite(art) } else { addSprite(art, name: String(url.deletingPathExtension().lastPathComponent.prefix(40))) }
        } catch {
            store.notice(String(localized: "贴图导入失败：\(error.localizedDescription)"), .error)
        }
    }

    // MARK: 底板花样

    func surfaceNumber(_ group: String, _ key: String, _ fallback: Double) -> Double { scene?.prop(slot, ["surface", group, key])?.double ?? fallback }
    func setSurface(_ group: String, _ key: String, _ v: Double) {
        guard editable, hasMaterial, v.isFinite, v != surfaceNumber(group, key, .nan) else { return }
        let s = slot
        edit { $0.setProp(s, ["surface", group, key], .number(v)) }
    }
    func surfaceColor(_ group: String, _ fallback: String) -> String { scene?.prop(slot, ["surface", group, "color"])?.string.flatMap(SceneHex.opaque) ?? fallback }
    func setSurfaceColor(_ group: String, _ hex: String) {
        guard editable, hasMaterial, let c = SceneHex.opaque(hex) else { return }
        let s = slot
        edit { $0.setProp(s, ["surface", group, "color"], .string(c)) }
    }

    // MARK: 像素化

    var pixelated: Bool {
        get { scene?.sceneProp(["pixelate"]) != nil }
        set { if newValue != pixelated { edit { $0.setSceneProp(["pixelate"], newValue ? .fields(["cell": .number(2), "levels": .number(8)]) : nil) } } }
    }
    func pixelNumber(_ key: String, _ fallback: Double) -> Double { scene?.sceneProp(["pixelate", key])?.double ?? fallback }
    func setPixel(_ key: String, _ v: Double) {
        if pixelated, v.isFinite, v != pixelNumber(key, .nan) { edit { $0.setSceneProp(["pixelate", key], .number(v)) } }
    }
}
