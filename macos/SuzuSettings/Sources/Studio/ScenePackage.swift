import CryptoKit
import Foundation

/// 一个可用的场景主题
struct SceneThemeInfo: Equatable, Identifiable, Sendable {
    /// 主题自己的颜色；主题没有指定的为 nil
    struct Colors: Equatable, Sendable { var panel, selected, text, selectedText, label, comment: String? }

    let id: String           // 不含扩展名的文件名，写进 appearance.json 的 sceneTheme
    var name: String
    var colors = Colors()
    /// 颜色跟随用户的配色
    var followsUserColors = false
    /// 主题里有会动的内容，动画速度才有意义
    var moves = false

    init(id: String, name: String) { self.id = id; self.name = name }

    /// 由主题内容读出显示名称和颜色。内容有误时按文件名列出，选中后画布会说明
    init(id: String, text: String) {
        self.init(id: id, name: id)
        guard let root = SceneJSON.parse(text) else { return }
        if let n = root["name"]?.string, !n.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty { name = n }
        followsUserColors = root["colors"]?.string == "user"
        moves = root["pixel"] != nil || Self.moves(root)
        guard !followsUserColors else { return }
        func label(_ key: String) -> String? { SceneHex.normalize(root["text"]?[key]?.string) }
        colors = Colors(panel: Self.mainColor(root, .panel) ?? Self.mainColor(root, .item) ?? Self.pixelColor(root, "wall", 1),
                        selected: Self.mainColor(root, .selected) ?? Self.pixelColor(root, "liquid", 4),
                        text: label("text"), selectedText: label("selected"), label: label("label"), comment: label("comment"))
    }

    /// 一个部位的主色，算法与 scene_theme.cpp 相同：自发光材质取发光的颜色，不透明度并入颜色
    private static func mainColor(_ root: SceneJSON, _ slot: SceneSlot) -> String? {
        guard let name = root["slots"]?[slot.rawValue]?["material"]?.string, let m = root["materials"]?[name] else { return nil }
        let hex = SceneHex.normalize(m["emission"]?["color"]?.string ?? m["base"]?.string)
        guard let hex, hex.count == 7 else { return hex }
        let opacity = (m["opacity"]?.double ?? 1).clamped(to: 0...1)
        return SceneHex.normalize(hex + String(format: "%02X", Int(opacity * 255 + 0.5)))
    }

    /// 像素装置没有材质，取容器所用色阶里的一级，与 scene_theme.cpp 相同
    private static func pixelColor(_ root: SceneJSON, _ role: String, _ step: Int) -> String? {
        guard let pixel = root["pixel"], let name = pixel["vessel"]?[role]?.string, let colors = pixel["ramps"]?[name]?["colors"]?.items, colors.indices.contains(step) else { return nil }
        return SceneHex.normalize(colors[step].string)
    }

    private static func moves(_ e: SceneJSON) -> Bool {
        func turns(_ v: SceneJSON) -> Bool { v.double.map { $0 != 0 } ?? v.items.contains(where: turns) }
        if case .array(let a) = e { return a.contains(where: moves) }
        guard e.isObject, e["hidden"]?.bool != true else { return false }
        return e.fields.contains { f in
            f.key == "motion" || f.key == "pulse" || ((f.key == "spin" || f.key == "speed") && turns(f.value)) || moves(f.value)
        }
    }

    /// 用户目录和应用包里的全部场景，同名时用户目录优先
    static func list(userDataDir: URL) -> [SceneThemeInfo] {
        var found: [String: SceneThemeInfo] = [:]
        for dir in SceneFiles.directories(userDataDir) {
            for name in (try? FileManager.default.contentsOfDirectory(atPath: dir.path)) ?? [] where name.hasSuffix(".json") {
                let id = String(name.dropLast(5))
                guard !id.isEmpty, SceneFiles.isPlainName(id), found[id] == nil else { continue }
                let text = SceneFiles.read(dir.appendingPathComponent(name), limit: SceneFiles.maxThemeBytes).map { String(decoding: $0, as: UTF8.self) }
                found[id] = SceneThemeInfo(id: id, text: text ?? "")
            }
        }
        return sorted(Array(found.values))
    }

