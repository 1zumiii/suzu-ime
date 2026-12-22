import Foundation

/// 场景里的部件种类，数值与 suzu::render::ScenePartKind 相同
enum ScenePartKind: Int32, CaseIterable, Sendable {
    case light = 1, model, ring, halo

    var key: String {
        switch self { case .light: "lights"; case .model: "models"; case .ring: "rings"; case .halo: "halos" }
    }
    var title: String {
        switch self {
        case .light: String(localized: "灯光")
        case .model: String(localized: "模型")
        case .ring: String(localized: "光环")
        case .halo: String(localized: "光晕")
        }
    }
    /// 每种最多几个，与引擎 scene_theme.cpp 相同
    var limit: Int { self == .light ? 4 : 8 }
}

/// 场景里的一个部件：种类和它在主题文件对应列表里的序号
struct ScenePartID: Hashable, Sendable { var kind: ScenePartKind; var index: Int }

/// 场景里的底板、选中框等，值是 slots 里的键
enum SceneSlot: String, CaseIterable, Sendable { case panel, item, header, selected }

/// 空白场景从普通样式接过来的描边和阴影，让它和原来的候选框看上去一样
struct BlankLook { var border = 0.0, borderColor = "", shadow = true, highlightShadow = false }

/// 一份正在编辑的场景主题（格式见 core/render/themes/README.md）。只改动到的键，其余内容和顺序照旧；
/// 内置场景和别人的场景不改，先用 fork 另存一份自己的。规则与 Windows 的 SceneDocument 相同
struct SceneDocument: Sendable {
    let id: String
    private(set) var root: SceneJSON { didSet { cachedText = nil } }
    private var cachedText: String?

    private init(id: String, root: SceneJSON, text: String? = nil) {
        self.id = id
        self.root = root
        cachedText = text
    }

    /// 内容不是有效的主题结构时返回 nil。数值是否越界由引擎检查
    init?(id: String, text: String) {
        guard let root = SceneJSON.parse(text), root.isObject else { return nil }
        for kind in ScenePartKind.allCases {
            guard let list = root[kind.key], list != .null else { continue }
            guard case .array(let a) = list, a.allSatisfy(\.isObject) else { return nil }
        }
        self.init(id: id, root: root, text: text)
    }

    var text: String { cachedText ?? root.text(indented: true) }
    /// 改完后把文字存下来，免得每次读都重新生成
    mutating func seal() { cachedText = text }
    var data: Data { Data(text.utf8) }

    var name: String {
        get { root["name"]?.string.flatMap { $0.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty ? nil : $0 } ?? id }
        set { root["name"] = .string(newValue) }
    }

    // MARK: 自己的与别人的

    private static func ownBase(_ id: String) -> String? {
        id.wholeMatch(of: /my-(.+)-[0-9a-f]{6}/).map { String($0.1) }
    }

    /// 在设置页里改出来的，可以直接改
    var isOwn: Bool { Self.ownBase(id) != nil }
    /// 由哪个场景改来；不是改来的就是它自己
    var baseID: String { Self.ownBase(id) ?? id }

    /// 另存一份自己的，名称不与已有的重复
    func fork(taken: [String]) -> SceneDocument { copy(first: name + "（我的）", gap: "", taken: taken) }
    /// 从外观包装进来的一份，沿用原来的名称，重名时加序号
    func duplicate(taken: [String]) -> SceneDocument { copy(first: name, gap: " ", taken: taken) }

    private func copy(first: String, gap: String, taken: [String]) -> SceneDocument {
        var name = first, n = 2
        while taken.contains(name) { name = "\(first)\(gap)\(n)"; n += 1 }
        let suffix = UUID().uuidString.replacingOccurrences(of: "-", with: "").lowercased().prefix(6)
        var out = SceneDocument(id: "my-\(baseID.prefix(160))-\(suffix)", root: root)
        out.name = name
        return out
    }

    /// 比较两份场景是否只差名称用；排版不同也算相同
    var textWithoutName: String {
        var copy = root
        copy["name"] = nil
        return copy.text(indented: false)
    }

    /// 用到的模型文件名，不重复
    var modelFiles: [String] {
        var seen = Set<String>()
        return root[ScenePartKind.model.key]?.items.compactMap { $0["file"]?.string }
            .filter { !$0.isEmpty && seen.insert($0.lowercased()).inserted } ?? []
    }

