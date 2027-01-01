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

    /// 文字的描边
    static let outline = modules.first { $0.id == "outline" }
    static let byKey: [String: NodeParam] = Dictionary(text.values.flatMap(\.values).flatMap(\.values).map { ($0.key, $0) }) { a, _ in a }
    private static let source = AppearanceCore.call("nodes", [:])
}

/// 一种效果在某个状态下的样子：没有、自己设的、从别处跟随来的、明确关掉的
enum EffectState { case none, own, inherited, off }

/// 边框用哪一种
enum BorderKind: String, CaseIterable { case line, solid, image, none }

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
        if let n = v.double, (p.least > 0 && n < p.least) || (p.standard.double == -1 && n < 0) { return nil }
        return v
    }

    /// 实际起作用的值
    func resolved(_ p: NodeParam) -> SceneJSON {
        if let v = own(p) { return v }
        let a = store.appearance
        switch p.key {      // 没设时由字体算出来的几项
        case "highlightFontWeight": return .number(a.highlightWeight)
        case "pagerGap": return .number((max(0, a.pagerSpacing + Double(CandidateStyle.pagerInset(a.resolvedPagerFont(), cell: CGFloat(a.pagerFontSize) * 12 / 14))) * 2).rounded() / 2)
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
    func set(_ p: NodeParam, _ v: SceneJSON?) { set([(p, v)]) }

    /// 几项一起改，算一步
    func set(_ changes: [(NodeParam, SceneJSON?)]) {
        let changes = changes.filter { $0.1 != own($0.0) }
        guard !changes.isEmpty else { return }
        store.updateAppearance { a in
            var styles = a.nodeStyles ?? [:]
            for (p, v) in changes where p.nested { styles[p.key] = v.flatMap { $0.double.map(NodeValue.number) ?? $0.string.map(NodeValue.text) ?? $0.bool.map(NodeValue.flag) } }
            a.nodeStyles = styles
            let plain = changes.filter { !$0.0.nested }
            if !plain.isEmpty { AppearanceCore.put(plain.map { ($0.0.key, $0.1) }, in: &a) }
            if let weight = plain.first(where: { $0.0.key == "highlightFontWeight" }) { a.boldHighlight = (weight.1?.double ?? 0) >= 600 }
        }
    }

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
        case "arrow": pagerDisabled ? disabledPagerColor ?? color(\.pagerColorHex) : color(\.pagerColorHex)
        default: color(itemActive ? \.highlightTextColorHex : \.textColorHex)
        }
    }
    private var markerNow: String { sceneActive ? markerColor : ownColor(\.markerColorHex) ?? color(\.commentColorHex) }

    /// 不能翻时单独设的颜色。和 ownColor 一样，用场景自己的配色时不起作用
    private var disabledPagerColor: String? { sceneColorsOnly ? nil : param("color").flatMap { own($0)?.string } }

    /// 先接管场景的配色，否则画的时候不看这个颜色
    private func setDisabledPagerColor(_ hex: String) {
        guard hex != disabledPagerColor else { return }
        let adopted = sceneOwnColors
        store.updateAppearance { a in
            Self.adopt(adopted, in: &a)
            a.nodeStyles = (a.nodeStyles ?? [:]).merging([Self.disabledPagerKey: .text(hex)]) { $1 }
        }
    }

    func setTextColor(_ hex: String) {
        switch textNode?.id {
        case "label": itemActive ? setOwnColor(\.highlightLabelColorHex, hex, shown: textColor) : setColor(\.labelColorHex, hex)
        case "comment": itemActive ? setOwnColor(\.highlightCommentColorHex, hex, shown: textColor) : setColor(\.commentColorHex, hex)
        case "marker":
            if itemActive { setOwnColor(\.highlightMarkerColorHex, hex, shown: textColor) }
            else if sceneActive { setMarkerColor(hex) } else { setOwnColor(\.markerColorHex, hex, shown: textColor) }
        case "arrow": pagerDisabled ? setDisabledPagerColor(hex) : setColor(\.pagerColorHex, hex)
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

    // MARK: 底板的效果

    /// 选中的底板已经有的效果，和还能加的
    var boxEffects: [String] { hasMaterial ? scene!.effects(slot) : [] }
    var boxEffectsToAdd: [String] {
        guard hasMaterial else { return [] }
        let all = ["glow", "texture", "reflect", "outline", "shadow", "scanlines", "noise", "sweep"] + (slot == .base ? [] : ["glass"]) + (canLift ? ["lift"] : [])     // 渐变是“填充”的一种
        return all.filter { !boxEffects.contains($0) }
    }
    func setBoxEffect(_ name: String, _ on: Bool) {
        guard hasMaterial, editable, boxEffects.contains(name) != on else { return }
        let s = slot
        edit { $0.setEffect(s, name, on) }
    }

    static func effectTitle(_ id: String, text: Bool = false) -> String {
        switch id {
        case "glow": text ? String(localized: "外发光") : String(localized: "发光")
        case "ring_glow": String(localized: "外发光")
        case "inner_glow": String(localized: "内发光")
        case "inner_shadow": String(localized: "内阴影")
        case "blur": String(localized: "模糊")
        case "gradient": String(localized: "渐变")
        case "sheen": String(localized: "玻璃高光")
        case "texture": String(localized: "纹理")
        case "reflect": String(localized: "反光")
        case "outline": String(localized: "描边")
        case "shadow": String(localized: "投影")
        case "glass": String(localized: "玻璃覆层")
        case "emphasis": String(localized: "强调效果")
        case "tremble": String(localized: "震颤")
        case "bloom": String(localized: "泛光")
        case "contact": String(localized: "接触阴影")
        case "environment": String(localized: "环境反射")
        case "turn": String(localized: "旋转动画")
        case "refract": String(localized: "透光材质")
        case "react": String(localized: "旋转过渡")
        case "soft_shadow": String(localized: "柔和阴影")
        case "trail": String(localized: "拖尾")
        case "breathe": String(localized: "呼吸")
        case "sway": String(localized: "摆动")
        case "light": String(localized: "内置光源")
        case "scanlines": String(localized: "扫描线")
        case "noise": String(localized: "噪点")
        case "sweep": String(localized: "扫光")
        case "pixelate": String(localized: "像素化")
        case "hdr": String(localized: "高动态范围")
        case "selected_look": String(localized: "选中样式")
        case "on_appear": String(localized: "出现动画")
        case "on_select": String(localized: "切换动画")
        case "on_page": String(localized: "翻页动画")
        case "states": String(localized: "状态机")
        case "route": String(localized: "路径动画")
        case "stretch": String(localized: "伸缩")
        case "scroll": String(localized: "自动滚动")
        case "tint": String(localized: "颜色叠加")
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
        let height = max(a.itemHeight, a.highlightHeight ?? 0) + (a.panelPaddingTop ?? a.panelPaddingY) + (a.panelPaddingBottom ?? a.panelPaddingY) + (side(0) + side(2)) * k
        return (0..<4).allSatisfy { side($0) == 0 } ? 0 : min(40, height.rounded() / 2)
    }
    /// 现在用的是哪一种边框
    var borderInUse: BorderKind {
        if sceneActive, hasBoard(.base) { return .solid }
        if store.appearance.decorationsEnabled, !store.appearance.frameImage.isEmpty { return .image }
        return hasLine ? .line : .none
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
