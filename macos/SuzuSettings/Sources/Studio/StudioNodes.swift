import AppKit

/// 候选框里一种文字在一种状态下的一个属性
struct NodeParam: Sendable {
    let id: String          // 在模块里的名字，如 glow_size
    let key: String         // 外观文件里的键
    let kind: String
    let range: ClosedRange<Double>
    let least: Double       // 小于它等于没设，0 表示没有这个规矩
    let standard: SceneJSON
    let nested: Bool        // 收在 nodeStyles 里
    let follow: String?     // 没设时跟随哪个键
    let step: Double
    let unit: String
    var isColor: Bool { kind.hasSuffix("color") }
}

struct NodeModule: Sendable {
    enum Tier: String { case basic, type, extra }
    let id: String
    let tier: Tier
    let params: [String]
}

/// 节点和属性表，取自核心（core/render/src/appearance/nodes.cpp）。新增一种效果在那里登记，这里不另写
enum NodeTable {
    static let modules: [NodeModule] = (source?["modules"]?.items ?? []).compactMap { m in
        guard let id = m["id"]?.string, let tier = m["tier"]?.string.flatMap(NodeModule.Tier.init) else { return nil }
        return NodeModule(id: id, tier: tier, params: m["params"]?.items.compactMap { $0["id"]?.string } ?? [])
    }

    /// 节点、状态、属性名
    static let text: [String: [String: [String: NodeParam]]] = {
        let looks = (source?["modules"]?.items ?? []).flatMap { $0["params"]?.items ?? [] }
        let nodes = (source?["nodes"]?.items ?? []).filter { $0["type"]?.string == "text" }
        func each(_ body: (_ node: String, _ state: String, _ id: String, SceneJSON) -> Void) {
            for n in nodes {
                for state in n["states"]?.items.compactMap(\.string) ?? [] {
                    for f in n[state]?.fields ?? [] { body(n["id"]?.string ?? "", state, f.key, f.value) }
                }
            }
        }
        var names: [String: String] = [:]     // 共享的键换成外观文件里的键
        each { _, _, _, v in if let k = v["key"]?.string, let mac = v["mac"]?.string { names[k] = mac } }
        var out: [String: [String: [String: NodeParam]]] = [:]
        each { node, state, id, v in
            guard let key = v["mac"]?.string else { return }
            let look = looks.first { $0["id"]?.string == id }, least = v["least"]?.double ?? 0
            let low = v["min"]?.double ?? 0, high = v["max"]?.double ?? 0
            // -1 和 0 这类“没设”的记号不算在能拖的范围里
            let from = least > 0 ? least : v["default"]?.double == -1 ? 0 : low
            out[node, default: [:]][state, default: [:]][id] = NodeParam(
                id: id, key: key, kind: v["kind"]?.string ?? "", range: from...max(from, high), least: least, standard: v["default"] ?? .null,
                nested: v["nested"]?.bool ?? false, follow: v["follow"]?.string.flatMap { names[$0] },
                step: look?["step"]?.double ?? 1, unit: look?["unit"]?.string ?? "")
        }
        return out
    }()

    static let byKey: [String: NodeParam] = Dictionary(text.values.flatMap(\.values).flatMap(\.values).map { ($0.key, $0) }) { a, _ in a }
    private static let source = AppearanceCore.call("nodes", [:])
}

/// 一种效果在某个状态下的样子：没有、自己设的、从别处跟随来的、明确关掉的
enum EffectState { case none, own, inherited, off }

/// 边框用哪一种
enum BorderKind: String, CaseIterable { case line, solid, image }

extension SceneStudio {
    // MARK: 状态

    /// 选中的元素对应哪一种文字、哪个状态
    var textNode: (id: String, state: String)? {
        switch selected {
        case .text, .highlightText: ("text", itemState)
        case .label: ("label", itemState)
        case .comment: ("comment", itemState)
        case .marker: ("marker", itemState)
        case .pager: ("arrow", pagerDisabled ? "disabled" : "normal")
        default: nil
        }
    }
    private var itemState: String { itemActive ? "selected" : "normal" }

    /// 候选词看哪个状态。底板和文字在两个状态下是两个元素，跟着换
    func setItemActive(_ on: Bool) {
        itemActive = on
        switch selected {
        case .card, .highlight: select(on ? .highlight : .card)
        case .text, .highlightText: select(on ? .highlightText : .text)
        default: break
        }
    }

    // MARK: 取值