    // MARK: 部件

    /// 全部部件，含隐藏的
    var parts: [ScenePartID] {
        ScenePartKind.allCases.flatMap { k in (root[k.key]?.items ?? []).indices.map { ScenePartID(kind: k, index: $0) } }
    }

    private func at(_ p: ScenePartID) -> SceneJSON? {
        let list = root[p.kind.key]?.items ?? []
        return list.indices.contains(p.index) ? list[p.index] : nil
    }

    private mutating func update(_ p: ScenePartID, _ change: (inout SceneJSON) -> Void) {
        guard var list = root[p.kind.key]?.items, list.indices.contains(p.index) else { return }
        change(&list[p.index])
        root[p.kind.key] = .array(list)
    }

    private mutating func append(_ kind: ScenePartKind, _ part: SceneJSON) -> ScenePartID {
        let list = (root[kind.key]?.items ?? []) + [part]
        root[kind.key] = .array(list)
        return ScenePartID(kind: kind, index: list.count - 1)
    }

    /// 新增一个灯光、光环或光晕，给一套在任何场景里都看得出来的默认值
    mutating func add(_ kind: ScenePartKind) -> ScenePartID? {
        switch kind {
        case .light: append(kind, .fields(["position": .numbers([0.5, -0.4, 60]), "size": .numbers([60, 0]), "color": .string("#FFE2B0"),
                                           "intensity": .number(0.8)]))
        case .ring: append(kind, .fields(["position": .numbers([0.5, 0.5]), "size": .numbers([1.15, 2.2]), "tilt": .number(-2),
                                          "width": .number(1.5), "color": .string("#E5C687"), "opacity": .numbers([0.5, 0.9])]))
        case .halo: append(kind, .fields(["position": .numbers([0.5, 0.5]), "size": .numbers([1.3, 2.2]), "color": .string("#9D8ED1"),
                                          "opacity": .number(0.5)]))
        case .model: nil
        }
    }

    /// 新增一个模型，悬在上边正中，慢慢自转
    mutating func addModel(file: String, name: String) -> ScenePartID {
        var o = SceneJSON.fields(["file": .string(file), "position": .numbers([0.5, 0]), "offset": .numbers([0, -12]), "size": .number(36),
                                  "rotation": .numbers([12, 0, 0]), "spin": .numbers([0, 40, 0])])
        if !name.isEmpty { o["name"] = .string(name) }
        return append(.model, o)
    }

    /// 复制一个，往右错开一点，免得和原来的完全重合
    mutating func duplicatePart(_ part: ScenePartID) -> ScenePartID? {
        guard let source = at(part) else { return nil }
        let added = append(part.kind, source)
        let name = string(part, "name").trimmingCharacters(in: .whitespacesAndNewlines)
        if !name.isEmpty { set(added, "name", name + String(localized: " 副本")) }
        if part.kind == .model || (part.kind == .halo && has(part, "diameter")) {
            set(added, "offset", index: 0, Self.distance(number(added, "offset", 0, index: 0) + 14), defaults: [0, 0])
        } else if part.kind == .light {
            set(added, "position", index: 0, Self.ratio(number(added, "position", 0.5, index: 0) + 0.06, -4, 5), defaults: [0.5, 0, 60])
        } else {
            set(added, "position", index: 0, Self.ratio(number(added, "position", 0.5, index: 0) + 0.03, -1, 2), defaults: [0.5, 0.5])
        }
        return added
    }

    mutating func delete(_ part: ScenePartID) {
        guard at(part) != nil, var list = root[part.kind.key]?.items else { return }
        list.remove(at: part.index)
        root[part.kind.key] = .array(list)
    }

    /// 主题里起的名字；没有就按种类和序号叫，例如“灯光 2”
    func name(of part: ScenePartID) -> String {
        let name = string(part, "name").trimmingCharacters(in: .whitespacesAndNewlines)
        if !name.isEmpty { return name }
        return (root[part.kind.key]?.items.count ?? 0) > 1 ? "\(part.kind.title) \(part.index + 1)" : part.kind.title
    }

