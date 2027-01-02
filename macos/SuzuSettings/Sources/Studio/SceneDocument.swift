import Foundation

/// 场景里的部件种类，数值与 suzu::render::ScenePartKind 相同
enum ScenePartKind: Int32, CaseIterable, Sendable {
    case light = 1, model, ring, halo, sprite, particles

    var key: String {
        switch self { case .light: "lights"; case .model: "models"; case .ring: "rings"; case .halo: "halos"; case .sprite: "sprites"; case .particles: "particles" }
    }
    var title: String {
        switch self {
        case .light: String(localized: "灯光")
        case .model: String(localized: "模型")
        case .ring: String(localized: "光环")
        case .halo: String(localized: "光晕")
        case .sprite: String(localized: "贴图")
        case .particles: String(localized: "粒子")
        }
    }
    /// 停在某个状态时传给引擎的种类，见 suzu_render_scene_canvas_hold_state。粒子没有状态
    var holdKind: Int32 { switch self { case .model: 0; case .sprite: 1; case .halo: 2; case .ring: 3; case .light: 4; case .particles: -1 } }
    /// 能不能每个候选各挂一个
    var perCandidate: Bool { self != .light && self != .particles }
    /// 有没有自己的形状，能压扁、转动
    var shaped: Bool { self != .light && self != .halo && self != .particles }
    /// 每种最多几个，与引擎 scene_theme.cpp 相同
    var limit: Int { self == .light ? 4 : self == .sprite ? 12 : self == .particles ? 6 : 8 }
}

/// 场景里的一个部件：种类和它在主题文件对应列表里的序号
struct ScenePartID: Hashable, Sendable { var kind: ScenePartKind; var index: Int }

/// 把部件往前或往后挪：置于顶层、上移一层、下移一层、置于底层
enum LayerMove: String { case front, forward, backward, back }

/// 场景里的底板、选中框等，值是 slots 里的键
enum SceneSlot: String, CaseIterable, Sendable { case panel, item, header, base, selected, pager }

/// 场景文件是谁的：内置或别人的（只读）、自己保存的、对只读场景的修改
enum SceneOwner { case original, own, draft }

/// 只看编号就知道的：是谁的，由哪个场景改来，修改存在哪个编号下
struct SceneIdentity: Sendable {
    let owner: SceneOwner
    let baseID: String
    let draftID: String
    fileprivate let ownPrefix: String

    init(_ id: String) {
        let v = AppearanceCore.call("scene.identity", ["id": .string(id)])
        owner = switch v?["kind"]?.string { case "own": .own; case "draft": .draft; default: .original }
        baseID = v?["base"]?.string ?? id
        draftID = v?["draft"]?.string ?? id
        ownPrefix = v?["own_prefix"]?.string ?? "my-\(id)-"
    }
}

/// 一份正在编辑的场景主题（格式见 core/render/themes/README.md）。怎么改由共享外观配置决定，这里只传操作、读结果；
/// 内置场景和别人的场景不改，先用 draft 起一份草稿
struct SceneDocument: Sendable {
    let id: String
    let identity: SceneIdentity
    private(set) var text: String
    private(set) var root: SceneJSON
    private(set) var view: SceneJSON
    /// 全部部件，含隐藏的
    private(set) var parts: [ScenePartID] = []
    /// 从前到后，不含灯光；nil 是候选框
    private(set) var layers: [ScenePartID?] = []

    /// 空白场景的编号。它没有文件，草稿从普通样式（“无”）起
    static let blankID = "blank"

    private init?(id: String, text: String, view: SceneJSON?) {
        guard let view, let root = SceneJSON.parse(text) else { return nil }
        (self.id, identity, self.text, self.root, self.view) = (id, SceneIdentity(id), text, root, view)
        (parts, layers) = (Self.parts(view), Self.layers(view))
    }

    /// 内容不是有效的主题结构时返回 nil。数值是否越界由引擎检查
    init?(id: String, text: String) {
        self.init(id: id, text: text, view: AppearanceCore.call("scene.view", ["scene": .string(text)])?["view"])
    }

    private static func parts(_ view: SceneJSON) -> [ScenePartID] {
        view["parts"]?.items.compactMap { p in
            guard let kind = ScenePartKind(rawValue: Int32(p["kind"]?.double ?? 0)) else { return nil }
            return ScenePartID(kind: kind, index: Int(p["index"]?.double ?? 0))
        } ?? []
    }