    static func sorted(_ list: [SceneThemeInfo]) -> [SceneThemeInfo] {
        list.sorted {
            let order = $0.name.localizedStandardCompare($1.name)
            return order == .orderedSame ? $0.id < $1.id : order == .orderedAscending
        }
    }
}

/// 外观包里的场景：编号、原样内容和它用到的模型（文件名到内容）。应用包自带的模型不打进包
struct PackagedScene: Sendable {
    let id: String
    let raw: Data
    let models: [String: Data]

    var text: String { String(decoding: raw, as: UTF8.self) }
    /// 包内路径到内容
    var files: [String: Data] {
        var out = ["\(SceneFiles.directoryName)/\(id).json": raw]
        for (name, data) in models { out["\(SceneFiles.directoryName)/\(name)"] = data }
        return out
    }

    enum Failure: LocalizedError {
        case invalid, missingModel
        var errorDescription: String? {
            switch self {
            case .invalid: String(localized: "主题包中的场景无效")
            case .missingModel: String(localized: "缺少场景所需的模型文件")
            }
        }
    }

    /// 从外观包里读，read 按包内路径取内容。包里没有时返回 nil
    init?(id: String, read: (_ path: String, _ limit: Int) throws -> Data?) throws {
        guard !id.isEmpty, SceneFiles.isPlainName(id),
              let raw = try read("\(SceneFiles.directoryName)/\(id).json", SceneFiles.maxThemeBytes) else { return nil }
        guard let doc = SceneDocument(id: id, text: String(decoding: raw, as: UTF8.self)) else { throw Failure.invalid }
        var models: [String: Data] = [:]
        for name in doc.modelFiles {
            guard SceneFiles.isPlainName(name), name.hasSuffix(".glb") else { throw Failure.invalid }
            // 应用包自带的模型不在包里，装的时候再确认本机有
            models[name] = try read("\(SceneFiles.directoryName)/\(name)", SceneFiles.maxModelBytes)
        }
        (self.id, self.raw, self.models) = (id, raw, models)
    }

    /// 收集用户目录里要打包的场景；是内置场景或文件不在时返回 nil
    static func collect(id: String, in userDataDir: URL) throws -> PackagedScene? {
        let dir = SceneFiles.directory(in: userDataDir)
        guard let scene = try PackagedScene(id: id, read: { path, limit in
            SceneFiles.read(dir.appendingPathComponent((path as NSString).lastPathComponent), limit: limit)
        }) else { return nil }
        for name in SceneDocument(id: id, text: scene.text)?.modelFiles ?? []
        where scene.models[name] == nil && SceneFiles.find(name, in: SceneFiles.directories(userDataDir)) == nil {
            throw Failure.missingModel
        }
        return scene
    }

    /// 打进外观包时用的编号。草稿的编号只在本机有意义，按内容起一个自己场景的编号，同样的内容每次打出的包相同
    var exported: PackagedScene {
        let identity = SceneIdentity(id)
        guard identity.owner == .draft else { return self }
        let hash = SHA256.hash(data: raw).prefix(3).map { String(format: "%02x", $0) }.joined()
        return PackagedScene(id: "my-\(identity.baseID)-\(hash)", raw: raw, models: models)
    }

    private init(id: String, raw: Data, models: [String: Data]) { (self.id, self.raw, self.models) = (id, raw, models) }

