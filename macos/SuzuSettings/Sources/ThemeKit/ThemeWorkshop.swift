import Foundation

/// 给 AI 和脚本用的主题工作间。每份主题是一个独立的文件夹，和主题库的卡片同样的结构，
/// 不动用户正在用的外观；存进“我的主题”时总是新增一张。命令见 ThemeCommand
struct ThemeWorkshop {
    struct Failure: LocalizedError {
        let errorDescription: String?
        init(_ text: String) { errorDescription = text }
    }

    let userDataDir: URL
    var root: URL { userDataDir.appendingPathComponent("theme-drafts", isDirectory: true) }
    private var cards: URL { userDataDir.appendingPathComponent("gallery/themes", isDirectory: true) }

    /// 工作间里的一份主题
    struct Draft {
        let name: String
        let folder: URL
        var settings: AppearanceSettings
        var scene: SceneDocument

        /// 交给引擎检查。有错时说明在哪一项
        func load() throws -> SceneTheme {
            let dirs = SceneFiles.directories(folder)
            do {
                return try SceneTheme.load(scene.data) { name in SceneFiles.find(name, in: dirs).flatMap { SceneFiles.read($0, limit: SceneFiles.maxModelBytes) } }
            } catch let e as SceneTheme.LoadError { throw Failure("场景有误：\(e.reason)") }
        }

        func write() throws {
            guard scene.data.count <= SceneFiles.maxThemeBytes else { throw Failure("场景超过 \(SceneFiles.maxThemeBytes / 1024) KB") }
            _ = try load()
            try scene.write(in: SceneFiles.directory(in: folder))
            try settings.save(to: folder)
        }
    }

    // MARK: 打开与新建

    func folder(_ name: String) throws -> URL {
        let bad = CharacterSet(charactersIn: "/\\:").union(.controlCharacters)
        guard !name.isEmpty, name.count <= 40, !name.hasPrefix("."), name.rangeOfCharacter(from: bad) == nil,
              name.trimmingCharacters(in: .whitespacesAndNewlines) == name else { throw Failure("主题名要在 40 个字以内，不能有 / \\ :，也不能以点开头") }
        return root.appendingPathComponent(name, isDirectory: true)
    }

    func open(_ name: String) throws -> Draft {
        let dir = try folder(name)
        guard FileManager.default.fileExists(atPath: AppearanceSettings.fileURL(in: dir).path) else {
            throw Failure("没有叫“\(name)”的主题，先用 new 新建")
        }
        let s = AppearanceSettings.load(from: dir)
        guard let raw = SceneFiles.find(s.sceneTheme + ".json", in: [SceneFiles.directory(in: dir)]).flatMap({ SceneFiles.read($0, limit: SceneFiles.maxThemeBytes) }),
              let doc = SceneDocument(id: s.sceneTheme, text: String(decoding: raw, as: UTF8.self)) else { throw Failure("“\(name)”的场景文件读不出来") }
        return Draft(name: name, folder: dir, settings: s, scene: doc)
    }

    func draftNames() throws -> [String] {
        let fm = FileManager.default
        guard fm.fileExists(atPath: root.path) else { return [] }
        return try fm.contentsOfDirectory(at: root, includingPropertiesForKeys: [.isSymbolicLinkKey], options: .skipsHiddenFiles)
            .filter { url in
                (try? url.resourceValues(forKeys: [.isSymbolicLinkKey]).isSymbolicLink) == false &&
                    fm.fileExists(atPath: AppearanceSettings.fileURL(in: url).path)
            }.map(\.lastPathComponent).sorted()
    }