    func param(_ id: String) -> NodeParam? { textNode.flatMap { NodeTable.text[$0.id]?[$0.state]?[id] } }

    /// 自己设的值，没设时为 nil
    func own(_ p: NodeParam) -> SceneJSON? {
        let all = appearanceJSON
        // 标记的上下偏移一直写在文件里，0 等于没设
        if p.key == "badgeOffsetY", all[p.key]?.double == 0 { return nil }
        guard let v = p.nested ? all["nodeStyles"]?[p.key] : all[p.key], v != .null, v != .string("") else { return nil }
        if let n = v.double, n < p.least || (p.standard.double == -1 && n < 0) { return nil }
        return v
    }

    /// 实际起作用的值
    func resolved(_ p: NodeParam) -> SceneJSON {
        if let v = own(p) { return v }
        let a = store.appearance
        switch p.key {      // 没设时由字体算出来的几项
        case "highlightFontWeight": return .number(a.highlightWeight)
        case "labelSpacing": return .number((CandidateStyle.space(a.resolvedLabelFont()) * 2).rounded() / 2)
        case "commentSpacing": return .number((CandidateStyle.space(a.resolvedCommentFont()) * 2).rounded() / 2)
        default: break
        }
        if let next = p.follow.flatMap({ NodeTable.byKey[$0] }) { return resolved(next) }
        if p.id == "glow_size" { return .number(AppearanceSettings.glowSizeDefault) }
        if p.id == "glow_strength" { return .number(1) }
        return p.standard
    }

    func number(_ p: NodeParam) -> Double { resolved(p).double ?? 0 }

    /// nil 是不单独设
    func set(_ p: NodeParam, _ v: SceneJSON?) {
        guard v != own(p) else { return }
        store.updateAppearance { a in
            var styles = a.nodeStyles ?? [:]
            if p.nested { styles[p.key] = v.flatMap { $0.double.map(NodeValue.number) ?? $0.string.map(NodeValue.text) } }
            a.nodeStyles = styles
            if !p.nested { AppearanceCore.put([(p.key, v)], in: &a) }
            if p.key == "highlightFontWeight" { a.boldHighlight = (v?.double ?? 0) >= 600 }
        }
    }

    // MARK: 文字的效果

    /// 这个状态没有单独一份的（如偏移），用平时的那份，两个状态一起改
    func params(_ m: NodeModule) -> [NodeParam] {
        let here = m.params.compactMap(param)
        guard here.isEmpty, let node = textNode else { return here }
        return m.params.compactMap { NodeTable.text[node.id]?["normal"]?[$0] }
    }
    func isShared(_ m: NodeModule) -> Bool { !params(m).isEmpty && textNode?.state != "normal" && m.params.compactMap(param).isEmpty }

    func effect(_ m: NodeModule) -> EffectState {
        let all = params(m)
        guard let first = all.first else { return .none }
        if own(first) == .string("none") { return .off }
        guard first.isColor else { return all.contains { own($0) != nil } ? .own : .none }
        let color = resolved(first).string ?? ""
        if color.isEmpty || color == "none" { return .none }
        return all.contains { own($0) != nil } ? .own : .inherited
    }

    /// 没有自己的设置时会不会从别处跟随来
    func inherits(_ m: NodeModule) -> Bool {
        guard let from = params(m).first?.follow.flatMap({ NodeTable.byKey[$0] }), from.isColor else { return false }
        let color = resolved(from).string ?? ""
        return !color.isEmpty && color != "none"
    }

    /// 跟随的是哪个元素，写在效果标题旁边
    func followName(_ m: NodeModule) -> String {
        guard let node = textNode else { return "" }
        return node.id == "text" ? String(localized: "跟随默认状态") : String(localized: "跟随候选文字")
    }

    func addEffect(_ m: NodeModule) {
        for (i, p) in params(m).enumerated() {
            if !p.isColor { set(p, .number(p.id.hasPrefix("offset") ? 0 : i == 1 ? AppearanceSettings.glowSizeDefault : 1)) }
            else { set(p, .string(Self.glowStart(textColor))) }
        }
    }

    /// 移除：跟随来的要明确关掉，自己加的删干净
    func removeEffect(_ m: NodeModule) {
        let all = params(m)
        for p in all { set(p, nil) }
        if inherits(m), let first = all.first { set(first, .string("none")) }
    }

    func followEffect(_ m: NodeModule) { for p in params(m) { set(p, nil) } }