    func has(_ p: ScenePartID, _ key: String) -> Bool { at(p)?[key].map { $0 != .null } ?? false }
    func string(_ p: ScenePartID, _ key: String, _ fallback: String = "") -> String { at(p)?[key]?.string ?? fallback }
    func flag(_ p: ScenePartID, _ key: String) -> Bool { at(p)?[key]?.bool ?? false }
    /// 一个数，或数组里的第 index 个
    func number(_ p: ScenePartID, _ key: String, _ fallback: Double, index: Int? = nil) -> Double {
        let node = at(p)?[key]
        guard let index else { return node?.double ?? fallback }
        let list = node?.items ?? []
        return list.indices.contains(index) ? list[index].double ?? fallback : fallback
    }

    mutating func set(_ p: ScenePartID, _ key: String, _ value: String) { update(p) { $0[key] = .string(value) } }
    mutating func set(_ p: ScenePartID, _ key: String, _ value: Double) { update(p) { $0[key] = .number(value) } }
    mutating func set(_ p: ScenePartID, _ key: String, _ values: [Double]) { update(p) { $0[key] = .numbers(values) } }
    mutating func set(_ p: ScenePartID, _ key: String, flag: Bool) { update(p) { $0[key] = flag ? .bool(true) : nil } }
    mutating func remove(_ p: ScenePartID, _ key: String) { update(p) { $0[key] = nil } }
    /// 改数组里的一个数；原来没有这个键时，其余的取 defaults
    mutating func set(_ p: ScenePartID, _ key: String, index: Int, _ value: Double, defaults: [Double]) {
        set(p, key, defaults.enumerated().map { $0 == index ? value : number(p, key, $1, index: $0) })
    }

    func isHidden(_ p: ScenePartID) -> Bool { flag(p, "hidden") }

    /// 把部件的中心移到 (x, y)：相对它所跟随的矩形左上角，w、h 是矩形大小，y 向下，单位都是 pt。
    /// 模型和光晕在矩形外时贴着最近的边、按固定距离离开，候选框变长变短都不会走样；在矩形里按比例。靠近正中时吸附过去
    mutating func move(_ part: ScenePartID, x: Double, y: Double, w: Double, h: Double) {
        guard w > 0, h > 0 else { return }
        let snap = 3.0
        let x = abs(x - w / 2) < snap ? w / 2 : x, y = abs(y - h / 2) < snap ? h / 2 : y
        switch part.kind {
        case .light:
            set(part, "position", [Self.ratio(x / w, -4, 5), Self.ratio(y / h, -4, 5), number(part, "position", 60, index: 2)])
        case .ring:
            set(part, "position", [Self.ratio(x / w, -1, 2), Self.ratio(y / h, -1, 2)])
        case .model, .halo:
            let u = Self.ratio(x / w, 0, 1), v = Self.ratio(y / h, 0, 1)
            set(part, "position", [u, v])
            let dx = u > 0 && u < 1 ? 0 : Self.distance(x - u * w), dy = v > 0 && v < 1 ? 0 : Self.distance(y - v * h)
            if dx == 0, dy == 0 { remove(part, "offset") } else { set(part, "offset", [dx, dy]) }
        }
    }

    /// 和它完全重合、看起来是一体的其他部件：同一条轨道上的线、刻度和流星，或者模型和它身后的光晕。
    /// 调整大小、位置时应当一起动
    func linked(_ part: ScenePartID) -> [ScenePartID] {
        guard part.kind != .light else { return [] }
        let ring = part.kind == .ring
        struct Key: Equatable { var anchor: String; var values: [Double] }
        func key(_ p: ScenePartID) -> Key {
            let position = [number(p, "position", 0.5, index: 0), number(p, "position", 0.5, index: 1)]
            return Key(anchor: string(p, "anchor", "panel"), values: position + (ring
                ? [number(p, "size", 1, index: 0), number(p, "size", 1, index: 1), number(p, "tilt", 0)]
                : [number(p, "offset", 0, index: 0), number(p, "offset", 0, index: 1)]))
        }
        let mine = key(part)
        let same = parts.filter { (ring ? $0.kind == .ring : $0.kind == .model || $0.kind == .halo) && key($0) == mine }
        // 几个光晕碰巧同心不算一体，要有模型
        if !ring, !same.contains(where: { $0.kind == .model }) { return [] }
        return same.filter { $0 != part }
    }