    /// 装进用户目录，返回编号。总是存成自己的一份，不会盖掉内置的或已有的场景；已经有内容相同的（只是改过名也算）就直接用，
    /// 反复应用同一个外观不会越存越多。created 是这次新写的场景文件，供后续步骤失败时清理
    func install(in userDataDir: URL) throws -> (id: String, created: URL?) {
        guard let packed = SceneDocument(id: id, text: text) else { throw Failure.invalid }
        if packed.owner == .original, isInstalled(packed, in: userDataDir) { return (id, nil) }
        let dir = SceneFiles.directory(in: userDataDir), scene = try localized(packed, in: userDataDir)
        let content = scene.textWithoutName
        let prefix = "my-\(scene.baseID)-", draft = "draft-\(scene.baseID).json"
        for file in ((try? FileManager.default.contentsOfDirectory(atPath: dir.path)) ?? []).sorted()
        where file == draft || (file.hasPrefix(prefix) && file.hasSuffix(".json")) {
            let id = String(file.dropLast(5))
            if let raw = SceneFiles.read(dir.appendingPathComponent(file), limit: SceneFiles.maxThemeBytes),
               let have = SceneDocument(id: id, text: String(decoding: raw, as: UTF8.self)), have.owner != .original, have.textWithoutName == content {
                return (id, nil)
            }
        }
        let own = scene.saved(as: SceneDocument.uniqueName(scene.name, taken: SceneThemeInfo.list(userDataDir: userDataDir).map(\.name)))
        return (own.id, try own.write(in: dir))
    }

    /// 模型存进用户目录，场景里换成存下的文件名
    private func localized(_ packed: SceneDocument, in userDataDir: URL) throws -> SceneDocument {
        var scene = packed
        for name in packed.modelFiles {
            if let data = models[name] {
                scene.renameFile(name, to: try SceneModels.save(data, in: SceneFiles.directory(in: userDataDir)))
            } else if SceneFiles.find(name, in: SceneFiles.directories(userDataDir)) == nil {
                throw Failure.missingModel
            }
        }
        return scene
    }

    /// 主题库的卡片用：总是写在同一个编号下，已有的直接换掉。undo 还原成写之前
    func place(in userDataDir: URL, slot: String) throws -> (id: String, undo: () -> Void) {
        guard let packed = SceneDocument(id: id, text: text) else { throw Failure.invalid }
        let dir = SceneFiles.directory(in: userDataDir), scene = try localized(packed, in: userDataDir)
        let target = scene.saved(as: scene.name, slot: slot).id
        let taken = SceneThemeInfo.list(userDataDir: userDataDir).filter { $0.id != target }.map(\.name)
        let own = scene.saved(as: SceneDocument.uniqueName(scene.name, taken: taken), slot: slot)
        let url = dir.appendingPathComponent(target + ".json"), old = try? Data(contentsOf: url)
        try own.write(in: dir)
        return (target, {
            if let old { try? old.write(to: url, options: .atomic) } else { try? FileManager.default.removeItem(at: url) }
        })
    }

    /// 卡片引用的内置场景：也放进卡片自己的那份里，改起来不会动到共用的草稿
    static func builtin(id: String, in userDataDir: URL) -> PackagedScene? {
        guard !id.isEmpty, let raw = SceneFiles.find(id + ".json", in: SceneFiles.directories(userDataDir))
            .flatMap({ SceneFiles.read($0, limit: SceneFiles.maxThemeBytes) }),
            SceneDocument(id: id, text: String(decoding: raw, as: UTF8.self)) != nil else { return nil }
        return PackagedScene(id: id, raw: raw, models: [:])
    }

    /// 本机已有同编号的只读场景，内容和模型都一样：直接用它，不再存一份
    private func isInstalled(_ scene: SceneDocument, in userDataDir: URL) -> Bool {
        let dirs = SceneFiles.directories(userDataDir)
        guard let have = SceneFiles.find(id + ".json", in: dirs)
            .flatMap({ SceneFiles.read($0, limit: SceneFiles.maxThemeBytes) })
            .flatMap({ SceneDocument(id: id, text: String(decoding: $0, as: UTF8.self)) }),
            have.textWithoutName == scene.textWithoutName else { return false }
        return scene.modelFiles.allSatisfy { name in
            guard let file = SceneFiles.find(name, in: dirs) else { return false }
            guard let packed = models[name] else { return true }   // 应用包自带的模型不在包里
            return SceneFiles.read(file, limit: SceneFiles.maxModelBytes) == packed
        }
    }
}