    private static func layers(_ view: SceneJSON) -> [ScenePartID?] { view["layers"]?.items.map(id) ?? [] }

    /// [种类, 序号]；种类不是部件时为 nil
    private static func id(_ pair: SceneJSON) -> ScenePartID? {
        let v = pair.items.compactMap(\.double)
        guard v.count == 2, let kind = ScenePartKind(rawValue: Int32(v[0])) else { return nil }
        return ScenePartID(kind: kind, index: Int(v[1]))
    }

    var data: Data { Data(text.utf8) }

    var name: String {
        get { view["name"]?.string.flatMap { $0.isEmpty ? nil : $0 } ?? id }
        set { apply("name", ["name": .string(newValue)]) }
    }

    // MARK: 自己的与别人的

    var owner: SceneOwner { identity.owner }
    /// 由哪个场景改来；不是改来的就是它自己
    var baseID: String { identity.baseID }

    /// 对这个场景的修改，每个场景最多一份。名称不变，界面上写“已修改”
    var draft: SceneDocument { SceneDocument(id: identity.draftID, text: text, view: view)! }

    /// 另存成自己的一份
    /// slot 是固定的编号后缀（6 位十六进制），不给就随机起一个
    func saved(as name: String, slot: String? = nil) -> SceneDocument {
        let suffix = slot ?? String(UUID().uuidString.replacingOccurrences(of: "-", with: "").lowercased().prefix(6))
        var out = SceneDocument(id: identity.ownPrefix + suffix, text: text, view: view)!
        out.name = name
        return out
    }

    /// 用到了旧版不认识的内容时，能完整显示它的最低版本；没有时为空
    var minAppVersion: String { view["needs"]?.string ?? "" }

    /// 用到了光线追踪：透光的模型，或者灯的追踪阴影
    var traced: Bool { view["traced"]?.bool ?? false }
    static func traced(_ id: String, in userDataDir: URL) -> Bool {
        guard !id.isEmpty, let file = SceneFiles.find(id + ".json", in: SceneFiles.directories(userDataDir)),
              let raw = SceneFiles.read(file, limit: SceneFiles.maxThemeBytes) else { return false }
        return SceneDocument(id: id, text: String(decoding: raw, as: UTF8.self))?.traced ?? false
    }

    /// 不与已有的重复的名称，重名时加序号
    static func uniqueName(_ name: String, taken: [String]) -> String {
        var free = name, n = 2
        while taken.contains(free) { free = "\(name) \(n)"; n += 1 }
        return free
    }

    /// 比较两份场景是否只差名称用；排版不同也算相同
    var textWithoutName: String {
        var copy = root
        copy["name"] = nil
        return copy.text(indented: false)
    }

    /// 用到的 .glb 文件名，不重复：模型，以及底板铺的贴图
    var modelFiles: [String] { view["files"]?.items.compactMap(\.string) ?? [] }
    mutating func renameFile(_ from: String, to: String) { apply("files.rename", ["from": .string(from), "to": .string(to)]) }
    /// 给底板铺贴图，file 为带贴图的 .glb
    mutating func setMap(_ slot: SceneSlot, file: String) { apply("material.map", slot: slot, ["file": .string(file)]) }

    // MARK: 修改

    /// 做一步修改，返回新加的部件。做不了的（例如给没有描边的部位改颜色）保持原样
    @discardableResult
    mutating func apply(_ op: String, slot: SceneSlot? = nil, _ args: KeyValuePairs<String, SceneJSON>) -> ScenePartID? {
        var step = SceneJSON.fields(args)
        step["op"] = .string(op)
        if let slot { step["slot"] = .string(slot.rawValue) }
        return run([step])
    }

    @discardableResult
    private mutating func run(_ steps: [SceneJSON]) -> ScenePartID? {
        guard let reply = AppearanceCore.call("scene.edit", ["scene": .string(text), "ops": .array(steps)]),
              let next = reply["scene"]?.string, let root = SceneJSON.parse(next), let view = reply["view"] else { return nil }
        (text, self.root, self.view, parts, layers) = (next, root, view, Self.parts(view), Self.layers(view))
        return reply["added"].flatMap(Self.id)
    }