    /// 光环只画出一部分：几段弧、流星或刻度。整圈的线更显眼，点选时排在前面
    func isSparse(_ p: ScenePartID) -> Bool {
        p.kind == .ring && (number(p, "ticks", 0) > 0 || number(p, "arc", 360) < 360 || flag(p, "trail"))
    }

    private static func ratio(_ v: Double, _ lo: Double, _ hi: Double) -> Double { (v.clamped(to: lo...hi) * 10000).rounded() / 10000 }
    private static func distance(_ v: Double) -> Double { (v.clamped(to: -200...200) * 10).rounded() / 10 }

    // MARK: 空白场景

    /// 一份只有原版候选框的场景：颜色跟随用户的配色，没有灯光，没有装饰
    static func blank(_ look: BlankLook, taken: [String]) -> SceneDocument {
        func plain(_ base: String) -> SceneJSON { .fields(["base": .string(base), "roughness": .number(1)]) }
        var doc = SceneDocument(id: "blank", root: .fields([
            "version": .number(1), "name": .string(String(localized: "我的场景")), "colors": .string("user"),
            "materials": .fields(["panel": plain("#FCFCFD"), "selected": plain("#E0EEFF")]),
            "slots": .fields(["panel": .fields(["material": .string("panel")]), "selected": .fields(["material": .string("selected")])]),
            "ambient": .fields(["color": .string("#FFFFFF"), "intensity": .number(1)]),
        ]))
        if look.shadow { doc.setSlot(.panel, "elevation", 5) }
        if look.highlightShadow { doc.setSlot(.selected, "elevation", 2) }
        if look.border > 0 {
            doc.setOutline(.panel, width: look.border, color: SceneHex.opaque(look.borderColor) ?? "#808894", opacity: 1)
        } else if look.shadow {
            doc.setOutline(.panel, width: 1, color: "#808894", opacity: 0.33)   // 普通样式边上的那条细线
        }
        return doc.duplicate(taken: taken)
    }

    /// 颜色跟随用户的配色，而不是场景自己的
    var followsUserColors: Bool { root["colors"]?.string == "user" }

    // MARK: 场景全局（排版模板、环境光、泛光）

    var layoutTemplate: String {
        get { root["template"]?.string ?? "" }
        set { root["template"] = newValue.isEmpty ? nil : .string(newValue) }
    }

    /// 环境光。没写时引擎按没有环境光处理
    var ambientColor: String {
        get { root["ambient"]?["color"]?.string.flatMap(SceneHex.opaque) ?? "#FFFFFF" }
        set { setAmbient("color", .string(newValue)) }
    }

    var ambientIntensity: Double {
        get { root["ambient"]?.isObject == true ? root["ambient"]?["intensity"]?.double ?? 1 : 0 }
        set { setAmbient("intensity", .number(newValue.clamped(to: 0...4))) }
    }

    private mutating func setAmbient(_ key: String, _ value: SceneJSON) {
        if root["ambient"]?.isObject != true { root["ambient"] = .fields(["color": .string("#FFFFFF"), "intensity": .number(0)]) }
        root["ambient"]?[key] = value
    }

    /// 场景指定的文字颜色，没有指定时为 nil。key 是 text 里的键
    func textColor(_ key: String) -> String? { root["text"]?[key]?.string.flatMap(SceneHex.opaque) }
    mutating func setTextColor(_ key: String, _ hex: String) {
        if root["text"]?.isObject != true { root["text"] = .object([]) }
        root["text"]?[key] = .string(hex)
    }

    var glare: Double {
        get { root["glare"]?.double ?? 0 }
        set {
            let v = newValue.clamped(to: 0...1)
            root["glare"] = v > 0 ? .number(v) : nil
        }
    }

    /// 将部件在水平(0)或垂直(1)方向对齐到锚点中心
    mutating func centerPart(_ p: ScenePartID, axis: Int) {
        if p.kind == .light {
            set(p, "position", index: axis, 0.5, defaults: [0.5, 0.5, 60])
        } else {
            set(p, "position", index: axis, 0.5, defaults: [0.5, 0.5])
            if p.kind == .model || p.kind == .halo, has(p, "offset") {
                set(p, "offset", index: axis, 0, defaults: [0, 0])
                if number(p, "offset", 0, index: 0) == 0, number(p, "offset", 0, index: 1) == 0 {
                    remove(p, "offset")
                }
            }
        }
    }