extension SceneDocument {
    @discardableResult
    func write(in dir: URL) throws -> URL {
        try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        let url = dir.appendingPathComponent(id + ".json")
        try data.write(to: url, options: .atomic)
        return url
    }
}

/// 用户导入的 .glb 模型：复制到用户目录 scenes/ 下，文件名取内容的指纹，同一个模型只存一份。
/// 只管理自己起的名字，用户手动放进去的文件不动
enum SceneModels {
    /// 引擎检查一个模型，返回 nil 表示可用，否则是原因
    static func check(_ data: Data) -> String? {
        var error = [CChar](repeating: 0, count: 256)
        let ok = data.withUnsafeBytes { suzu_render_check_model($0.bindMemory(to: UInt8.self).baseAddress, $0.count, &error, error.count) }
        return ok != 0 ? nil : String(decoding: error.prefix { $0 != 0 }.map(UInt8.init(bitPattern:)), as: UTF8.self)
    }

    /// 引擎给出的原因，换成用户能照着改的说法
    static func explain(_ reason: String) -> String {
        func has(_ words: String...) -> Bool { words.contains { reason.contains($0) } }
        if has("transmission") { return String(localized: "透光材质暂不支持贴图。请去掉透光属性上的贴图后再导出。") }
        if has("too large") { return String(localized: "贴图过大。请将贴图缩小到 2048 像素以内后再导出。") }
        if has("embedded") { return String(localized: "贴图不在文件中。请在导出时选择将贴图一并打包。") }
        if has("has no textures") { return String(localized: "文件中没有贴图。") }
        if has("TEXCOORD", "texture coordinate") { return String(localized: "模型缺少贴图坐标。请在建模软件中展开 UV 后再导出。") }
        if has("texture", "image") { return String(localized: "无法读取模型的贴图。请改用 PNG 或 JPEG 格式后再导出。") }
        if has("overlapping") { return String(localized: "模型中重叠的面过多，可能导致渲染卡顿。请删除内部面和重复面后再导出。") }
        if has("too many", "out of bounds") { return String(localized: "模型超出复杂度限制（最多支持 2 万个顶点和 2 万个三角面）。请减面后再导出。") }
        if has("skinning") { return String(localized: "暂不支持带骨骼的模型。请应用骨架修改器后再导出。") }
        if has("extension") { return String(localized: "模型使用了暂不支持的扩展（如压缩）。请在导出时关闭压缩。") }
        if has("no triangles", "no scene", "degenerate") { return String(localized: "文件中没有可显示的模型。") }
        return String(localized: "无效的 .glb 模型文件。")
    }

    /// 存进场景目录，返回文件名。已有相同内容时直接用
    static func save(_ data: Data, in dir: URL) throws -> String {
        let name = "model-" + SHA256.hash(data: data).map { String(format: "%02x", $0) }.joined().prefix(12) + ".glb"
        let url = dir.appendingPathComponent(name)
        if (try? url.resourceValues(forKeys: [.fileSizeKey]).fileSize) == data.count { return name }
        try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        try data.write(to: url, options: .atomic)
        return name
    }

    /// 删掉没有任何场景引用的已导入模型。有场景文件读不出来时什么也不删
    static func prune(in dir: URL, unsaved: [String]) {
        guard let names = try? FileManager.default.contentsOfDirectory(atPath: dir.path) else { return }
        let models = names.filter { $0.wholeMatch(of: /model-[0-9a-f]{12}\.glb/) != nil }
        guard !models.isEmpty else { return }
        var scenes = unsaved
        for name in names where name.hasSuffix(".json") {
            guard let text = try? String(contentsOf: dir.appendingPathComponent(name), encoding: .utf8) else { return }
            scenes.append(text)
        }
        for name in models where !scenes.contains(where: { $0.localizedCaseInsensitiveContains(name) }) {
            try? FileManager.default.removeItem(at: dir.appendingPathComponent(name))
        }
    }
}