    func create(_ name: String, from card: String?, fromDraft source: String? = nil) throws -> Draft {
        guard card == nil || source == nil else { throw Failure("from 和 fromDraft 只能指定一项") }
        let dir = try folder(name), fm = FileManager.default
        guard !fm.fileExists(atPath: dir.path) else { throw Failure("已经有叫“\(name)”的主题了，换个名字") }
        var settings = AppearanceSettings.suzuDefault, models: [String: Data] = [:]
        var doc: SceneDocument
        if let source {
            let original = try open(source)
            guard let packed = try PackagedScene.collect(id: original.scene.id, in: original.folder) else {
                throw Failure("无法复制草稿“\(source)”的场景")
            }
            (settings, doc, models) = (original.settings, original.scene, packed.models)
        } else if let card {
            guard let src = library().first(where: { $0.name == card || $0.folder.lastPathComponent == card }) else {
                throw Failure("“我的主题”里没有“\(card)”")
            }
            settings = AppearanceSettings.load(from: src.folder)
            guard let packed = try PackagedScene.collect(id: settings.sceneTheme, in: src.folder), let have = SceneDocument(id: packed.id, text: packed.text) else {
                throw Failure("“\(card)”不是实时渲染的主题，不能照着改")
            }
            (doc, models) = (have, packed.models)
            settings = Self.withoutImages(settings)
        } else {
            guard let blank = SceneDocument.blank(settings), var root = SceneJSON.parse(blank.text) else { throw Failure("建不出空白场景") }
            // 空白场景跟随用户的配色。这里要做的是有自己颜色的主题，先放上一套能看清的
            root["colors"] = nil
            root["text"] = .fields(["text": .string("#3A3A3C"), "selected": .string("#1D4ED8"), "preedit": .string("#6B7280"), "label": .string("#8E8E93"),
                                    "comment": .string("#8E8E93"), "marker": .string("#8E8E93")])
            guard let own = SceneDocument(id: SceneDocument.blankID, text: root.text(indented: true)) else { throw Failure("建不出空白场景") }
            doc = own
            settings.sceneCustomColors = false
        }
        doc = doc.saved(as: name)
        settings.sceneTheme = doc.id
        let draft = Draft(name: name, folder: dir, settings: settings, scene: doc)
        do {
            let scenes = SceneFiles.directory(in: dir)
            try fm.createDirectory(at: scenes, withIntermediateDirectories: true)
            for (file, data) in models { try data.write(to: scenes.appendingPathComponent(file)) }
            try draft.write()
        } catch {
            try? fm.removeItem(at: dir)
            throw error
        }
        return draft
    }

    /// 背景图、挂件和边框图片不在这里改，照着别的主题起时去掉
    private static func withoutImages(_ s: AppearanceSettings) -> AppearanceSettings {
        var s = s
        s.decorationsEnabled = false
        (s.backgroundImage, s.backgroundSource, s.widgetImage, s.widgetSource, s.frameImage, s.frameSource) = ("", "", "", "", "", "")
        (s.framePieces, s.framePieceSources) = ([:], [:])
        for key in s.fillImages.keys {
            s.nodeStyles?[key] = nil
            s.nodeStyles?[String(key.dropLast("Image".count))] = nil
        }
        return s
    }

    static func meta(in card: URL) -> GalleryThemeMeta? {
        let decoder = JSONDecoder()
        decoder.dateDecodingStrategy = .iso8601
        return (try? Data(contentsOf: card.appendingPathComponent(GalleryThemeMeta.fileName))).flatMap { try? decoder.decode(GalleryThemeMeta.self, from: $0) }
    }

    /// “我的主题”里的卡片
    func library() -> [(name: String, folder: URL, scene: Bool, published: Bool)] {
        ((try? FileManager.default.contentsOfDirectory(at: cards, includingPropertiesForKeys: nil, options: .skipsHiddenFiles)) ?? []).compactMap { dir in
            guard let meta = Self.meta(in: dir) else { return nil }
            return (meta.name, dir, AppearanceSettings.load(from: dir).usesScene, meta.source == .gallery)
        }.sorted { $0.name.localizedStandardCompare($1.name) == .orderedAscending }
    }