    static func ref(_ p: ScenePartID) -> SceneJSON { .numbers([Double(p.kind.rawValue), Double(p.index)]) }

    // MARK: 部件

    func at(_ p: ScenePartID) -> SceneJSON? {
        let list = root[p.kind.key]?.items ?? []
        return list.indices.contains(p.index) ? list[p.index] : nil
    }
    private func partView(_ p: ScenePartID) -> SceneJSON? { parts.firstIndex(of: p).flatMap { view["parts"]?.items[$0] } }

    /// 新增一个灯光、光环或光晕，给一套在任何场景里都看得出来的默认值
    mutating func add(_ kind: ScenePartKind) -> ScenePartID? { apply("part.add", ["kind": .number(Double(kind.rawValue))]) }

    /// 新增一个模型，悬在上边正中，慢慢自转。look 为模型文件自带的材质
    mutating func addModel(file: String, name: String, look: SceneModels.Glass = .init()) -> ScenePartID? {
        apply("part.add_model", ["file": .string(file), "name": .string(name), "refract": .bool(look.transmits), "texture": .bool(look.textured)])
    }

    /// 复制一个，往右错开一点，免得和原来的完全重合
    mutating func duplicatePart(_ part: ScenePartID) -> ScenePartID? {
        apply("part.duplicate", ["part": Self.ref(part), "suffix": .string(String(localized: " 副本"))])
    }

    mutating func delete(_ part: ScenePartID) { apply("part.delete", ["part": Self.ref(part)]) }

    /// 主题里起的名字；没有就按种类和序号叫，例如“灯光 2”
    func name(of part: ScenePartID) -> String {
        if let name = partView(part)?["name"]?.string, !name.isEmpty { return name }
        return parts.filter { $0.kind == part.kind }.count > 1 ? "\(part.kind.title) \(part.index + 1)" : part.kind.title
    }

    func has(_ p: ScenePartID, _ key: String) -> Bool { at(p)?[key].map { $0 != .null } ?? false }
    func string(_ p: ScenePartID, _ key: String, _ fallback: String = "") -> String { at(p)?[key]?.string ?? fallback }
    func flag(_ p: ScenePartID, _ key: String) -> Bool { at(p)?[key]?.bool ?? false }
    /// 一个数，或数组里的第 index 个
    func number(_ p: ScenePartID, _ key: String, _ fallback: Double, index: Int? = nil) -> Double {
        Self.real(at(p)?[key], index) ?? fallback
    }
    private static func real(_ node: SceneJSON?, _ index: Int? = nil) -> Double? {
        guard let index else { return node?.double }
        let list = node?.items ?? []
        return list.indices.contains(index) ? list[index].double : nil
    }

    private mutating func set(_ p: ScenePartID, _ key: String, json: SceneJSON) {
        apply("part.set", ["part": Self.ref(p), "key": .string(key), "value": json])
    }
    mutating func set(_ p: ScenePartID, _ key: String, _ value: String) { set(p, key, json: .string(value)) }
    mutating func set(_ p: ScenePartID, _ key: String, _ value: Double) { set(p, key, json: .number(value)) }
    mutating func set(_ p: ScenePartID, _ key: String, flag: Bool) { set(p, key, json: .bool(flag)) }
    mutating func remove(_ p: ScenePartID, _ key: String) { set(p, key, json: .null) }
    /// 改数组里的一个数；原来没有这个键时，其余的取 defaults
    mutating func set(_ p: ScenePartID, _ key: String, index: Int, _ value: Double, defaults: [Double]) {
        apply("part.set_item", ["part": Self.ref(p), "key": .string(key), "index": .number(Double(index)), "value": .number(value),
                                "defaults": .numbers(defaults)])
    }

    /// 部件的全部内容，比较有没有改过用；没有这个部件时为空
    func partText(_ p: ScenePartID) -> String { at(p)?.text(indented: false) ?? "" }

    func isHidden(_ p: ScenePartID) -> Bool { flag(p, "hidden") }

    /// 把几个部件的中心一起移到 (x, y)：相对它们所跟随的矩形左上角，w、h 是矩形大小，y 向下，单位都是 pt。离正中不到 snap 时吸附过去
    mutating func move(_ parts: [ScenePartID], x: Double, y: Double, w: Double, h: Double, snap: Double = 3) {
        guard w > 0, h > 0 else { return }
        run(parts.map {
            .fields(["op": .string("part.move"), "part": Self.ref($0), "x": .number(x), "y": .number(y), "w": .number(w), "h": .number(h), "snap": .number(snap)])
        })
    }