    /// 序号、注释、标记和箭头正在看哪种状态，含义同 CanvasRegion.state
    var nodeState: Bool? {
        get {
            switch selected {
            case .label, .comment, .marker: itemActive
            case .pager: pagerDisabled
            default: nil
            }
        }
        set {
            guard let newValue, newValue != nodeState else { return }
            if selected == .pager { pagerDisabled = newValue } else if nodeState != nil { itemActive = newValue }
        }
    }

    /// 这种文字现在的颜色
    var textColor: String {
        switch textNode?.id {
        case "label": itemActive ? ownColor(\.highlightLabelColorHex) ?? color(\.highlightTextColorHex) : color(\.labelColorHex)
        case "comment": itemActive ? ownColor(\.highlightCommentColorHex) ?? color(\.highlightTextColorHex) : color(\.commentColorHex)
        case "marker": itemActive ? ownColor(\.highlightMarkerColorHex) ?? color(\.highlightTextColorHex) : markerNow
        case "arrow": pagerDisabled ? param("color").flatMap { own($0)?.string } ?? color(\.pagerColorHex) : color(\.pagerColorHex)
        default: color(itemActive ? \.highlightTextColorHex : \.textColorHex)
        }
    }
    private var markerNow: String { sceneActive ? markerColor : ownColor(\.markerColorHex) ?? color(\.commentColorHex) }

    func setTextColor(_ hex: String) {
        switch textNode?.id {
        case "label": itemActive ? setOwnColor(\.highlightLabelColorHex, hex, shown: textColor) : setColor(\.labelColorHex, hex)
        case "comment": itemActive ? setOwnColor(\.highlightCommentColorHex, hex, shown: textColor) : setColor(\.commentColorHex, hex)
        case "marker":
            if itemActive { setOwnColor(\.highlightMarkerColorHex, hex, shown: textColor) }
            else if sceneActive { setMarkerColor(hex) } else { setOwnColor(\.markerColorHex, hex, shown: textColor) }
        case "arrow": pagerDisabled ? param("color").map { set($0, .string(hex)) } ?? () : setColor(\.pagerColorHex, hex)
        default: setColor(itemActive ? \.highlightTextColorHex : \.textColorHex, hex)
        }
    }

    /// 颜色是否跟随同状态的候选文字。不能跟随的（候选文字、箭头，默认状态的标记）为 nil
    var colorFollowsText: Bool? {
        switch textNode?.id {
        case "label": itemActive ? ownColor(\.highlightLabelColorHex) == nil : !sceneColorsOnly && store.appearance.followsText(.label)
        case "comment": itemActive ? ownColor(\.highlightCommentColorHex) == nil : !sceneColorsOnly && store.appearance.followsText(.comment)
        case "marker": itemActive ? ownColor(\.highlightMarkerColorHex) == nil : nil
        default: nil
        }
    }
    private var sceneColorsOnly: Bool { ownsColors && !store.appearance.sceneCustomColors }

    /// 关掉时，默认状态回到原来单独的颜色，选中状态留着现在的颜色
    func setColorFollowsText(_ on: Bool) {
        guard let id = textNode?.id, let now = colorFollowsText, now != on else { return }
        let adopted = sceneOwnColors, active = itemActive, shown = textColor
        store.updateAppearance { a in
            Self.adopt(adopted, in: &a)
            switch id {
            case "label": if active { a.highlightLabelColorHex = on ? nil : shown } else { a.setFollowsText(.label, on) }
            case "comment": if active { a.highlightCommentColorHex = on ? nil : shown } else { a.setFollowsText(.comment, on) }
            default: a.highlightMarkerColorHex = on ? nil : shown
            }
        }
    }

    /// 刚加上发光时的颜色：深色字垫浅光，浅色字用自己的颜色
    private static func glowStart(_ text: String) -> String {
        guard let c = AppearanceSettings.nsColor(hex: text, fallback: .white).usingColorSpace(.sRGB) else { return "#FFFFFF" }
        return 0.299 * c.redComponent + 0.587 * c.greenComponent + 0.114 * c.blueComponent < 0.5 ? "#FFFFFF" : SceneHex.opaque(text) ?? "#FFFFFF"
    }

    // MARK: 底板的效果