    /// 能直接用的 3D 模型
    func models() -> [String] {
        SceneFiles.bundled.flatMap { try? FileManager.default.contentsOfDirectory(atPath: $0.path) }?.filter { $0.hasSuffix(".glb") }.sorted() ?? []
    }

    // MARK: 修改

    /// 依次做绘境里的操作，有一步做不了就都不改
    func edit(_ draft: inout Draft, ops: [SceneJSON]) throws {
        var text = draft.scene.text
        for (i, op) in ops.enumerated() {
            let reply = AppearanceCore.reply("scene.edit", ["scene": .string(text), "ops": .array([op])])
            guard let next = reply?["scene"]?.string else {
                throw Failure("第 \(i + 1) 步做不了，这一批都没有改：\(reply?["error"]?.string ?? "参数有误")。这一步是 \(op.text(indented: false))")
            }
            text = next
        }
        try replace(&draft, with: text)
    }

    /// 整份换掉
    func replace(_ draft: inout Draft, with text: String) throws {
        guard SceneJSON.parse(text)?.isObject == true else { throw Failure("不是有效的 JSON，或者有重复的键") }
        guard let doc = SceneDocument(id: draft.scene.id, text: text) else { throw Failure("不是有效的场景") }
        var next = draft
        next.scene = doc
        // 改过文字颜色后，整套颜色记在参数里。场景里新写的颜色要跟着换过去，不然写了不起作用
        if next.settings.sceneCustomColors {
            let was = SceneThemeInfo(id: doc.id, text: draft.scene.text).colors, now = SceneThemeInfo(id: doc.id, text: text).colors
            for (key, path) in SceneStudio.sceneColors {
                guard let hex = now[keyPath: path], hex != was[keyPath: path] else { continue }
                next.settings[keyPath: key] = hex
            }
        }
        try next.write()
        draft = next
    }

    /// 字号、间距、文字发光等不在场景里的参数
    struct Parameter: Sendable { let key: String, name: String, kind: String; let min: Double?, max: Double?; let options: [String], nested: Bool
        func value(in s: SceneJSON) -> SceneJSON? { nested ? s["nodeStyles"]?[key] : s[key] }
    }

    /// 有场景时还起作用的那些
    static let parameters: [Parameter] = {
        // 最后三类 Mac 只替 Windows 存着
        let skipped = ["border", "gradient", "background", "sheen", "shadow_", "highlight_shadow", "scene_", "highlight_color", "panel_", "ai_badge", "preedit_", "line_spacing"]
        let kept = ["scene_light", "scene_shadow", "scene_speed", "panel_padding", "panel_m"]
        return (AppearanceCore.call("schema", [:])?["keys"]?.items ?? []).compactMap { k in
            guard let key = k["key"]?.string, let mac = k["mac"]?.string, let kind = k["kind"]?.string, k["group"]?.string == "basic", kind != "file", kind != "scene",
                  NodeTable.byKey[mac] != nil || kept.contains(where: key.hasPrefix) || !skipped.contains(where: { key.contains($0) }) else { return nil }
            // 场景有自己的配色，其余颜色写在场景里
            if kind.hasSuffix("color"), NodeTable.byKey[mac] == nil { return nil }
            return Parameter(key: mac, name: key, kind: kind, min: k["min"]?.double, max: k["max"]?.double, options: k["options"]?.items.compactMap(\.string) ?? [], nested: k["nested"]?.bool ?? false)
        }
    }()

    static func json(_ s: AppearanceSettings) -> SceneJSON? {
        (try? JSONEncoder().encode(s)).flatMap { SceneJSON.parse(String(decoding: $0, as: UTF8.self)) }
    }
    private static func settings(_ json: SceneJSON) -> AppearanceSettings? {
        try? JSONDecoder().decode(AppearanceSettings.self, from: Data(json.text(indented: false).utf8))
    }