    mutating func move(_ part: ScenePartID, x: Double, y: Double, w: Double, h: Double) { move([part], x: x, y: y, w: w, h: h) }

    /// 将部件在水平(0)或垂直(1)方向对齐到锚点中心
    mutating func centerPart(_ p: ScenePartID, axis: Int) { apply("part.center", ["part": Self.ref(p), "axis": .number(Double(axis))]) }

    // MARK: 前后

    /// 前后位置，候选框的表面为 0，数值大的在前。灯光没有
    func depth(_ p: ScenePartID) -> Double { partView(p)?["z"]?.double ?? 0 }
    mutating func setDepth(_ p: ScenePartID, _ z: Double) { apply("part.depth", ["part": Self.ref(p), "value": .number(z)]) }

    /// 已经完全在最前（或最后），不能再往那边挪
    func atEnd(_ p: ScenePartID, front: Bool) -> Bool { partView(p)?[front ? "frontmost" : "backmost"]?.bool ?? true }
    mutating func arrange(_ p: ScenePartID, _ to: LayerMove) { apply("part.arrange", ["part": Self.ref(p), "to": .string(to.rawValue)]) }

    /// 放到 layers 的第 row 行
    mutating func place(_ p: ScenePartID, row: Int) { apply("part.place", ["part": Self.ref(p), "row": .number(Double(row))]) }

    /// 和它完全重合、看起来是一体的其他部件：同一条轨道上的线、刻度和流星，或者模型和它身后的光晕。
    /// 调整大小、位置时应当一起动
    func linked(_ part: ScenePartID) -> [ScenePartID] {
        partView(part)?["linked"]?.items.compactMap(Self.id) ?? []
    }

    /// 光环只画出一部分：几段弧、流星或刻度。整圈的线更显眼，点选时排在前面
    func isSparse(_ p: ScenePartID) -> Bool { partView(p)?["sparse"]?.bool ?? false }

    // MARK: 呼吸与漂浮动画

    private mutating func animate(_ p: ScenePartID, _ group: String, _ on: Bool) {
        apply("part.animate", ["part": Self.ref(p), "group": .string(group), "on": .bool(on)])
    }
    private mutating func animate(_ p: ScenePartID, _ group: String, _ key: String, _ value: Double, index: Int = -1) {
        apply("part.animate_number", ["part": Self.ref(p), "group": .string(group), "key": .string(key), "value": .number(value),
                                      "index": .number(Double(index))])
    }

    func hasPulse(_ p: ScenePartID) -> Bool { at(p)?["pulse"]?.isObject == true }
    func pulseNumber(_ p: ScenePartID, _ key: String, _ fallback: Double) -> Double { at(p)?["pulse"]?[key]?.double ?? fallback }
    mutating func setPulseEnabled(_ p: ScenePartID, _ on: Bool) { animate(p, "pulse", on) }
    mutating func setPulse(_ p: ScenePartID, _ key: String, _ value: Double) { animate(p, "pulse", key, value) }

    func hasMotion(_ p: ScenePartID) -> Bool { at(p)?["motion"]?.isObject == true }
    func motionAmplitude(_ p: ScenePartID, index: Int) -> Double { Self.real(at(p)?["motion"]?["amplitude"], index) ?? 0 }
    /// 横竖两个方向各自的起点，一个周期是 360 度
    func motionPhase(_ p: ScenePartID, index: Int) -> Double { Self.real(at(p)?["motion"]?["phase"], index) ?? 0 }
    func motionPeriod(_ p: ScenePartID) -> Double { at(p)?["motion"]?["period"]?.double ?? 3.5 }
    mutating func setMotionEnabled(_ p: ScenePartID, _ on: Bool) { animate(p, "motion", on) }
    mutating func setMotionAmplitude(_ p: ScenePartID, index: Int, _ value: Double) { animate(p, "motion", "amplitude", value, index: index) }
    mutating func setMotionPhase(_ p: ScenePartID, index: Int, _ value: Double) {
        if hasMotion(p) { animate(p, "motion", "phase", value, index: index) }
    }
    /// 前后摆动的幅度和起点；与横向相差 90 度时就是绕着转。灯光没有
    func motionDepth(_ p: ScenePartID, _ key: String) -> Double { at(p)?["motion"]?[key]?.double ?? 0 }
    mutating func setMotionDepth(_ p: ScenePartID, _ key: String, _ value: Double) {
        if hasMotion(p) { animate(p, "motion", key, value) }
    }
    mutating func setMotionPeriod(_ p: ScenePartID, _ value: Double) { animate(p, "motion", "period", value) }

