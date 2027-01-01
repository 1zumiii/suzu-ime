import Foundation

extension ThemeWorkshop {
    // 场景和外观必须一起恢复。模型按内容命名，保留在草稿目录内，历史只存引用。
    private struct Snapshot: Codable, Equatable {
        let scene: String
        let settings: Data

        init(_ draft: Draft) throws {
            scene = draft.scene.text
            let encoder = JSONEncoder()
            encoder.outputFormatting = .sortedKeys
            settings = try encoder.encode(draft.settings)
        }

        func restore(in draft: Draft) throws {
            let look = try JSONDecoder().decode(AppearanceSettings.self, from: settings)
            guard look.sceneTheme == draft.scene.id, let doc = SceneDocument(id: draft.scene.id, text: scene) else {
                throw Failure("历史记录与当前草稿不匹配")
            }
            try Draft(name: draft.name, folder: draft.folder, settings: look, scene: doc).write()
        }
    }

    private struct History: Codable {
        struct Entry: Codable {
            let operation: String
            let snapshot: Snapshot
        }
        var entries: [Entry]
        var cursor = 0

        init(_ current: Snapshot, file: URL) throws {
            if FileManager.default.fileExists(atPath: file.path) {
                let saved = try PropertyListDecoder().decode(Self.self, from: Data(contentsOf: file))
                guard saved.entries.indices.contains(saved.cursor) else { throw Failure("草稿历史记录损坏") }
                if saved.entries[saved.cursor].snapshot == current { self = saved; return }
            }
            // 旧版工具或外部编辑器改过草稿，不能把不相关的历史套到当前内容上。
            entries = [Entry(operation: "起点", snapshot: current)]
        }

        mutating func append(_ snapshot: Snapshot, operation: String) {
            entries.removeSubrange((cursor + 1)...)
            entries.append(Entry(operation: operation, snapshot: snapshot))
            if entries.count > 101 { entries.removeFirst() }
            cursor = entries.count - 1
        }

        func save(_ file: URL) throws {
            let encoder = PropertyListEncoder()
            encoder.outputFormat = .binary
            try encoder.encode(self).write(to: file, options: .atomic)
        }

        var summary: String {
            let past = entries.dropFirst().prefix(cursor).reversed().map(\.operation)
            let future = entries.dropFirst(cursor + 1).map(\.operation)
            func group(_ title: String, _ items: [String]) -> String {
                (["可\(title) \(items.count) 步"] + items.enumerated().map { "\($0.offset + 1). \($0.element)" }).joined(separator: "\n")
            }
            return group("撤销", past) + "\n" + group("重做", future)
        }
    }

    // 同一草稿可能由多个 MCP 进程同时打开。锁覆盖读取、修改和写入历史。
    func withDraftLock<T>(_ name: String, _ body: () throws -> T) throws -> T {
        let path = try folder(name).appendingPathComponent(".history.lock").path
        let fd = Darwin.open(path, O_CREAT | O_RDWR | O_NOFOLLOW, 0o600)
        guard fd >= 0 else { throw Failure("无法打开草稿“\(name)”，请检查草稿名和目录权限") }
        defer { close(fd) }
        guard flock(fd, LOCK_EX | LOCK_NB) == 0 else { throw Failure("草稿正在修改，请稍后重试") }
        return try body()
    }

    private func historyLabel(_ operation: String, _ args: SceneJSON) -> String {
        let keys: [String]
        switch operation {
        case "edit":
            keys = args["ops"]?.items.compactMap { $0["op"]?.string } ?? []
        case "set":
            keys = args["values"]?.fields.map { field in
                field.value.double == nil ? field.key : "\(field.key)=\(field.value.text(indented: false))"
            } ?? []
        case "import":
            return args["file"]?.string?.lowercased().hasSuffix(".glb") == true ? "import 模型" : "import 贴图"
        default: return "write 替换场景"
        }
        let suffix = keys.count > 3 ? " 等 \(keys.count) 项" : ""
        return operation + " " + keys.prefix(3).joined(separator: "、") + suffix
    }

    func record<T>(_ name: String, operation: String, args: SceneJSON, _ body: () throws -> T) throws -> T {
        let draft = try open(name), file = draft.folder.appendingPathComponent("history.plist")
        let before = try Snapshot(draft)
        var history = try History(before, file: file)
        do {
            let result = try body()
            let after = try Snapshot(open(name))
            if before != after {
                history.append(after, operation: historyLabel(operation, args))
                try history.save(file)
            }
            return result
        } catch {
            if (try? Snapshot(open(name))) != before { try before.restore(in: draft) }
            throw error
        }
    }

    func history(_ name: String, action: String, steps: Int) throws -> String {
        let draft = try open(name), file = draft.folder.appendingPathComponent("history.plist")
        let before = try Snapshot(draft)
        var history = try History(before, file: file)
        if action == "list" { return history.summary }
        let target = history.cursor + (action == "undo" ? -steps : steps)
        guard history.entries.indices.contains(target) else { throw Failure("指定步数超出范围。\n" + history.summary) }
        do {
            try history.entries[target].snapshot.restore(in: draft)
            history.cursor = target
            try history.save(file)
        } catch {
            if (try? Snapshot(open(name))) != before { try before.restore(in: draft) }
            throw error
        }
        return "已\(action == "undo" ? "撤销" : "重做") \(steps) 步。\n" + history.summary
    }
}