    // MARK: 呼吸与漂浮动画

    func hasPulse(_ p: ScenePartID) -> Bool { at(p)?["pulse"]?.isObject == true }
    func pulseNumber(_ p: ScenePartID, _ key: String, _ fallback: Double) -> Double {
        at(p)?["pulse"]?[key]?.double ?? fallback
    }
    mutating func setPulseEnabled(_ p: ScenePartID, _ on: Bool) {
        if on {
            guard !hasPulse(p) else { return }
            update(p) { $0["pulse"] = .fields(["amount": .number(0.35), "period": .number(3.0)]) }
        } else {
            remove(p, "pulse")
        }
    }
    mutating func setPulse(_ p: ScenePartID, _ key: String, _ value: Double) {
        update(p) { o in
            if o["pulse"]?.isObject != true { o["pulse"] = .fields(["amount": .number(0.35), "period": .number(3.0)]) }
            o["pulse"]?[key] = .number(value)
        }
    }

    func hasMotion(_ p: ScenePartID) -> Bool { at(p)?["motion"]?.isObject == true }
    func motionAmplitude(_ p: ScenePartID, index: Int) -> Double {
        let items = at(p)?["motion"]?["amplitude"]?.items ?? []
        return items.indices.contains(index) ? (items[index].double ?? 0) : 0
    }
    /// 横竖两个方向各自的起点，一个周期是 360 度
    func motionPhase(_ p: ScenePartID, index: Int) -> Double {
        let items = at(p)?["motion"]?["phase"]?.items ?? []
        return items.indices.contains(index) ? (items[index].double ?? 0) : 0
    }
    mutating func setMotionPhase(_ p: ScenePartID, index: Int, _ value: Double) {
        let next = (0..<2).map { $0 == index ? value : motionPhase(p, index: $0) }
        update(p) { $0["motion"]?["phase"] = .numbers(next) }
    }
    func motionPeriod(_ p: ScenePartID) -> Double { at(p)?["motion"]?["period"]?.double ?? 3.5 }
    mutating func setMotionEnabled(_ p: ScenePartID, _ on: Bool) {
        if on {
            guard !hasMotion(p) else { return }
            let amp: [Double] = p.kind == .light ? [0.15, 0.1] : [0, 4]
            update(p) { $0["motion"] = .fields(["amplitude": .numbers(amp), "period": .number(3.5)]) }
        } else {
            remove(p, "motion")
        }
    }
    mutating func setMotionAmplitude(_ p: ScenePartID, index: Int, _ value: Double) {
        let cur = [motionAmplitude(p, index: 0), motionAmplitude(p, index: 1)]
        let next = [index == 0 ? value : cur[0], index == 1 ? value : cur[1]]
        update(p) { o in
            if o["motion"]?.isObject != true { o["motion"] = .fields(["amplitude": .numbers(next), "period": .number(3.5)]) }
            else { o["motion"]?["amplitude"] = .numbers(next) }
        }
    }
    mutating func setMotionPeriod(_ p: ScenePartID, _ value: Double) {
        let v = value.clamped(to: 0.5...600)
        update(p) { o in
            if o["motion"]?.isObject != true {
                let amp: [Double] = p.kind == .light ? [0.15, 0.1] : [0, 4]
                o["motion"] = .fields(["amplitude": .numbers(amp), "period": .number(v)])
            } else {
                o["motion"]?["period"] = .number(v)
            }
        }
    }

    // MARK: 形状

    private func slot(_ s: SceneSlot) -> SceneJSON? { root["slots"]?[s.rawValue].flatMap { $0.isObject ? $0 : nil } }
    func hasSlot(_ s: SceneSlot) -> Bool { slot(s) != nil }