    // MARK: 部件自带的灯（模型和光环）

    func hasPartLight(_ p: ScenePartID) -> Bool { at(p)?["light"]?.isObject == true }
    func partLightColor(_ p: ScenePartID) -> String {
        SceneHex.opaque(at(p)?["light"]?["color"]?.string ?? "") ?? "#FFFFFF"
    }
    func partLightNumber(_ p: ScenePartID, _ key: String, _ fallback: Double) -> Double {
        at(p)?["light"]?[key]?.double ?? fallback
    }
    func hasPartLightPulse(_ p: ScenePartID) -> Bool { at(p)?["light"]?["pulse"]?.isObject == true }
    func partLightPulseNumber(_ p: ScenePartID, _ key: String, _ fallback: Double) -> Double {
        at(p)?["light"]?["pulse"]?[key]?.double ?? fallback
    }
    mutating func setPartLight(_ p: ScenePartID, _ on: Bool) { apply("part.light", ["part": Self.ref(p), "on": .bool(on)]) }
    mutating func setPartLightColor(_ p: ScenePartID, _ hex: String) {
        if let c = SceneHex.opaque(hex) { apply("part.light_color", ["part": Self.ref(p), "color": .string(c)]) }
    }
    mutating func setPartLight(_ p: ScenePartID, _ key: String, _ value: Double) {
        apply("part.light_number", ["part": Self.ref(p), "key": .string(key), "value": .number(value)])
    }
    mutating func setPartLightPulse(_ p: ScenePartID, _ on: Bool) {
        apply("part.light_pulse", ["part": Self.ref(p), "on": .bool(on)])
    }
    mutating func setPartLightPulse(_ p: ScenePartID, _ key: String, _ value: Double) {
        apply("part.light_pulse_number", ["part": Self.ref(p), "key": .string(key), "value": .number(value)])
    }

    // MARK: 灯光

    /// 没有灯（隐藏的也算有）。材质看不出质感，模型没有明暗
    var unlit: Bool { view["lit"]?.bool != true }
    /// 场景里有没有模型或光环自带的灯（材质“反光”映的是这种灯）
    var hasPartLight: Bool { view["part_lit"]?.bool == true }
    /// 在斜上方放一盏主灯；环境光太亮时调低，总的亮度差不多。已经有灯时不动，返回 nil
    mutating func addMainLight() -> ScenePartID? { apply("main_light", ["name": .string(String(localized: "主灯"))]) }

    // MARK: 整个场景

    /// 一份看上去和当前普通样式一样的场景：颜色跟随用户的配色，描边和阴影照搬，没有灯光，没有装饰
    static func blank(_ look: AppearanceSettings) -> SceneDocument? {
        let reply = AppearanceCore.call("scene.blank", ["name": .string(String(localized: "我的场景")), "style": AppearanceCore.flat(look)])
        return reply?["scene"]?.string.flatMap { SceneDocument(id: blankID, text: $0, view: reply?["view"]) }
    }

    /// 颜色跟随用户的配色，而不是场景自己的
    var followsUserColors: Bool { view["follows_user"]?.bool ?? false }

    var layoutTemplate: String {
        get { view["template"]?.string ?? "" }
        set { apply("template", ["template": .string(newValue)]) }
    }

    /// 环境光。没写时引擎按没有环境光处理
    var ambientColor: String {
        get { view["ambient_color"]?.string ?? "#FFFFFF" }
        set { apply("ambient_color", ["color": .string(newValue)]) }
    }
    var ambientIntensity: Double {
        get { view["ambient"]?.double ?? 0 }
        set { apply("ambient", ["value": .number(newValue)]) }
    }

    /// 泛光，0～1
    var glare: Double {
        get { view["glare"]?.double ?? 0 }
        set { apply("glare", ["value": .number(newValue)]) }
    }