    /// 选中的底板已经有的效果，和还能加的
    var boxEffects: [String] { hasMaterial ? scene!.effects(slot) : [] }
    var boxEffectsToAdd: [String] {
        guard hasMaterial else { return [] }
        let all = ["glow", "gradient", "texture", "reflect", "outline", "shadow"] + (slot == .base ? [] : ["glass"]) + (canLift ? ["lift"] : [])
        return all.filter { !boxEffects.contains($0) && ($0 != "gradient" || canGradient) }
    }
    func setBoxEffect(_ name: String, _ on: Bool) {
        guard hasMaterial, editable, boxEffects.contains(name) != on else { return }
        let s = slot
        edit { $0.setEffect(s, name, on) }
    }

    static func effectTitle(_ id: String) -> String {
        switch id {
        case "glow": String(localized: "发光")
        case "offset": String(localized: "偏移")
        case "gradient": String(localized: "渐变")
        case "texture": String(localized: "纹理")
        case "reflect": String(localized: "反光")
        case "outline": String(localized: "描边")
        case "shadow": String(localized: "投影")
        case "glass": String(localized: "玻璃覆层")
        default: String(localized: "抬升")
        }
    }

    // MARK: 边框

    /// 实体边框一条边的粗细，上、右、下、左
    func side(_ i: Int) -> Double { scene?.side(i) ?? 0 }
    func setSide(_ i: Int, _ v: Double) { if editable, hasBoard(.base), v != side(i) { edit { $0.setSide(i, v) } } }

    /// 描边方式：inside 内部、center 居中、outside 外部
    var frameAlign: String {
        get { scene?.frameAlign ?? "inside" }
        set { if editable, hasBoard(.base), newValue != frameAlign { edit { $0.setFrameAlign(newValue) } } }
    }
    var outlineAlign: String {
        get { hasMaterial ? scene!.outlineAlign(slot) : "inside" }
        set { if hasMaterial, editable, newValue != outlineAlign { let s = slot; edit { $0.setOutlineAlign(s, newValue) } } }
    }

    /// 边框外沿的圆角或切角。没设时显示自动算出来的
    var frameCorner: Double {
        get { min(scene?.frameCorner ?? min(store.appearance.cornerRadius, (0..<4).map(side).max()! / 2), frameCornerMost) }
        set { if editable, hasBoard(.base), newValue != frameCorner { edit { $0.setFrameCorner(newValue) } } }
    }
    /// 最大到边框高度的一半
    var frameCornerMost: Double {
        let a = store.appearance, k = frameAlign == "outside" ? 1.0 : frameAlign == "center" ? 0.5 : 0
        let height = a.itemHeight + (a.panelPaddingTop ?? a.panelPaddingY) + (a.panelPaddingBottom ?? a.panelPaddingY) + (side(0) + side(2)) * k
        return (0..<4).allSatisfy { side($0) == 0 } ? 0 : min(40, height.rounded() / 2)
    }
    /// 现在用的是哪一种边框
    var borderInUse: BorderKind {
        if sceneActive, hasBoard(.base) { return .solid }
        return store.appearance.decorationsEnabled && !store.appearance.frameImage.isEmpty ? .image : .line
    }

    /// 用边框的材质填满候选之间的缝
    var frameFills: Bool {
        get { scene?.frameFills ?? false }
        set { if editable, hasBoard(.base), newValue != frameFills { edit { $0.setFrameFills(newValue) } } }
    }

    /// 右边框加宽，把翻页箭头包进去
    var frameHoldsPager: Bool {
        get { scene?.frameHoldsPager ?? false }
        set { if editable, hasBoard(.base), newValue != frameHoldsPager { edit { $0.setFrameHoldsPager(newValue) } } }
    }

    /// 实体边框在画布上占的地方，用来点选。包住箭头的那一段里箭头可以单独点到，所以只算到设定的粗细
    func frameBars(in box: CGSize) -> [CGRect] {
        guard sceneActive, hasBoard(.base) else { return [] }
        let k = frameAlign == "outside" ? 1.0 : frameAlign == "center" ? 0.5 : 0
        let out = (0..<4).map { side($0) * k }, into = (0..<4).map { min(side($0) * (1 - k), box.height / 4) }
        let x = -out[3], y = -out[0], across = box.width + out[1] + out[3], down = box.height + out[0] + out[2]
        return [CGRect(x: x, y: y, width: across, height: out[0] + into[0]), CGRect(x: box.width - into[1], y: y, width: out[1] + into[1], height: down),
                CGRect(x: x, y: box.height - into[2], width: across, height: out[2] + into[2]), CGRect(x: x, y: y, width: out[3] + into[3], height: down)]
            .filter { $0.width > 0 && $0.height > 0 }
    }
}