    /// 加上或去掉一块底板。候选卡片和输入码底板先用半透明的中性灰，深浅配色下都看得出来；
    /// 没有整块底板时它们就是底板，改成不透明
    mutating func setSlot(_ s: SceneSlot, on: Bool) {
        guard on != hasSlot(s), root["slots"]?.isObject == true else { return }
        if on {
            if root["materials"]?.isObject != true { root["materials"] = .object([]) }
            var name = s.rawValue, n = 2
            while root["materials"]?[name] != nil { name = "\(s.rawValue)\(n)"; n += 1 }
            let material: SceneJSON = s == .panel
                ? .fields(["base": .string("#FCFCFD"), "roughness": .number(1)])
                : .fields(["base": .string("#808894"), "opacity": .number(0.16), "roughness": .number(1)])
            root["materials"]?[name] = material
            root["slots"]?[s.rawValue] = .fields(["material": .string(name)])
            if s != .panel { setOutline(s, width: 0.75, color: "#808894", opacity: 0.35) }
        } else {
            root["slots"]?[s.rawValue] = nil
        }
        guard !hasSlot(.panel) else { return }
        for t in [SceneSlot.item, .header] where hasSlot(t) && materialNumber(t, "opacity") < 0.5 { setMaterial(t, "opacity", 1) }
    }

    func slotNumber(_ s: SceneSlot, _ key: String) -> Double { slot(s)?[key]?.double ?? 0 }
    mutating func setSlot(_ s: SceneSlot, _ key: String, _ value: Double) {
        root["slots"]?[s.rawValue]?[key] = value == 0 ? nil : .number(value)
    }
    func isChamfer(_ s: SceneSlot) -> Bool { slot(s)?["shape"]?.string == "chamfer" }
    mutating func setChamfer(_ s: SceneSlot, _ on: Bool) { root["slots"]?[s.rawValue]?["shape"] = on ? .string("chamfer") : nil }

    // MARK: 描边

    func outlineNumber(_ s: SceneSlot, _ key: String, _ fallback: Double) -> Double { slot(s)?["outline"]?[key]?.double ?? fallback }

    /// 描边渐变的起点和终点；只有一种颜色时相同，没有描边时为 nil
    func outlineColors(_ s: SceneSlot) -> (from: String, to: String)? {
        guard let c = slot(s)?["outline"]?["colors"]?.items, let a = c.first?.string, let b = c.last?.string else { return nil }
        return (a, b)
    }

    mutating func setOutline(_ s: SceneSlot, width: Double, color: String, opacity: Double) {
        root["slots"]?[s.rawValue]?["outline"] = .fields(["width": .number(width), "opacity": .number(opacity), "colors": .array([.string(color)])])
    }

    /// 粗细为 0 即去掉描边；原来没有时补一条浅色的
    mutating func setOutlineWidth(_ s: SceneSlot, _ width: Double) {
        if width <= 0 { root["slots"]?[s.rawValue]?["outline"] = nil }
        else if slot(s)?["outline"]?.isObject == true { root["slots"]?[s.rawValue]?["outline"]?["width"] = .number(width) }
        else { setOutline(s, width: width, color: "#A9B4C8", opacity: 0.8) }
    }

    mutating func setOutline(_ s: SceneSlot, _ key: String, _ value: Double) {
        root["slots"]?[s.rawValue]?["outline"]?[key] = .number(value)
    }

    /// 改渐变的一端，中间的颜色不动；两端相同且中间没有别的颜色时并成一种
    mutating func setOutlineColor(_ s: SceneSlot, end: Bool, _ hex: String) {
        guard var all = slot(s)?["outline"]?["colors"]?.items.map({ $0.string ?? hex }), !all.isEmpty else { return }
        if all.count == 1 { all.append(all[0]) }
        all[end ? all.count - 1 : 0] = hex
        if all.count == 2, all[0].caseInsensitiveCompare(all[1]) == .orderedSame { all.removeLast() }
        root["slots"]?[s.rawValue]?["outline"]?["colors"] = .array(all.map(SceneJSON.string))
    }

    private func outlineList(_ s: SceneSlot) -> [String] { slot(s)?["outline"]?["colors"]?.items.compactMap { $0.string } ?? [] }

    /// 描边是渐变：几个颜色里有不同的
    func outlineIsGradient(_ s: SceneSlot) -> Bool { Set(outlineList(s).map { $0.uppercased() }).count > 1 }