    /// 场景要求的最小间距（dp），0 为不限制
    func layoutNumber(_ key: String) -> Double { view["layout"]?[key]?.double ?? 0 }
    mutating func setLayout(_ key: String, _ value: Double) { apply("layout", ["key": .string(key), "value": .number(value)]) }

    /// 换选动效：方式、手感、时长与“亮一下”
    private var selectTransition: SceneJSON? { view["transitions"]?["select"] }
    var selectStyle: String {
        get { selectTransition?["style"]?.string ?? "jump" }
        set { apply("select.style", ["style": .string(newValue)]) }
    }
    var selectFeel: String {
        get { selectTransition?["feel"]?.string ?? "smooth" }
        set { apply("select.feel", ["feel": .string(newValue)]) }
    }
    func selectNumber(_ key: String, _ fallback: Double) -> Double { selectTransition?[key]?.double ?? fallback }
    mutating func setSelectNumber(_ key: String, _ value: Double) { apply("select.number", ["key": .string(key), "value": .number(value)]) }
    func selectPulseNumber(_ key: String, _ fallback: Double) -> Double { selectTransition?["pulse"]?[key]?.double ?? fallback }
    mutating func setSelectPulse(_ key: String, _ value: Double) { apply("select.pulse", ["key": .string(key), "value": .number(value)]) }

    /// 选中后的微颤
    func tremorNumber(_ key: String) -> Double { selectTransition?["tremor"]?[key]?.double ?? 0 }
    mutating func setTremor(_ key: String, _ value: Double) { apply("select.tremor", ["key": .string(key), "value": .number(value)]) }

    /// 像素装置换选时药液的动法，普通场景为 nil
    func pourNumber(_ key: String) -> Double? { view["pour"]?[key]?.double }
    mutating func setPour(_ key: String, _ value: Double) { apply("pour.number", ["key": .string(key), "value": .number(value)]) }

    /// 场景指定的文字颜色，没有指定时为 nil。key 是 text 里的键
    func textColor(_ key: String) -> String? { root["text"]?[key]?.string.flatMap(SceneHex.opaque) }
    mutating func setTextColor(_ key: String, _ hex: String) { apply("text_color", ["key": .string(key), "color": .string(hex)]) }

    // MARK: 形状

    private func slot(_ s: SceneSlot) -> SceneJSON? { view["slots"]?[s.rawValue] }
    /// 改一个部位
    private mutating func edit(_ op: String, _ s: SceneSlot, _ args: KeyValuePairs<String, SceneJSON>) {
        apply(op, slot: s, args)
    }

    func hasSlot(_ s: SceneSlot) -> Bool { slot(s) != nil }
    /// 加上或去掉一块底板
    mutating func setSlot(_ s: SceneSlot, on: Bool) { edit("slot.enable", s, ["on": .bool(on)]) }
    func slotNumber(_ s: SceneSlot, _ key: String) -> Double { slot(s)?[key]?.double ?? 0 }
    mutating func setSlot(_ s: SceneSlot, _ key: String, _ value: Double) { edit("slot.number", s, ["key": .string(key), "value": .number(value), "keep": .bool(true)]) }
    func isChamfer(_ s: SceneSlot) -> Bool { slot(s)?["chamfer"]?.bool ?? false }
    mutating func setChamfer(_ s: SceneSlot, _ on: Bool) { edit("slot.chamfer", s, ["on": .bool(on)]) }

    // MARK: 描边

    private func outline(_ s: SceneSlot) -> SceneJSON? { slot(s)?["outline"] }
    private func outlineList(_ s: SceneSlot) -> [String] { outline(s)?["colors"]?.items.compactMap(\.string) ?? [] }

    func outlineNumber(_ s: SceneSlot, _ key: String, _ fallback: Double) -> Double { outline(s)?[key]?.double ?? fallback }
    mutating func setOutline(_ s: SceneSlot, _ key: String, _ value: Double) { edit("outline.number", s, ["key": .string(key), "value": .number(value)]) }
    /// 粗细为 0 即去掉描边；原来没有时补一条浅色的
    mutating func setOutlineWidth(_ s: SceneSlot, _ width: Double) { edit("outline.width", s, ["value": .number(width), "keep": .bool(true)]) }

