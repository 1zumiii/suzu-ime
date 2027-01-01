import Foundation

/// 画布上让哪个部件停在哪个状态
struct StateHold: Equatable { var part: ScenePartID; var state: Int }

/// 部件的状态机：几种状态，和从一种换到另一种的条件。格式见 core/render/themes/README.md
extension SceneStudio {
    static let maxStates = 12, maxStateMoves = 32

    // MARK: 状态

    var states: [SceneJSON] { prop(["states"])?.items ?? [] }
    var stateNames: [String] { states.map { $0["name"]?.string ?? "" } }
    var stateMoves: [SceneJSON] { prop(["next"])?.items ?? [] }

    /// 正在编辑哪个状态，画布上就停在哪个。nil 为照切换条件自己走
    var shownState: Int? {
        get { heldState.flatMap { $0.part == part && states.indices.contains($0.state) ? $0.state : nil } }
        set { heldState = newValue.flatMap { i in part.map { StateHold(part: $0, state: i) } } }
    }
    var stateHold: StateHold? { shownState == nil ? nil : heldState }

    func inState(_ path: [String]) -> Bool { path.count > 2 && (path[0] == "states" || path[0] == "next") }

    /// 引擎只收整张表，改其中一项时在这边改好再写回去
    func setInState(_ path: [String], _ v: SceneJSON?) {
        guard let i = Int(path[1]), var list = prop([path[0]])?.items, list.indices.contains(i) else { return }
        func put(_ node: SceneJSON, _ rest: ArraySlice<String>) -> SceneJSON {
            guard let key = rest.first else { return node }
            var node = node.isObject ? node : .object([])
            node[key] = rest.count == 1 ? v : put(node[key] ?? .object([]), rest.dropFirst())
            return node
        }
        list[i] = put(list[i], path.dropFirst(2))
        write([path[0]: .array(list)])
    }

    private func write(_ tables: KeyValuePairs<String, SceneJSON?>) {
        guard let p = part, editable else { return }
        edit { d in for (key, v) in tables { d.setProp(p, [key], v) } }
    }

    /// 加上时给一套看得出来的：平时不动，换选时跳一下再回来。灯光挪一点看不出来，改为闪亮
    func setStates(on: Bool) {
        heldState = nil
        guard on else { return write(["next": nil, "states": nil]) }
        let rest = String(localized: "待机"), jump = part?.kind == .light ? String(localized: "闪亮") : String(localized: "跳跃")
        let look: (String, SceneJSON) = part?.kind == .light ? ("bright", .number(2)) : ("move", .numbers([0, -6]))
        write(["states": .array([.fields(["name": .string(rest)]), .fields(["name": .string(jump), look.0: look.1, "ease": .number(0.1)])]),
               "next": .array([.fields(["from": .string(rest), "on": .string("select"), "to": .string(jump)]),
                               .fields(["from": .string(jump), "on": .string("end"), "to": .string(rest)])])])
    }

    private func freeName(_ base: String) -> String {
        let used = Set(stateNames)
        return used.contains(base) ? (2...).lazy.map { "\(base) \($0)" }.first { !used.contains($0) }! : base
    }

    /// 照着正在编辑的那个再加一个
    func addState() {
        guard states.count < Self.maxStates else { return }
        var next = shownState.map { states[$0] } ?? .object([])
        let name = freeName(shownState.map { stateNames[$0] } ?? String(localized: "状态"))
        next = .object([.init(key: "name", value: .string(name))] + next.fields.filter { $0.key != "name" })
        write(["states": .array(states + [next])])
        shownState = states.count - 1
    }

    /// 至少留一个。提到它的切换一起去掉
    func removeState(_ i: Int) {
        guard states.count > 1, states.indices.contains(i) else { return }
        let name = stateNames[i]
        var all = states
        all.remove(at: i)
        write(["states": .array(all), "next": .array(stateMoves.filter { $0["from"]?.string != name && $0["to"]?.string != name })])
        shownState = min(i, all.count - 1)
    }

    func renameState(_ i: Int, _ text: String) {
        let name = String(text.trimmingCharacters(in: .whitespacesAndNewlines).prefix(20))
        guard states.indices.contains(i), !name.isEmpty, name != stateNames[i] else { return }
        let old = stateNames[i], new = freeName(name)
        var all = states
        all[i]["name"] = .string(new)
        write(["states": .array(all), "next": .array(stateMoves.map { m in
            var m = m
            for key in ["from", "to"] where m[key]?.string == old { m[key] = .string(new) }
            return m
        })])
    }

