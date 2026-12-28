import AppKit

/// 文字的填充和效果。描边、投影、内发光、内阴影整组跟随：自己写了颜色就整组用自己的
extension SceneStudio {
    /// 这个状态没有单独一份的（如偏移），用平时的那份，两个状态一起改
    func params(_ m: NodeModule) -> [NodeParam] {
        let here = m.params.compactMap(param)
        guard here.isEmpty, let node = textNode else { return here }
        return m.params.compactMap { NodeTable.text[node.id]?["normal"]?[$0] }
    }
    func isShared(_ m: NodeModule) -> Bool { !params(m).isEmpty && textNode?.state != "normal" && m.params.compactMap(param).isEmpty }

    /// 有没有这种效果，由它的颜色决定；模糊没有颜色
    private func colorParam(_ m: NodeModule) -> NodeParam? { params(m).first(where: \.isColor) }
    /// 除发光外，有颜色的效果都整组跟随
    private func isGroup(_ m: NodeModule) -> Bool { m.id != "glow" && colorParam(m) != nil }
    private static func shows(_ v: SceneJSON) -> Bool { !["", "none"].contains(v.string ?? "") }

    func effect(_ m: NodeModule) -> EffectState {
        let all = params(m)
        guard let color = colorParam(m) else { return all.contains { own($0) != nil } ? .own : .none }
        let mine = own(color)
        if mine == .string("none") { return inherits(m) ? .off : .none }
        guard Self.shows(resolved(color)) else { return .none }
        return isGroup(m) ? (mine != nil ? .own : .inherited) : all.contains { own($0) != nil } ? .own : .inherited
    }

    /// 没有自己的设置时会不会从别处跟随来
    func inherits(_ m: NodeModule) -> Bool {
        guard let from = colorParam(m)?.follow.flatMap({ NodeTable.byKey[$0] }) else { return false }
        return Self.shows(resolved(from))
    }

    /// 跟随的是哪个元素，写在效果标题旁边
    func followName(_ m: NodeModule) -> String {
        guard let node = textNode else { return "" }
        return node.id == "text" ? String(localized: "跟随默认状态") : String(localized: "跟随候选文字")
    }

    func addEffect(_ m: NodeModule) {
        set(params(m).map { p in
            if p.isColor { return (p, .string(startColor(m))) }
            switch p.id {
            case "glow_size": return (p, .number(AppearanceSettings.glowSizeDefault))
            case "glow_strength", "blur": return (p, .number(1))
            default: return (p, p.standard == .string("") ? nil : p.standard)
            }
        })
    }

    /// 移除：跟随来的要明确关掉，自己加的删干净
    func removeEffect(_ m: NodeModule) {
        let off = inherits(m), color = colorParam(m)?.key
        set(params(m).map { ($0, off && $0.key == color ? .string("none") : nil) })
    }

    func followEffect(_ m: NodeModule) { set(params(m).map { ($0, nil) }) }

    /// 刚加上时的颜色
    private func startColor(_ m: NodeModule) -> String {
        let text = SceneHex.opaque(textColor) ?? "#FFFFFF"
        switch m.id {
        case "glow": return SceneHex.isDark(text) ? "#FFFFFF" : text      // 深色字垫浅光，浅色字用自己的颜色
        case "outline": return SceneHex.isDark(text) ? "#FFFFFF" : "#000000"
        case "inner_glow": return SceneHex.contrast(text)
        default: return "#00000099"
        }
    }

    // MARK: 效果里的一项

    /// 这一组现在用的是谁的值：自己写了颜色就用自己的，否则顺着跟随关系找到写了的那一组
    private func source(_ m: NodeModule) -> [NodeParam] {
        var all = params(m)
        while let color = all.first(where: \.isColor), own(color) == nil, color.follow.flatMap({ NodeTable.byKey[$0] }) != nil {
            all = all.compactMap { $0.follow.flatMap { NodeTable.byKey[$0] } }
        }
        return all
    }

    /// name 不带效果的前缀，如 width、color
    func effectValue(_ m: NodeModule, _ name: String) -> SceneJSON {
        let id = m.params.contains(name) ? name : "\(m.id)_\(name)"
        guard let p = (isGroup(m) ? source(m) : params(m)).first(where: { $0.id == id }) else { return .null }
        return resolved(p)
    }
    func effectNumber(_ m: NodeModule, _ name: String) -> Double { effectValue(m, name).double ?? 0 }
    func effectColor(_ m: NodeModule) -> String { effectValue(m, "color").string.flatMap(SceneHex.normalize) ?? "#FFFFFF" }

    /// 还在整组跟随时先把跟随来的抄过来，没改的看上去不变
    func setEffect(_ m: NodeModule, _ name: String, _ v: SceneJSON) {
        guard v != effectValue(m, name) else { return }
        let id = m.params.contains(name) ? name : "\(m.id)_\(name)", mine = params(m)
        var changes: [(NodeParam, SceneJSON?)] = []
        if isGroup(m), let color = colorParam(m), own(color) == nil || own(color) == .string("none") {
            let from = source(m)
            changes = mine.map { p in
                let v = from.first { $0.id == p.id }.map(resolved)
                return (p, p.isColor && !(v.map(Self.shows) ?? false) ? .string(startColor(m)) : v == .string("") ? nil : v)
            }
        }
        guard let p = mine.first(where: { $0.id == id }) else { return }
        changes.append((p, v == .string("") ? nil : v))
        // 发光换了颜色，强度却还跟着别处很弱的值：看不出变化，改用自己的
        if m.id == "glow", name == "color", let s = mine.first(where: { $0.id == "glow_strength" }), own(s) == nil, number(s) < 1 { changes.append((s, .number(1))) }
        set(changes)
    }

    var strokeStops: [RampStop] { NodeTable.outline.map { RampStop.parse(effectValue($0, "ramp").string ?? "") } ?? [] }

    // MARK: 填充

    var textFill: String { param("fill").flatMap { resolved($0).string } ?? "solid" }

    func setTextFill(_ kind: String) {
        guard let fill = param("fill"), let ramp = param("fill_ramp"), kind != textFill else { return }
        var changes: [(NodeParam, SceneJSON?)] = [(fill, kind == "solid" ? nil : .string(kind))]
        if kind == "linear" || kind == "radial", own(ramp) == nil {
            let text = SceneHex.opaque(textColor) ?? "#FFFFFF"
            changes.append((ramp, .string(RampStop.write([RampStop(hex: text, at: 0), RampStop(hex: SceneHex.contrast(text), at: 1)]))))
        }
        set(changes)
    }

    var textStops: [RampStop] {
        get { param("fill_ramp").map { RampStop.parse(resolved($0).string ?? "") } ?? [] }
        set { if let p = param("fill_ramp"), let next = RampStop.clean(newValue), next.count > 1, next != textStops { set(p, .string(RampStop.write(next))) } }
    }
}