    /// 描边渐变的起点和终点；只有一种颜色时相同，没有描边时为 nil
    func outlineColors(_ s: SceneSlot) -> (from: String, to: String)? {
        let all = outlineList(s)
        guard let a = all.first, let b = all.last else { return nil }
        return (a, b)
    }
    /// 改渐变的一端，中间的颜色不动；两端相同且中间没有别的颜色时并成一种
    mutating func setOutlineColor(_ s: SceneSlot, end: Bool, _ hex: String) { edit("outline.color", s, ["end": .bool(end), "color": .string(hex)]) }
    /// 描边是渐变：几个颜色里有不同的
    func outlineIsGradient(_ s: SceneSlot) -> Bool { outline(s)?["gradient"]?.bool ?? false }
    /// 描边两端之间的颜色，最多加到两个
    func outlineMiddle(_ s: SceneSlot) -> [String] { Array(outlineList(s).dropFirst().dropLast()) }
    mutating func setOutlineMiddle(_ s: SceneSlot, _ middle: [String]) { edit("outline.middle", s, ["colors": .array(middle.map(SceneJSON.string))]) }

    /// 描边的边和角；没有描边时都是 0
    func stroke(_ s: SceneSlot) -> StrokeParts {
        guard let line = outline(s) else { return StrokeParts() }
        func four(_ key: String, _ none: Double) -> [Double] { (0..<4).map { Self.real(line[key], $0) ?? none } }
        return StrokeParts(segmented: line["segmented"]?.bool ?? false, sides: four("sides", 0), corners: four("corners", 0),
                           spans: four("spans", 0.8), round: line["round"]?.bool ?? false)
    }
    mutating func setSegmented(_ s: SceneSlot, _ on: Bool) { edit("outline.segmented", s, ["on": .bool(on)]) }
    mutating func setSegment(_ s: SceneSlot, _ group: StrokeModel.Group, _ index: Int, _ value: Double) {
        edit("outline.segment", s, ["group": .string(group.rawValue), "index": .number(Double(index)), "value": .number(value)])
    }
    mutating func setRoundCaps(_ s: SceneSlot, _ on: Bool) { edit("outline.round", s, ["on": .bool(on)]) }
    mutating func setLeftBar(_ s: SceneSlot) { edit("outline.left_bar", s, [:]) }

    // MARK: 材质

    private func material(_ s: SceneSlot) -> SceneJSON? { slot(s)?["material"] }

    func materialNumber(_ s: SceneSlot, _ key: String) -> Double { material(s)?[key]?.double ?? (key == "opacity" ? 1 : 0) }
    mutating func setMaterial(_ s: SceneSlot, _ key: String, _ value: Double, keep: Bool = false) {
        edit("material.number", s, ["key": .string(key), "value": .number(value), "keep": .bool(keep)])
    }

    /// 自发光的强度，0 为不发光
    func glow(_ s: SceneSlot) -> Double { material(s)?["glow"]?.double ?? 0 }
    /// 开始发光时把底色变成光的颜色、底色压暗；关掉时换回来。看上去的主色不变
    mutating func setGlow(_ s: SceneSlot, _ intensity: Double, keep: Bool = false) { edit("material.glow", s, ["value": .number(intensity), "keep": .bool(keep)]) }
    /// 自发光颜色，未发光时为 nil
    func glowColor(_ s: SceneSlot) -> String? { material(s)?["glow_color"]?.string }
    mutating func setGlowColor(_ s: SceneSlot, _ hex: String) { edit("material.glow_color", s, ["color": .string(hex)]) }

    /// 看上去的主色：发光的材质取光的颜色
    func mainColor(_ s: SceneSlot) -> String { material(s)?["color"]?.string ?? "#FFFFFF" }
    mutating func setMainColor(_ s: SceneSlot, _ hex: String) { edit("material.color", s, ["color": .string(hex)]) }

    /// 渐变的另一端看上去的颜色和方向；没有渐变时为 nil
    func gradient(_ s: SceneSlot) -> (color: String, angle: Double)? {
        guard let g = material(s)?["gradient"], let color = g["color"]?.string else { return nil }
        return (color, g["angle"]?.double ?? 0)
    }
    /// 打开渐变：另一端先用 color 压暗的颜色
    mutating func setGradient(_ s: SceneSlot, on: Bool, from color: String) { edit("material.gradient", s, ["on": .bool(on), "color": .string(color)]) }
    mutating func setGradientColor(_ s: SceneSlot, _ hex: String) { edit("material.gradient_color", s, ["color": .string(hex)]) }
    mutating func setGradientAngle(_ s: SceneSlot, _ deg: Double) { edit("material.gradient_angle", s, ["value": .number(deg)]) }