    /// 描边两端之间的颜色，最多加到两个
    func outlineMiddle(_ s: SceneSlot) -> [String] { Array(outlineList(s).dropFirst().dropLast()) }
    mutating func setOutlineMiddle(_ s: SceneSlot, _ middle: [String]) {
        guard let ends = outlineColors(s) else { return }
        let all: [String] = [ends.from] + Array(middle.prefix(2)) + [ends.to]
        root["slots"]?[s.rawValue]?["outline"]?["colors"] = .array(all.map(SceneJSON.string))
    }

    // MARK: 材质

    private func materialName(_ s: SceneSlot) -> String? { slot(s)?["material"]?.string }
    private func material(_ s: SceneSlot) -> SceneJSON? {
        materialName(s).flatMap { root["materials"]?[$0] }.flatMap { $0.isObject ? $0 : nil }
    }

    /// 没写时的取值与引擎相同
    func materialNumber(_ s: SceneSlot, _ key: String) -> Double {
        material(s)?[key]?.double ?? (key == "opacity" ? 1 : key == "roughness" ? 0.5 : 0)
    }

    /// 要改的材质；和别的部位共用时先分出一份，只影响这一处
    private mutating func editMaterial(_ s: SceneSlot, _ change: (inout SceneJSON) -> Void) {
        guard var m = material(s), let shared = materialName(s) else { return }
        var name = shared
        if (root["slots"]?.fields ?? []).contains(where: { $0.key != s.rawValue && $0.value["material"]?.string == shared }) {
            name = s.rawValue
            var n = 2
            while root["materials"]?[name] != nil { name = "\(s.rawValue)\(n)"; n += 1 }
            root["slots"]?[s.rawValue]?["material"] = .string(name)
        }
        change(&m)
        root["materials"]?[name] = m
    }

    mutating func setMaterial(_ s: SceneSlot, _ key: String, _ value: Double) { editMaterial(s) { $0[key] = .number(value) } }

    /// 自发光的强度，0 为不发光
    func glow(_ s: SceneSlot) -> Double {
        guard let e = material(s)?["emission"], e.isObject else { return 0 }
        return e["intensity"]?.double ?? 1
    }

    /// 自发光颜色，未发光时为 nil
    func glowColor(_ s: SceneSlot) -> String? {
        material(s)?["emission"]?["color"]?.string
    }

    mutating func setGlowColor(_ s: SceneSlot, _ hex: String) {
        editMaterial(s) { m in
            if m["emission"]?.isObject == true {
                m["emission"]?["color"] = .string(hex)
            }
        }
    }

    /// 看上去的主色：发光的材质取光的颜色
    func mainColor(_ s: SceneSlot) -> String {
        (glowColor(s) ?? material(s)?["base"]?.string).flatMap(SceneHex.opaque) ?? "#FFFFFF"
    }

    /// 改看上去的主色：发光的材质改光的颜色，底色压暗跟着
    mutating func setMainColor(_ s: SceneSlot, _ hex: String) {
        editMaterial(s) { m in
            let glows = m["emission"]?.isObject == true
            if glows { m["emission"]?["color"] = .string(hex) }
            m["base"] = .string(glows ? SceneHex.darker(hex) : hex)
        }
    }

    /// 渐变的另一端看上去的颜色和方向；没有渐变时为 nil。发光的材质看到的是光的颜色
    func gradient(_ s: SceneSlot) -> (color: String, angle: Double)? {
        guard let g = material(s)?["gradient"], g.isObject else { return nil }
        let end = (g["emission"]?["color"]?.string ?? g["base"]?.string).flatMap(SceneHex.opaque)
        return (end ?? mainColor(s), g["angle"]?.double ?? 0)
    }

    /// 打开渐变：另一端先用 color 压暗的颜色
    mutating func setGradient(_ s: SceneSlot, on: Bool, from color: String) {
        guard on != (gradient(s) != nil) else { return }
        let end = SceneHex.darker(color)
        editMaterial(s) { $0["gradient"] = on ? .fields(["base": .string(end), "angle": .number(90)]) : nil }
        if on { setGradientColor(s, end) }
    }

    mutating func setGradientColor(_ s: SceneSlot, _ hex: String) {
        guard gradient(s) != nil else { return }
        editMaterial(s) { m in
            if let glow = m["emission"], glow.isObject {
                let own = m["gradient"]?["emission"]
                let intensity = (own?.isObject == true ? own : glow)?["intensity"]?.double ?? 1
                m["gradient"]?["emission"] = .fields(["color": .string(hex), "intensity": .number(intensity)])
                m["gradient"]?["base"] = .string(SceneHex.darker(hex))
            } else {
                m["gradient"]?["base"] = .string(hex)
            }
        }
    }