    /// 起始状态排在第一个
    func startWithState(_ i: Int) {
        guard states.indices.contains(i), i > 0 else { return }
        var all = states
        all.insert(all.remove(at: i), at: 0)
        write(["states": .array(all)])
        shownState = 0
    }

    // MARK: 切换

    /// 换状态的条件。after 另外带秒数，leave 只有挂在每个候选上才会发生
    var stateCues: [(id: String, title: String)] {
        [("type", String(localized: "输入")), ("select", String(localized: "切换候选"))] + (anchor == "item" ? [("leave", String(localized: "取消选中"))] : [])
            + [("page", String(localized: "翻页")), ("appear", String(localized: "出现")), ("end", String(localized: "播放结束")), ("after", String(localized: "延时"))]
    }

    func addStateMove() {
        guard stateMoves.count < Self.maxStateMoves, let first = stateNames.first else { return }
        let from = shownState.map { stateNames[$0] } ?? first
        let to = from == first ? stateNames.dropFirst().first ?? first : first
        write(["next": .array(stateMoves + [.fields(["from": .string(from), "on": .string("type"), "to": .string(to)])])])
    }
    func removeStateMove(_ i: Int) {
        guard stateMoves.indices.contains(i) else { return }
        var all = stateMoves
        all.remove(at: i)
        write(["next": .array(all)])
    }
    /// 几条都对得上时先看上面的
    func raiseStateMove(_ i: Int) {
        guard i > 0, stateMoves.indices.contains(i) else { return }
        var all = stateMoves
        all.swapAt(i, i - 1)
        write(["next": .array(all)])
    }

    func moveCue(_ i: Int) -> String { stateMoves.indices.contains(i) ? stateMoves[i]["on"]?.string ?? "after" : "after" }
    func setMoveCue(_ i: Int, _ cue: String) {
        guard stateMoves.indices.contains(i), cue != moveCue(i) else { return }
        var all = stateMoves
        all[i]["on"] = cue == "after" ? nil : .string(cue)
        all[i]["after"] = cue == "after" ? .number(3) : nil
        write(["next": .array(all)])
    }
    /// 空的起点为任意状态
    func setMoveEnd(_ i: Int, _ key: String, _ name: String) { setProp(["next", "\(i)", key], name.isEmpty ? nil : .string(name)) }

    // MARK: 状态的画面

    /// 界面上从 1 数起，连着的写成 1-4
    func stateFrames(_ i: Int) -> String {
        guard let list = prop(["states", "\(i)", "frames"])?.items.compactMap({ $0.double.map { Int($0) + 1 } }) else { return spriteFrames > 1 ? "1-\(spriteFrames)" : "1" }
        return Self.frameText(list)
    }
    func setStateFrames(_ i: Int, _ text: String) {
        guard let list = Self.frameList(text, most: spriteFrames) else { return }
        setProp(["states", "\(i)", "frames"], .numbers(list.map { Double($0 - 1) }))
    }

    static func frameText(_ list: [Int]) -> String {
        var out: [String] = [], i = 0
        while i < list.count {
            var j = i
            while j + 1 < list.count, list[j + 1] == list[j] + 1 { j += 1 }
            out.append(j - i > 1 ? "\(list[i])-\(list[j])" : list[i...j].map(String.init).joined(separator: ", "))
            i = j + 1
        }
        return out.joined(separator: ", ")
    }
    /// 写得不对时为 nil
    static func frameList(_ text: String, most: Int) -> [Int]? {
        var out: [Int] = []
        for word in text.split(whereSeparator: { ",，、 ".contains($0) }) {
            let ends = word.split(separator: "-", omittingEmptySubsequences: false).map { Int($0) }
            guard (1...2).contains(ends.count), let a = ends.first ?? nil, let b = ends.last ?? nil, (1...most).contains(a), (1...most).contains(b) else { return nil }
            out += a <= b ? Array(a...b) : (b...a).reversed()
        }
        return out.isEmpty || out.count > 64 ? nil : out
    }