    /// 实体边框四边的粗细（上、右、下、左），右边是否包住翻页箭头
    func side(_ i: Int) -> Double { Self.real(slot(.base)?["sides"], i) ?? 0 }
    mutating func setSide(_ i: Int, _ v: Double) { edit("slot.side", .base, ["index": .number(Double(i)), "value": .number(v)]) }
    /// 描边方式：实体边框的和线条的各记各的
    var frameAlign: String { slot(.base)?["align"]?.string ?? "inside" }
    mutating func setFrameAlign(_ v: String) { edit("slot.align", .base, ["value": .string(v)]) }
    func outlineAlign(_ s: SceneSlot) -> String { slot(s)?["outline"]?["align"]?.string ?? "inside" }
    mutating func setOutlineAlign(_ s: SceneSlot, _ v: String) { edit("outline.align", s, ["value": .string(v)]) }
    /// 边框外沿的圆角或切角，没设时为 nil
    var frameCorner: Double? { slot(.base)?["corner"]?.double.flatMap { $0 < 0 ? nil : $0 } }
    mutating func setFrameCorner(_ v: Double?) { edit("slot.corner", .base, ["value": .number(v ?? -1)]) }
    /// 边框填满候选卡片之间的缝
    var frameFills: Bool { slot(.base)?["fill"]?.bool ?? false }
    mutating func setFrameFills(_ on: Bool) { edit("slot.fill", .base, ["on": .bool(on)]) }
    var frameHoldsPager: Bool { slot(.base)?["pager"]?.bool ?? false }
    mutating func setFrameHoldsPager(_ on: Bool) { edit("slot.pager", .base, ["on": .bool(on)]) }

    /// 已经加上的效果。强度调到 0 也还在，移除才没有
    func effects(_ s: SceneSlot) -> [String] { slot(s)?["effects"]?.items.compactMap(\.string) ?? [] }
    mutating func setEffect(_ s: SceneSlot, _ name: String, _ on: Bool) { edit("effect", s, ["name": .string(name), "on": .bool(on)]) }

    /// 受不受光，默认受
    func isLit(_ s: SceneSlot) -> Bool { material(s)?["lit"]?.bool ?? true }
    mutating func setLit(_ s: SceneSlot, _ on: Bool) { edit("material.lit", s, ["on": .bool(on)]) }
    func isLit(_ p: ScenePartID) -> Bool { at(p)?["lit"]?.bool ?? true }
    mutating func setLit(_ p: ScenePartID, _ on: Bool) { apply("part.lit", ["part": Self.ref(p), "on": .bool(on)]) }

    /// 规则纹理：none、dot、square、hex
    func texture(_ s: SceneSlot) -> String { material(s)?["dots"].map { $0["shape"]?.string ?? "dot" } ?? "none" }
    func dotsNumber(_ s: SceneSlot, _ key: String) -> Double {
        material(s)?["dots"]?[key]?.double ?? (key == "spacing" ? 12 : key == "radius" ? 0.75 : 0.05)
    }
    /// 纹理的颜色，没设时为 nil
    func textureColor(_ s: SceneSlot) -> String? { material(s)?["dots"]?["color"]?.string.flatMap { $0.isEmpty ? nil : $0 } }
    mutating func setTextureColor(_ s: SceneSlot, _ hex: String?) { edit("material.dots_color", s, ["color": .string(hex ?? "")]) }
    func textureInFront(_ s: SceneSlot) -> Bool { material(s)?["dots"]?["layer"]?.string == "front" }
    mutating func setTextureInFront(_ s: SceneSlot, _ on: Bool) { edit("material.texture_layer", s, ["layer": .string(on ? "front" : "back")]) }
    mutating func setTexture(_ s: SceneSlot, _ shape: String) { edit("material.texture", s, ["shape": .string(shape)]) }
    mutating func setDots(_ s: SceneSlot, _ key: String, _ value: Double) { edit("material.dots_number", s, ["key": .string(key), "value": .number(value)]) }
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
}