    mutating func setGradientAngle(_ s: SceneSlot, _ deg: Double) {
        guard gradient(s) != nil else { return }
        editMaterial(s) { $0["gradient"]?["angle"] = .number(deg.clamped(to: -360...360)) }
    }

    /// 点阵：spacing、radius、strength
    func hasDots(_ s: SceneSlot) -> Bool { material(s)?["dots"]?.isObject == true }
    func dotsNumber(_ s: SceneSlot, _ key: String) -> Double {
        material(s)?["dots"]?[key]?.double ?? (key == "spacing" ? 12 : key == "radius" ? 0.75 : 0.05)
    }
    mutating func setDots(_ s: SceneSlot, on: Bool) {
        guard on != hasDots(s) else { return }
        editMaterial(s) { $0["dots"] = on ? .fields(["spacing": .number(12), "radius": .number(1), "strength": .number(0.15)]) : nil }
    }
    mutating func setDots(_ s: SceneSlot, _ key: String, _ value: Double) {
        guard hasDots(s) else { return }
        editMaterial(s) { $0["dots"]?[key] = .number(value) }
    }

    /// 开始发光时把底色变成光的颜色、底色压暗；关掉时换回来。看上去的主色不变
    mutating func setGlow(_ s: SceneSlot, _ intensity: Double) {
        func apply(_ o: inout SceneJSON) {
            if let e = o["emission"], e.isObject {
                if intensity > 0 {
                    o["emission"]?["intensity"] = .number(intensity)
                } else {
                    if let color = e["color"] { o["base"] = color }
                    o["emission"] = nil
                }
            } else if intensity > 0, let hex = o["base"]?.string, hex.count == 7 {
                o["emission"] = .fields(["color": .string(hex), "intensity": .number(intensity)])
                o["base"] = .string(SceneHex.darker(hex))
            }
        }
        editMaterial(s) { m in
            apply(&m)
            if var g = m["gradient"], g.isObject {
                apply(&g)
                m["gradient"] = g
            }
        }
    }

    // MARK: 灯光

    /// 没有灯时材质看不出质感、模型没有明暗：在斜上方补一盏主灯，高光落在边缘，不盖住文字；
    /// 环境光相应调低，总的亮度差不多。已经有灯（隐藏的也算）时不动，返回 nil
    @discardableResult
    mutating func ensureLight() -> ScenePartID? {
        guard root[ScenePartKind.light.key]?.items.isEmpty ?? true else { return nil }
        if let a = root["ambient"], a.isObject, a["intensity"]?.double ?? 1 > 0.85 { root["ambient"]?["intensity"] = .number(0.85) }
        return append(.light, .fields(["name": .string(String(localized: "主灯")), "position": .numbers([0.35, -2.5, 90]),
                                       "size": .numbers([320, 0]), "color": .string("#FFFFFF"), "intensity": .number(1)]))
    }
}

enum SceneHex {
    /// 统一成大写的 #RRGGBB 或 #RRGGBBAA；完全不透明的不带末两位，认不出时返回 nil
    static func normalize(_ s: String?) -> String? {
        guard let s, s.hasPrefix("#"), s.count == 7 || s.count == 9, UInt32(s.dropFirst(), radix: 16) != nil else { return nil }
        let u = s.uppercased()
        return u.count == 9 && u.hasSuffix("FF") ? String(u.prefix(7)) : u
    }
    /// 场景的颜色没有不透明度，取色器给的只留前六位
    static func opaque(_ s: String) -> String? { normalize(s).map { String($0.prefix(7)) } }
    static func alpha(_ s: String) -> Double { normalize(s).flatMap { $0.count == 9 ? Int($0.suffix(2), radix: 16) : nil }.map { Double($0) / 255 } ?? 1 }

    static func darker(_ hex: String) -> String {
        guard let v = Int(hex.dropFirst(), radix: 16) else { return hex }
        return "#" + [16, 8, 0].map { String(format: "%02X", Int(Double(v >> $0 & 0xFF) * 0.35)) }.joined()
    }
}