    private static func coerce(_ p: Parameter, _ v: SceneJSON) -> SceneJSON? {
        if v == .string("none"), NodeTable.byKey[p.key]?.follow != nil, p.kind == "optional_color" { return v }
        return AppearanceCore.call("coerce", ["key": .string(p.name), "value": v])?["value"]
    }

    func set(_ draft: inout Draft, _ values: [SceneJSON.Field]) throws -> [String] {
        guard var all = Self.json(draft.settings) else { return [] }
        var notes: [String] = [], styles = all["nodeStyles"] ?? .object([])
        func put(_ p: Parameter, _ v: SceneJSON?) { if p.nested { styles[p.key] = v } else { all[p.key] = v } }
        // 单独改一种文字的颜色之前，先把场景的整套颜色接过来，没改的看上去不变
        if !draft.settings.sceneCustomColors, values.contains(where: { NodeTable.byKey[$0.key]?.id == "color" }) {
            let colors = SceneThemeInfo(id: draft.scene.id, text: draft.scene.text).colors
            var s = draft.settings
            SceneStudio.adopt(SceneStudio.sceneColors.map { ($0.0, colors[keyPath: $0.1] ?? s[keyPath: $0.0]) }, in: &s)
            all = Self.json(s) ?? all
        }
        for v in values {
            guard let p = Self.parameters.first(where: { $0.key == v.key }) else { throw Failure("没有叫“\(v.key)”的参数，用 guide settings 查看") }
            if v.value == .null { put(p, nil); continue }
            guard let ok = Self.coerce(p, v.value) else { throw Failure("“\(v.key)”的取值不对") }
            if ok != v.value, ok.double != v.value.double || ok.double == nil { notes.append("\(p.key) 已收进范围：\(ok.text(indented: false))") }
            put(p, ok)
        }
        all["nodeStyles"] = styles
        guard let next = Self.settings(all) else { throw Failure("参数类型不对") }
        draft.settings = next.clamped()
        try draft.write()
        return notes
    }

    // MARK: 存进“我的主题”

    /// 总是新增一张，不改已有的，也不替用户换上
    /// 同一个主题再存一次时更新上次那张卡片，免得越存越多。用户改过或正在用的卡片不动，另存一张
    func save(_ draft: Draft, name: String, author: String) throws -> (id: String, updated: Bool) {
        _ = try draft.load()
        var doc = draft.scene
        doc.name = name
        let dirs = SceneFiles.directory(in: draft.folder)
        try doc.write(in: dirs)
        let fm = FileManager.default, record = draft.folder.appendingPathComponent("saved.json")
        let last = (try? String(contentsOf: record, encoding: .utf8)).flatMap(SceneJSON.parse)
        var id = UUID().uuidString.lowercased(), updated = false
        if let old = last?["id"]?.string, UUID(uuidString: old) != nil, let digest = last?["digest"]?.string,
           let card = Self.meta(in: cards.appendingPathComponent(old)), card.contentDigest == digest, card.name == name,
           old != UserDefaults.standard.string(forKey: ThemeLibraryStore.activeIdKey) {
            (id, updated) = (old, true)
        }
        // 先在旁边做好再换上去，中途失败时原来的卡片还在
        let staging = draft.folder.appendingPathComponent("saving", isDirectory: true), made = staging.appendingPathComponent(id), dest = cards.appendingPathComponent(id)
        defer { try? fm.removeItem(at: staging) }
        try ThemeArchive.snapshot(draft.settings, from: draft.folder).saveCard(id: id, name: name, author: ThemeVerification.sanitizedAuthor(author), in: staging)
        let digest = Self.meta(in: made)?.contentDigest
        if updated {
            _ = try fm.replaceItemAt(dest, withItemAt: made)
        } else {
            try fm.createDirectory(at: cards, withIntermediateDirectories: true)
            try fm.moveItem(at: made, to: dest)
        }
        if let digest { try? Data(SceneJSON.fields(["id": .string(id), "digest": .string(digest)]).text(indented: false).utf8).write(to: record) }
        return (id, updated)
    }
}
