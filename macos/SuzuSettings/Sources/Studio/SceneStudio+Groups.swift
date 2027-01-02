import Foundation

/// 大纲“场景部件”里的一行，由编辑核心排好：分组的标题、部件，或者候选框的位置
struct SceneOutlineRow: Identifiable, Equatable {
    enum Kind { case group, part, box }
    var kind: Kind
    var group: String          // 所在的组，标题行为它自己；不在组里时为空
    var part: ScenePartID?
    var count = 0
    var id: String {
        switch kind {
        case .group: "group:" + group
        case .box: "box:" + group
        case .part: "part:\(part!.kind.rawValue):\(part!.index)"
        }
    }
}

/// 松手会落在哪里：放进一组，某一行的上面或下面，所有行之上或之下
enum OutlineDrop: Equatable {
    case into(String), beside(String, above: Bool), top, bottom

    /// 标题行是放进这一组，别的行看落在上半还是下半
    static func at(_ y: CGFloat, rows: [(row: SceneOutlineRow, frame: CGRect)]) -> OutlineDrop? {
        guard let first = rows.first, let last = rows.last else { return nil }
        if y < first.frame.minY { return .top }
        if y >= last.frame.maxY { return .bottom }
        guard let hit = rows.last(where: { $0.frame.minY <= y }) else { return nil }
        return hit.row.kind == .group ? .into(hit.row.group) : .beside(hit.row.id, above: y < hit.frame.midY)
    }
}

extension SceneDocument {
    var outline: [SceneOutlineRow] {
        (view["outline"]?.items ?? []).compactMap { r in
            let group = r["group"]?.string ?? ""
            switch r["row"]?.string {
            case "group": return .init(kind: .group, group: group, count: Int(r["count"]?.double ?? 0))
            case "box": return .init(kind: .box, group: group)
            default: return r["part"].flatMap(Self.id).map { .init(kind: .part, group: group, part: $0) }
            }
        }
    }
    var groups: [String] { root["groups"]?.items.compactMap(\.string) ?? [] }

    mutating func addGroup(_ name: String) { apply("group.add", ["group": .string(name)]) }
    mutating func renameGroup(_ name: String, to: String) { apply("group.rename", ["group": .string(name), "to": .string(to)]) }
    mutating func removeGroup(_ name: String, parts: Bool) { apply("group.remove", ["group": .string(name), "parts": .bool(parts)]) }
    /// near 为空时只归类，不动前后
    mutating func setGroup(_ p: ScenePartID, _ name: String, near: SceneJSON? = nil, front: Bool = true) {
        if let near {
            apply("part.group", ["part": Self.ref(p), "group": .string(name), "near": near, "side": .string(front ? "front" : "back")])
        } else {
            apply("part.group", ["part": Self.ref(p), "group": .string(name)])
        }
    }
}

/// 场景部件的分组。只管归类，放进一组不会改变画面
extension SceneStudio {
    var outlineRows: [SceneOutlineRow] { sceneActive ? scene?.outline ?? [] : [] }
    var partGroups: [String] { sceneActive ? scene?.groups ?? [] : [] }
    /// 单独算一步撤销，不和刚才的改动并在一起
    private func step(_ change: (inout SceneDocument) -> Void) {
        settle()
        edit(change)
    }
    func group(of p: ScenePartID) -> String { outlineRows.first { $0.part == p }?.group ?? "" }

    /// 新建一组并把 parts 放进去，返回它的名字
    @discardableResult
    func newGroup(_ parts: [ScenePartID] = []) -> String? {
        guard editable else { return nil }
        let name = SceneDocument.uniqueName(String(localized: "分组"), taken: partGroups)
        step { s in
            s.addGroup(name)
            for p in parts { s.setGroup(p, name) }
        }
        guard partGroups.contains(name) else { return nil }
        openPartGroups.insert(name)
        markedParts = []
        return name
    }

    /// 重名时加序号，返回实际的名字
    @discardableResult
    func renameGroup(_ name: String, to raw: String) -> String {
        let text = String(raw.trimmingCharacters(in: .whitespacesAndNewlines).prefix(20))
        guard editable, !text.isEmpty, text != name else { return name }
        let free = SceneDocument.uniqueName(text, taken: partGroups.filter { $0 != name })
        step { $0.renameGroup(name, to: free) }
        if openPartGroups.remove(name) != nil { openPartGroups.insert(free) }
        return free
    }

    /// 解散，部件留在原处；parts 为真时连部件一起删
    func removeGroup(_ name: String, parts: Bool) {
        guard editable else { return }
        if parts {   // 后面的部件序号会前移，先放开选择
            select(.scene)
            keptEffects = []
            markedParts = []
        }
        step { $0.removeGroup(name, parts: parts) }
        openPartGroups.remove(name)
    }

    func move(_ parts: [ScenePartID], to group: String) {
        guard editable else { return }
        step { s in for p in parts { s.setGroup(p, group) } }
        if !group.isEmpty { openPartGroups.insert(group) }
        markedParts = []
    }

    func deleteParts(_ parts: [ScenePartID]) {
        guard editable, !parts.isEmpty else { return }
        select(.scene)
        keptEffects = []
        markedParts = []
        step { s in for p in parts.sorted(by: { $0.index > $1.index }) { s.delete(p) } }
    }

    /// 在大纲里松手。放进标题只归类，放到行间时也改前后
    func drop(_ parts: [ScenePartID], _ at: OutlineDrop) {
        guard editable, let doc = scene else { return }
        let rows = outlineRows
        func ref(_ p: ScenePartID?) -> SceneJSON { p.map(SceneDocument.ref) ?? .numbers([0, 0]) }   // 没有部件的那一行是候选框
        var group = "", near: SceneJSON?, above = true
        switch at {
        case .into(let g): group = g
        case .top: near = doc.layers.first.map(ref)
        case .bottom: (near, above) = (doc.layers.last.map(ref), false)
        case .beside(let id, let over):
            guard let row = rows.first(where: { $0.id == id }) else { return }
            group = row.group
            if row.part?.kind == .light {   // 灯光没有前后，放到它旁边就是这一段的最前面
                near = group.isEmpty ? doc.layers.first.map(ref) : rows.first { $0.group == group && $0.part.map { $0.kind != .light } == true }.map { ref($0.part) }
            } else {
                (near, above) = (ref(row.part), over)
            }
        }
        if parts.contains(where: { SceneDocument.ref($0) == near }) { near = nil }   // 落在自己旁边：只看有没有换组
        // 放回原来那一格。组里的部件前后未必相邻，这时也不能越过组外的
        if case .beside(let id, let over) = at, parts.count == 1, let i = rows.firstIndex(where: { $0.part == parts[0] }),
           rows[i].group == group, case let k = over ? i + 1 : i - 1, rows.indices.contains(k), rows[k].id == id { return }
        let change: (inout SceneDocument) -> Void = { [group, near, above] s in
            var (near, above) = (near, above)
            for p in parts {
                s.setGroup(p, group, near: near, front: above)
                if near != nil, p.kind != .light { (near, above) = (SceneDocument.ref(p), false) }   // 余下的依次跟在后面
            }
        }
        // 放回原处不算改动
        var next = doc
        change(&next)
        guard next.outline != rows else { return }
        step(change)
        if !group.isEmpty { openPartGroups.insert(group) }
    }
}