    /// 图片接在已有的帧后面，给这个状态用
    func importStateArt(_ i: Int, _ url: URL) {
        guard let p = part, p.kind == .sprite, let scene else { return }
        do {
            var next = scene
            let art = try SpriteArt(url)
            guard try art.give(to: i, of: p, in: &next) else { return }
            edit { $0 = next }
        } catch {
            store.notice(String(localized: "贴图导入失败：\(error.localizedDescription)"), .error)
        }
    }
}

extension SpriteArt {
    static let maxTotal = 64

    /// 整个换掉一个贴图的画面
    func replace(_ p: ScenePartID, in d: inout SceneDocument) {
        let many = frames.count > 1
        d.setProp(p, ["palette"], palette)
        d.setProp(p, many ? ["rows"] : ["frames"], nil)
        d.setProp(p, many ? ["frames"] : ["rows"], many ? .array(frames) : frames[0])
        d.setProp(p, ["fps"], many ? .number(fps) : nil)
    }

    /// 接在已有的帧后面，给第 i 个状态用。没有这个状态时返回 false
    func give(to i: Int, of p: ScenePartID, in d: inout SceneDocument) throws -> Bool {
        var list = d.prop(p, ["states"])?.items ?? []
        guard list.indices.contains(i), let colors = d.prop(p, ["palette"]) else { return false }
        let own = d.prop(p, ["frames"])?.items ?? d.prop(p, ["rows"]).map { [$0] } ?? [], all = try joined(to: own, colors)
        // 没写用哪几帧的原来是全部，先写明，免得把新的也算进去
        for k in list.indices where list[k]["frames"] == nil { list[k]["frames"] = .numbers(own.indices.map(Double.init)) }
        list[i]["frames"] = .numbers((own.count..<all.frames.count).map(Double.init))
        list[i]["fps"] = all.fps > 0 ? .number(all.fps) : nil
        d.setProp(p, ["states"], nil)
        d.setProp(p, ["palette"], all.palette)
        d.setProp(p, ["rows"], nil)
        d.setProp(p, ["frames"], .array(all.frames))
        d.setProp(p, ["states"], .array(list))
        return true
    }

    /// 接在已有的帧后面：颜色并成一套，大小不同时四周补空，原来的画面不挪位置
    func joined(to own: [SceneJSON], _ colors: SceneJSON) throws -> SpriteArt {
        var out = self, merged = colors.fields
        guard own.count + frames.count <= Self.maxTotal else { throw Failure(errorDescription: String(localized: "一个贴图最多 \(Self.maxTotal) 帧。")) }
        var letters: [Character: Character] = [:], free = Self.letters.filter { l in !merged.contains { $0.key == String(l) } }
        for f in palette.fields {
            guard let from = f.key.first else { continue }
            if let same = merged.first(where: { $0.value.string?.uppercased() == f.value.string?.uppercased() })?.key.first { letters[from] = same; continue }
            guard merged.count < Self.maxColors, !free.isEmpty else { throw Failure(errorDescription: String(localized: "合并后的颜色数超过上限（\(Self.maxColors) 种）。")) }
            letters[from] = free.removeFirst()
            merged.append(.init(key: String(letters[from]!), value: f.value))
        }
        func rows(_ f: SceneJSON) -> [String] { f.items.compactMap(\.string) }
        let old = own.map(rows), new = frames.map { rows($0).map { String($0.map { letters[$0] ?? "." }) } }
        func size(_ all: [[String]]) -> (Int, Int) { (all.flatMap { $0 }.map(\.count).max() ?? 0, all.map(\.count).max() ?? 0) }
        let (ow, oh) = size(old), (nw, nh) = size(new)
        // 两边各补一样多，原来的中心才不动
        let w = ow + (max(0, nw - ow) + 1) / 2 * 2, h = oh + (max(0, nh - oh) + 1) / 2 * 2
        guard w <= Self.maxWidth, h <= Self.maxHeight else { throw Failure(errorDescription: String(localized: "图片尺寸过大，无法与现有帧合并。")) }
        func pad(_ f: [String]) -> SceneJSON {
            let fw = f.map(\.count).max() ?? 0, left = (w - fw) / 2, top = (h - f.count) / 2
            func dots(_ n: Int) -> String { String(repeating: ".", count: max(0, n)) }
            return .array((0..<h).map { y in
                let row = f.indices.contains(y - top) ? f[y - top] : ""
                return .string(dots(left) + row + dots(w - left - row.count))
            })
        }
        out.palette = .object(merged)
        out.frames = (old + new).map(pad)
        return out
    }
}
