import AppKit

/// 自检：场景文件的读写、绘境的编辑和撤销、材质、画布点选、外观包带场景。用例与 Windows 的 SuzuSettings.Tests 对应
@MainActor
enum SceneSelfCheck {
    struct Failure: LocalizedError {
        let detail: String, line: Int
        var errorDescription: String? { "场景（第 \(line) 行）：\(detail)" }
    }

    static func check(_ ok: Bool, _ detail: String, line: Int = #line) throws {
        if !ok { throw Failure(detail: detail, line: line) }
    }

    static func equal<T: Equatable>(_ a: T, _ b: T, line: Int = #line) throws {
        if a != b { throw Failure(detail: "应为 \(a)，实际 \(b)", line: line) }
    }

    private static let orbit = """
        {
          "version": 1, "name": "轨道",
          "materials": { "a": { "base": "#202040" } },
          "slots": { "panel": { "material": "a" } },
          "lights": [ { "name": "主灯", "position": [0.5, -1, 80], "color": "#FFEEDD" }, { "position": [0, 0, 40] } ],
          "models": [ { "file": "gem.glb", "position": [0.5, 0], "offset": [0, -6], "size": 30, "spin": [0, 40, 0] } ],
          "rings": [ { "size": [1.2, 1.4], "color": "#E5C687", "opacity": [0.7, 0.4], "speed": 10 } ]
        }
        """
    private static let cards = """
        {
          "version": 1, "name": "卡片", "template": "card_grid",
          "materials": {
            "cell": { "base": "#203040", "opacity": 0.8, "roughness": 0.6 },
            "lamp": { "base": "#0E3A48", "emission": { "color": "#35CDF7", "intensity": 1.2 }, "gradient": { "base": "#301060", "emission": { "color": "#A855F7" } } }
          },
          "slots": {
            "header": { "material": "cell" }, "item": { "material": "cell", "outline": { "colors": ["#111111", "#222222", "#333333"], "speed": 30 } },
            "selected": { "material": "lamp", "lift": 3 }
          },
          "lights": [ { "position": [0, 0, 40] } ]
        }
        """
    private static let main = ScenePartID(kind: .light, index: 0), second = ScenePartID(kind: .light, index: 1)
    private static let gem = ScenePartID(kind: .model, index: 0), ring = ScenePartID(kind: .ring, index: 0)

    /// 一台电脑的用户目录
    @MainActor
    final class Machine {
        let dir: URL
        let store: SettingsStore
        var studio: SceneStudio { store.studio }
        var scenes: URL { SceneFiles.directory(in: dir) }

        init(_ root: URL, scene: (id: String, text: String)? = nil, select: Bool = true, _ change: (inout AppearanceSettings) -> Void = { _ in }) throws {
            dir = root.appendingPathComponent(UUID().uuidString)
            try FileManager.default.createDirectory(at: SceneFiles.directory(in: dir), withIntermediateDirectories: true)
            var s = AppearanceSettings()
            if let scene {
                try scene.text.write(to: SceneFiles.directory(in: dir).appendingPathComponent(scene.id + ".json"), atomically: true, encoding: .utf8)
                if select { s.sceneTheme = scene.id }
            }
            change(&s)
            try s.save(to: dir)
            store = SettingsStore(userDataDir: dir, rimeDir: dir.appendingPathComponent("Rime")) { _ in }
            _ = store.studio
        }

        /// 存盘，并让连续改动到此为一步
        func save() { store.flushPendingAppearance(); studio.settle() }
        func files(_ suffix: String, _ prefix: String = "") -> [String] {
            ((try? FileManager.default.contentsOfDirectory(atPath: scenes.path)) ?? []).filter { $0.hasSuffix(suffix) && $0.hasPrefix(prefix) }.sorted()
        }
        /// 改出来的场景文件：草稿和自己保存的
        var own: [String] { files(".json", "draft-") + files(".json", "my-") }
        func saved(line: Int = #line) throws -> SceneDocument {
            guard own.count == 1, let text = try? String(contentsOf: scenes.appendingPathComponent(own[0]), encoding: .utf8),
                  let doc = SceneDocument(id: String(own[0].dropLast(5)), text: text) else { throw Failure(detail: "另存的场景有 \(own.count) 个", line: line) }
            return doc
        }
        var onDisk: AppearanceSettings { AppearanceSettings.load(from: dir) }

        func importModel(_ url: URL, _ check: @escaping @Sendable (Data) -> String?) {
            var done = false
            Task { await studio.importModel(url, check: check); done = true }
            while !done { RunLoop.main.run(mode: .default, before: Date(timeIntervalSinceNow: 0.02)) }
        }
        func use(_ zip: URL) throws {
            store.flushPendingAppearance()
            store.appearance = try ThemeArchive.read(zip).apply(in: dir, keepingOtherStyleOf: store.appearance)
        }
        func export(to zip: URL) throws {
            store.flushPendingAppearance()
            try ThemeArchive.export(store.appearance, from: dir, to: zip)
        }
    }

    static func run(in parent: URL) throws {
        try MainActor.assumeIsolated { try hovering() }
        let root = parent.appendingPathComponent("scenes-" + UUID().uuidString)
        try FileManager.default.createDirectory(at: root, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: root) }
        try json()
        try documents()
        let samples = try sampleThemes(root)
        try firstEdit(root)
        try parts(root)
        try layers(root)
        try MainActor.assumeIsolated { try groups(root) }
        try linkedRings(root, samples)
        try motion(root)
        try models(root)
        try MainActor.assumeIsolated { try refraction(root) }
        try MainActor.assumeIsolated { try textures(root) }
        try blankAndMaterials(root)
        try nodes(root)
        try styles(root)
        try partProps(root)
        try partStates(root)
        try boards(root)
        try boardsAndTexture(root)
        try details(root)
        // 像素装置只能写文件，绘境里没有对应的控件
        for t in samples where SceneJSON.parse(t.text)?["pixel"] == nil { try rebuild(t, root) }
        try canvas()
        try viewport()
        try packages(root)
        try themes(root)
        try autosave(root)
        try badPackages(root)
    }

    // MARK: 文件

    private static func json() throws {
        let text = #"{"a":1.50,"b":[1e2,-0,true,null],"c":{"x":"换\n行 \u00e9 \ud83d\ude00"}}"#
        guard var v = SceneJSON.parse(text) else { throw Failure(detail: "读不出 JSON", line: #line) }
        try equal(#"{"a":1.50,"b":[1e2,-0,true,null],"c":{"x":"换\n行 é 😀"}}"#, v.text(indented: false))
        v["b"] = nil
        v["d"] = .number(0.1)
        try equal("{\n  \"a\": 1.50,\n  \"c\": {\n    \"x\": \"换\\n行 é 😀\"\n  },\n  \"d\": 0.1\n}", v.text(indented: true))
        for bad in ["", "{", #"{"a":1,"a":2}"#, "[1,]", "01", "1.", "nul", #""\ud800""#, "{} x", "\"a\nb\""] {
            try check(SceneJSON.parse(bad) == nil, "接受了错误的 JSON：\(bad)")
        }
    }

    private static func documents() throws {
        for bad in ["{", "[]", #"{"lights":[1]}"#, #"{"rings":{}}"#] { try check(SceneDocument(id: "x", text: bad) == nil, "接受了错误的场景：\(bad)") }
        var s = SceneDocument(id: "orbit", text: orbit)!
        try equal(orbit, s.text)     // 没改过时原样写回
        try equal(["主灯", "灯光 2", "模型", "光环"], s.parts.map(s.name(of:)))
        let draft = s.draft, own = draft.saved(as: SceneDocument.uniqueName("轨道", taken: ["轨道", "轨道 2"]))
        try equal([.original, .draft, .own], [s.owner, draft.owner, own.owner])
        try equal(["draft-orbit", "orbit", "轨道"], [draft.id, draft.baseID, draft.name])
        try equal(["orbit", "轨道 3", "轨道"], [own.baseID, own.name, s.name])
        try check(own.saved(as: "x").baseID == "orbit" && SceneFiles.isPlainName(own.id), "另存的编号不对")
        try equal(s.textWithoutName, own.textWithoutName)

        func at(_ p: ScenePartID, _ key: String, _ i: Int) -> Double { s.number(p, key, 0, index: i) }
        s.move(gem, x: 330, y: -20, w: 300, h: 60)     // 右上角外面：贴着右边和上边，距离固定
        try equal([1, 0, 30, -20], [at(gem, "position", 0), at(gem, "position", 1), at(gem, "offset", 0), at(gem, "offset", 1)])
        s.move(gem, x: 75, y: 45, w: 300, h: 60)       // 里面：按比例，不再有固定距离
        try equal([0.25, 0.75], [at(gem, "position", 0), at(gem, "position", 1)])
        try check(!s.has(gem, "offset"), "里面不该有固定距离")
        s.move(gem, x: 152, y: 28, w: 300, h: 60)      // 靠近正中吸附
        try equal([0.5, 0.5], [at(gem, "position", 0), at(gem, "position", 1)])
        s.move(main, x: -60, y: 9000, w: 300, h: 60)   // 灯光可以在外面，高度不变，越界收回
        try equal([-0.2, 5, 80], (0..<3).map { at(main, "position", $0) })
        s.move(ring, x: 150, y: 30, w: 0, h: 0)
        try check(!s.has(ring, "position"), "矩形没有大小时不动")
    }

    /// 应用包只带 3D 模型，不带场景主题。源码里的主题（发到方寸画廊的那些）都能读、能列出来，也能打进外观包
    private static func sampleThemes(_ root: URL) throws -> [(id: String, text: String)] {
        try check(SceneThemeInfo.list(userDataDir: root).isEmpty, "应用包不该自带场景主题")
        for name in ["crystal.glb", "faceted_gem.glb"] {
            try check(SceneFiles.find(name, in: SceneFiles.directories(root)) != nil, "应用包缺少 \(name)")
        }
        guard let path = ProcessInfo.processInfo.environment["SUZU_SCENE_FIXTURES"] else {
            throw Failure(detail: "没有设置 SUZU_SCENE_FIXTURES", line: #line)
        }
        let source = URL(fileURLWithPath: path, isDirectory: true), dir = SceneFiles.directory(in: root)
        defer { try? FileManager.default.removeItem(at: dir) }
        try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        for name in try FileManager.default.contentsOfDirectory(atPath: path) where name.hasSuffix(".json") {
            try FileManager.default.copyItem(at: source.appendingPathComponent(name), to: dir.appendingPathComponent(name))
        }
        let list = SceneThemeInfo.list(userDataDir: root)
        try equal(["alchemy", "celestial_orrery", "crystal", "frosted_glass", "liquid_prism", "paper_light"], list.map(\.id).sorted())
        for t in list {
            try check(t.name != t.id && t.colors.panel != nil && t.colors.text != nil, "主题 \(t.id) 读不出名称或颜色")
            try check(try PackagedScene.collect(id: t.id, in: root) != nil, "主题 \(t.id) 没有打进包")
        }
        try check(list.first { $0.id == "celestial_orrery" }?.moves == true, "天界仪轨会动")
        try check(list.first { $0.id == "alchemy" }?.moves == true, "炼金工坊会动")
        guard var rig = SceneDocument(id: "alchemy", text: try String(contentsOf: dir.appendingPathComponent("alchemy.json"), encoding: .utf8)) else {
            try check(false, "炼金工坊读不出来")
            return []
        }
        rig.setPour("linger", 2)
        try check(rig.pourNumber("rise") == 0.3 && rig.pourNumber("linger") == 2, "炼金工坊能调药液")
        _ = try SceneTheme.load(rig.data) { _ in nil }
        return try list.map { ($0.id, try String(contentsOf: dir.appendingPathComponent($0.id + ".json"), encoding: .utf8)) }
    }

    // MARK: 编辑

    private static func firstEdit(_ root: URL) throws {
        let m = try Machine(root, scene: ("orbit", orbit)), vm = m.studio
        vm.select(.part(main))
        // 控件回传原值不算改动
        vm.set(.strength, vm.value(.strength as SceneStudio.PartField))
        vm.followsSelected = vm.followsSelected
        vm.setPartColor("#ffeedd")
        vm.setShown(main, true)
        vm.partName = vm.partName
        try check(!vm.canRestore && !vm.canUndo, "只看一眼却起了草稿")

        vm.set(.strength, 150)
        try check(vm.canRestore && vm.selected == .part(main) && vm.sceneTitle == "轨道 · 已修改" && vm.entries.count == 2, "第一次改动没有起草稿")
        m.save()
        try equal(1.5, m.saved().number(main, "intensity", 1))
        try equal(orbit, String(contentsOf: m.scenes.appendingPathComponent("orbit.json"), encoding: .utf8))
        try equal(vm.scene?.id, m.onDisk.sceneTheme)
        vm.setPartColor("#11223380")
        m.save()
        try equal("#112233", m.saved().string(main, "color"))

        vm.undo()
        try check(vm.canRestore && vm.partColor(main) == "#FFEEDD" && vm.value(.strength as SceneStudio.PartField) == 150, "撤销第一步")
        m.save()
        try equal("#FFEEDD", m.saved().string(main, "color"))
        vm.undo()
        try check(!vm.canRestore && vm.value(.strength as SceneStudio.PartField) == 100 && vm.sceneTitle == "轨道", "撤销到原样")
        m.save()
        try check(m.own.isEmpty && vm.entry?.draftID == nil, "撤销后留下了没用的草稿")
        vm.redo(); vm.redo()
        m.save()
        try check(m.saved().string(main, "color") == "#112233" && vm.canRestore && !vm.canRedo, "重做")

        // 拖一次滑块只算一步；改来改去又回到原样的不算
        for v in stride(from: 100.0, through: 200, by: 10) { vm.set(.strength, v) }
        vm.settle()
        vm.undo()
        try equal(150, vm.value(.strength as SceneStudio.PartField))
        vm.set(.strength, 90); vm.set(.strength, 150)
        vm.settle()
        try check(!vm.canRedo && vm.canUndo, "撤销记录")

        // 恢复默认可以撤销；另存为之后原来的场景恢复原样
        vm.settle()
        vm.restoreScene()
        m.save()
        try check(m.own.isEmpty && vm.sceneTitle == "轨道", "恢复默认")
        vm.undo()
        m.save()
        try check(m.saved().id == "draft-orbit" && vm.canRestore, "撤销恢复默认")
        vm.saveScene(as: "夜灯")
        m.save()
        try check(m.saved().id.hasPrefix("my-orbit-") && vm.isOwn && vm.entries.map(\.title).sorted() == ["夜灯", "无", "轨道"].sorted(), "另存为")

        vm.renameScene("  夜航 ")
        vm.renameScene("")
        m.save()
        try check(vm.sceneName == "夜航" && m.saved().name == "夜航" && vm.entries.contains { $0.name == "夜航" }, "改名")
        vm.deleteScene()
        try check(m.own.isEmpty && m.onDisk.sceneTheme == "orbit" && !vm.canUndo && vm.sceneTitle == "轨道", "删除场景")

        // 改完马上换走，也要存下来
        vm.select(.part(gem))
        vm.set(.size, 50)
        vm.selectScene("")
        m.save()
        try check(m.saved().number(gem, "size", 0) == 50 && vm.entries.contains { $0.title == "轨道 · 已修改" }, "换走时丢了改动")
    }

    private static func parts(_ root: URL) throws {
        let m = try Machine(root, scene: ("orbit", orbit)), vm = m.studio
        let before = vm.structure.count
        let at = vm.structure.firstIndex { $0.target == .scene }!
        try equal(["场景", "主灯", "灯光 2", "模型", "光环", "装饰"], vm.structure[at..<at + 6].map(\.name))
        try equal([.overall, .item, .pages, .scene, .decor], vm.structureGroups.map(\.id))
        try equal(["主灯", "灯光 2", "模型", "光环", "候选框"], vm.structureGroups[3].items.map(\.name))
        try check(vm.structureGroups[3].contains(.part(gem)) && !vm.structureGroups[0].contains(.part(gem)), "部件归在场景组")

        // 右键菜单：部件能隐藏、挪前后、复制、删除，灯光没有前后，注释只能隐藏，候选文字没有菜单
        func act(_ title: String, _ target: CanvasTarget) { vm.layerActions(target).first { $0.title == title }?.run() }
        try equal(["隐藏", "置于顶层", "上移一层", "下移一层", "置于底层", "复制", "删除"], vm.layerActions(.part(gem)).map(\.title))
        try equal(["隐藏", "复制", "删除"], vm.layerActions(.part(main)).map(\.title))
        try equal(["隐藏"], vm.layerActions(.comment).map(\.title))
        try check(vm.layerActions(.text).isEmpty && vm.layerActions(.scene).isEmpty, "没有能做的事时不弹菜单")
        vm.select(.overall)
        act("复制", .part(gem))
        try check(vm.part?.kind == .model && vm.structure.count == before + 1, "菜单里复制")
        act("删除", vm.selected)
        try check(vm.selected == .scene && vm.structure.count == before, "菜单里删除")
        while vm.canUndo { vm.undo() }

        for kind in [ScenePartKind.light, .ring, .halo] {
            vm.addPart(kind)
            try check(vm.part?.kind == kind && vm.structure.contains { $0.target == vm.selected }, "新增 \(kind)")
            m.save()
        }
        vm.addModel(file: "crystal.glb", name: "金色晶体")
        m.save()
        try check(vm.partName == "金色晶体" && vm.structure.count == before + 4, "新增模型")
        vm.duplicatePart()
        m.save()
        try equal("金色晶体 副本", vm.partName)
        try equal([14, -12], [m.saved().number(vm.part!, "offset", 0, index: 0), m.saved().number(vm.part!, "offset", 0, index: 1)])
        // 按距离放的改 offset，落在候选框里的改 position
        vm.setPlace(0, vm.placeUnit(0), 20)
        m.save()
        try equal([20, -12], [m.saved().number(vm.part!, "offset", 0, index: 0), vm.place(1, vm.placeUnit(1))])
        vm.movePart(vm.part!, to: CGPoint(x: 75, y: 30), in: CGSize(width: 300, height: 60))
        try check(vm.placeUnit(0) == .ratio && vm.place(0, .ratio) == 25, "拖进候选框后按比例")
        vm.setPlace(0, .ratio, 40)
        m.save()
        try equal([0.4, 0.5], [m.saved().number(vm.part!, "position", 0, index: 0), m.saved().number(vm.part!, "position", 0, index: 1)])

        // 删掉前面的，后面的序号前移；撤销后原样回来，也不会选错部件
        vm.select(.part(gem))
        vm.deletePart()
        m.save()
        try check(vm.selected == .scene && m.saved().name(of: gem) == "金色晶体", "删除部件")
        vm.select(.part(gem))
        vm.undo()
        try check(vm.selected == .scene && vm.scene?.string(gem, "file") == "gem.glb", "撤销删除")
        while vm.canUndo { vm.undo() }
        m.save()
        try check(vm.sceneTitle == "轨道" && vm.structure.count == before && m.own.isEmpty, "一路撤销")

        vm.setShown(.part(gem), false)
        vm.movePart(ring, to: CGPoint(x: 150, y: 90), in: CGSize(width: 300, height: 60))
        m.save()
        try check(m.saved().isHidden(gem) && m.saved().number(ring, "position", 0, index: 1) == 1.5, "隐藏和拖动")
        vm.setShown(.part(gem), true)
        m.save()
        try check(!m.saved().has(gem, "hidden"), "重新显示")

        for _ in 0..<5 { vm.addPart(.light) }
        m.save()
        try equal(4, m.saved().parts.filter { $0.kind == .light }.count)
        vm.selectScene("orbit")
        vm.sceneFailed = true     // 场景文件有误时不动它
        vm.addPart(.ring)
        try check(!vm.canRestore && m.own.count == 1, "打不开的场景不能改")
    }

    /// 图层列表按前后排，拖动、菜单和 Z 轴位置改的是同一个深度；联动的部件一起挪
    private static func layers(_ root: URL) throws {
        let m = try Machine(root, scene: ("orbit", orbit)), vm = m.studio
        vm.select(.part(gem))
        func order() -> String { vm.structureGroups[3].items.map(\.name).joined(separator: " ") }
        func drag(_ from: Int, _ to: Int) {
            let rows = vm.outlineRows
            guard rows.indices.contains(from), let p = rows[from].part else { return }
            vm.drop([p], to < rows.count ? .beside(rows[to].id, above: true) : .bottom)
        }
        func can(_ title: String) -> Bool { vm.layerActions(.part(gem)).first { $0.title == title }!.enabled }
        func act(_ title: String) { vm.layerActions(.part(gem)).first { $0.title == title }!.run() }
        let original = "主灯 灯光 2 模型 光环 候选框"
        try check(order() == original && vm.value(.depth) == 5, "默认前后")
        try check(!vm.structureGroups[3].contains(.overall), "候选框那一行不算场景的元素")
        for (from, to) in [(4, 0), (0, 5), (2, 2), (2, 3), (9, 0)] { drag(from, to) }
        try check(!vm.canRestore && order() == original, "候选框、灯光拖不动，放回原处不算改动")

        drag(2, 5)
        try check(order() == "主灯 灯光 2 光环 候选框 模型" && vm.value(.depth) < 0 && vm.selected == .part(gem), "拖到候选框后面")
        drag(4, 0)
        try check(order() == original && !can("上移一层") && !can("置于顶层") && can("下移一层"), "拖到灯光上面就是最前")
        act("下移一层")
        try equal("主灯 灯光 2 光环 模型 候选框", order())
        act("置于底层")
        try check(order() == "主灯 灯光 2 光环 候选框 模型" && !can("置于底层") && can("置于顶层"), "置于底层")
        vm.set(.depth, 40)
        m.save()
        try check(order() == original && m.saved().depth(gem) == 40 && m.saved().minAppVersion == "3.1.0", "Z 轴位置")

        vm.motionEnabled = true
        vm.set(.motionX, 200)
        vm.set(.motionZ, 60)
        vm.set(.motionPhaseZ, 90)
        try equal([200, 60, 90], [vm.value(.motionX), vm.value(.motionZ), vm.value(.motionPhaseZ)])
        vm.select(.part(main))
        let before = vm.scene?.text
        for f in [SceneStudio.PartField.depth, .motionZ, .motionPhaseZ] { vm.set(f, 9) }
        vm.moveLayer(main, .front)
        try check(vm.scene?.text == before && vm.value(.depth) == 0, "灯光没有前后")
        while vm.canUndo { vm.undo() }
        vm.select(.part(gem))
        try check(order() == original && vm.value(.depth) == 5, "撤销前后")

        vm.addPart(.ring)
        let first = vm.selected
        vm.addPart(.ring)
        let second = vm.selected
        vm.set(.depth, 30)
        vm.select(first)
        try equal(30, vm.value(.depth))
        vm.linked = false
        vm.set(.depth, 50)
        vm.linked = true
        vm.set(.depth, 60)
        vm.select(second)
        try equal(40, vm.value(.depth))
    }

    /// 天界仪轨：线、两种刻度和两颗流星在同一条轨道上，另有一条外环
    private static func linkedRings(_ root: URL, _ samples: [(id: String, text: String)]) throws {
        // 主题自己没有跟着晶体的光晕，补一团来查联动
        let text = samples.first { $0.id == "celestial_orrery" }!.text.replacingOccurrences(of: "\"halos\": [", with: """
            "halos": [{ "name": "晶体光晕", "position": [0.5, 0], "offset": [0, -6], "diameter": 62, "color": "#FBE3A7" },
            """)
        let m = try Machine(root, scene: ("celestial_orrery", text)), vm = m.studio
        func r(_ i: Int) -> ScenePartID { .init(kind: .ring, index: i) }
        let parts = (1...5).map { CanvasPart(id: r($0), center: CGPoint(x: 150, y: 50), half: CGSize(width: 140, height: 30), sparse: vm.isSparse(r($0))) }
        let hits = CanvasHit.at(CanvasHit.compose(native: [], box: CGSize(width: 250, height: 30), parts: parts), CGPoint(x: 290, y: 50), slop: 3)
        try equal(5, hits.count)
        vm.select(CanvasHit.pick(hits, current: vm.selected, again: false))
        try check(vm.partName == "金色轨道" && vm.linkedParts.count == 4 && vm.linked, "应选中看得见的那条线")

        vm.set(.scaleX, 150)
        vm.set(.tilt, 5)
        vm.setPartColor("#FF0000")
        m.save()
        for i in 1...5 { try equal([1.5, 5], [m.saved().number(r(i), "size", 0, index: 0), m.saved().number(r(i), "tilt", 0)]) }
        try equal(1.2, m.saved().number(r(0), "size", 0, index: 0))
        try equal("#E5C687", m.saved().string(r(2), "color"))

        let line = vm.selected
        vm.select(.text)
        vm.select(CanvasHit.pick(hits, current: vm.selected, again: false))
        try check(vm.selected == line && vm.value(.scaleX) == 150, "点回来换成了别的环")
        let below = CanvasHit.pick(hits, current: line, again: true)
        try check(below != line && CanvasHit.pick(hits, current: below, again: false) == below, "连点选下一层")
        vm.select(below)
        vm.linked = false
        vm.set(.scaleX, 80)
        try check(vm.linkedParts.isEmpty, "关掉联动只动自己")
        vm.select(line)
        try check(vm.linked && vm.value(.scaleX) == 150, "换部件后联动恢复")

        vm.select(.part(gem))
        try check(vm.linkSummary.contains("晶体光晕"), "晶体和光晕应联动")
        vm.movePart(gem, to: CGPoint(x: 320, y: -10), in: CGSize(width: 300, height: 60))
        let halo = ScenePartID(kind: .halo, index: 0)
        try equal([1, 20, -10], [vm.scene!.number(halo, "position", 0, index: 0), vm.scene!.number(halo, "offset", 0, index: 0),
                                 vm.scene!.number(halo, "offset", 0, index: 1)])
    }

    private static func motion(_ root: URL) throws {
        let fast = orbit.replacingOccurrences(of: "\"speed\": 10", with: "\"speed\": -300").replacingOccurrences(of: "[0, 40, 0]", with: "[0, 720, 0]")
        let m = try Machine(root, scene: ("orbit", fast)), vm = m.studio
        func track(_ p: ScenePartID) -> MotionTrack { vm.tracks.first { $0.target == .part(p) }! }
        try check(track(gem).range == -180...720 && track(gem).speed == 720 && track(ring).range == -300...180, "滑块范围要容得下现有的转速")
        for t in vm.tracks { vm.setSpeed(t.id, t.speed.clamped(to: t.range)) }
        try check(!vm.canRestore, "回传原值不算改动")
        vm.setSpeed(.part(ring), -100)
        try check(track(ring).range == -300...180 && track(ring).speed == -100, "拖慢后范围不缩")
        vm.setSpeed(.part(ring), 0)
        try check(vm.sceneMoves, "晶体还在转")
        vm.setSpeed(.part(gem), 0)
        try check(!vm.sceneMoves, "都停了")

        vm.speedPercent = 150
        vm.togglePlay()
        try check(!vm.playing, "暂停")
        vm.togglePlay()
        try equal(150, vm.speedPercent)
    }

    private static func models(_ root: URL) throws {
        let m = try Machine(root, scene: ("orbit", orbit)), vm = m.studio
        let file = root.appendingPathComponent("小猫.glb")
        try Data([1, 2, 3]).write(to: file)
        try Data("user file".utf8).write(to: m.scenes.appendingPathComponent("mine.glb"))
        m.importModel(file) { _ in "textures are not supported" }
        try check(!vm.canRestore && m.files(".glb") == ["mine.glb"] && m.store.appearanceToast?.contains("贴图") == true, "带贴图的模型")
        m.importModel(file) { SceneModels.check($0) }
        try check(!vm.canRestore, "引擎应拒绝无效的模型")
        m.importModel(file) { _ in nil }
        try equal("小猫", vm.partName)
        m.importModel(file) { _ in nil }
        try equal(2, m.files(".glb").count)
        m.save()
        let stored = try m.saved().string(vm.part!, "file")
        try check(stored == "model-039058c6f2c0.glb" && m.files(".glb").contains(stored), "模型按指纹命名：\(stored)")

        // 有场景文件读不出来时什么也不删
        try Data([0xFF, 0xFE, 0x80]).write(to: m.scenes.appendingPathComponent("broken.json"))
        vm.saveScene(as: "猫")
        vm.deleteScene()
        try equal(2, m.files(".glb").count)
        try FileManager.default.removeItem(at: m.scenes.appendingPathComponent("broken.json"))
        SceneModels.prune(in: m.scenes, unsaved: ["{\"file\":\"\(stored)\"}"])
        try equal(2, m.files(".glb").count)
        SceneModels.prune(in: m.scenes, unsaved: [])
        try equal(["mine.glb"], m.files(".glb"))

        try Data(count: SceneFiles.maxModelBytes + 1).write(to: file)
        m.importModel(file) { _ in nil }
        try check(m.store.appearanceToast?.contains("8 MB") == true, "过大的模型")
        for (reason, text) in [("too many vertices", "减面"), ("too much overlapping surface", "重叠的面"), ("skinning is not supported", "骨骼"),
                               ("unsupported extension KHR_draco_mesh_compression", "压缩"), ("no triangles", "没有可显示"), ("truncated chunk", "无效")] {
            try check(SceneModels.explain(reason).contains(text), "原因没有说清：\(reason)")
        }
    }

    // MARK: 材质

    private static func preset(_ name: String) -> Int { SceneStudio.materials.firstIndex { $0.name == name }! }
    private typealias Material = SceneStudio.MaterialField

    private static func blankAndMaterials(_ root: URL) throws {
        let m = try Machine(root) { $0.borderWidth = 2; $0.borderColorHex = "#8250DF"; $0.highlightShadow = true }, vm = m.studio
        vm.newScene()
        try check(vm.isOwn && vm.followsUserColors && !vm.recolored && vm.sceneTitle == "我的场景" && vm.selected == .scene, "空白场景")
        let doc = vm.scene!
        try check(doc.parts.isEmpty && doc.outlineNumber(.panel, "width", 0) == 2 && doc.outlineColors(.panel)! == ("#8250DF", "#8250DF")
                  && doc.slotNumber(.panel, "elevation") > 0 && doc.slotNumber(.selected, "elevation") > 0, "空白场景接过原来的描边和阴影")
        vm.setColor(\.panelBackgroundHex, "#102030")
        try check(vm.color(\.panelBackgroundHex) == "#102030" && vm.sceneActive && !vm.recolored, "颜色跟随配色")
        vm.applyPreset(.darkMinimal)
        try check(vm.sceneActive && vm.color(\.textColorHex) == AppearanceSettings.darkMinimal.textColorHex, "套预设不取消空白场景")
        m.save()
        try equal(1, m.own.count)
        vm.newScene()
        try equal("我的场景 2", vm.sceneTitle)
        vm.deleteScene()
        try equal("", m.onDisk.sceneTheme)

        // 换材质从普通样式起一份，一步撤销
        let n = try Machine(root) { $0.shadowMode = PanelShadowMode.none.rawValue }, w = n.studio
        w.select(.highlight)
        try check(w.materialShown && w.materialEditable && !w.hasMaterial, "普通样式也能换材质")
        w.setMaterial(0)
        w.setMaterial(-1)
        w.set(.smooth as Material, 0)
        try check(!w.sceneActive, "本来就是平光，不新建")
        w.setMaterial(preset("金属"))
        try check(w.canRestore && w.sceneTitle == "无 · 已修改" && w.lightNotice != nil && w.materialIndex == preset("金属") && w.value(.smooth as Material) == 75 && w.value(.metal as Material) == 100, "金属")
        try equal(["主灯"], w.scene!.parts.map(w.scene!.name(of:)))
        try check(w.scene!.materialNumber(.panel, "metal") == 0 && w.scene!.slotNumber(.panel, "elevation") == 0, "只改选中框")
        n.save()
        w.undo()
        n.save()
        try check(!w.sceneActive && n.own.isEmpty, "一步撤销")
        w.redo()
        try equal(preset("金属"), w.materialIndex)
        w.restoreScene()
        try check(!w.sceneActive, "“无”恢复默认")
        w.addModel(file: "crystal.glb", name: "晶体")
        try equal(["主灯", "晶体"], w.scene!.parts.map(w.scene!.name(of:)))
        try check(w.lightNotice != nil, "顺带加了灯要说明")
        w.removeAddedLight()
        try equal(["晶体"], w.scene!.parts.map(w.scene!.name(of:)))
        w.restoreScene()
        w.addPart(.light)
        try equal(1, w.scene!.parts.count)
        w.addPart(.light)
        try equal(2, w.scene!.parts.count)

        try matte(root)

        // 不透明度和发光来回换
        w.selectScene("")
        w.select(.panel)
        w.setMaterial(preset("玻璃"))
        try equal(70, w.value(.opacity as Material))
        w.setMaterial(preset("纸"))
        try equal(100, w.value(.opacity as Material))
        w.set(.opacity as Material, 55)
        w.setMaterial(preset("自发光"))
        try check(w.value(.opacity as Material) == 55 && w.value(.glow) == 110 && w.materialIndex == preset("自发光"), "自己调的不透明度不动")
        w.set(.thickness, 12)
        try equal(nil, w.materialIndex)
        w.setBoxEffect("glow", false)
        try check(w.scene!.text.contains("#FCFCFD") && !w.scene!.text.contains("emission"), "关掉发光，底色换回来")
        w.set(.outlineWidth, 0)
        try check(w.outline == nil, "去掉描边")
        w.set(.outlineWidth, 2)
        w.setOutlineColor(end: false, "#38BDF8")
        try check(w.outlineCanFlow, "渐变可以流动")
        w.set(.outlineSpeed, 40)
        try check(w.sceneMoves, "描边在动")
        w.setOutlineColor(end: true, "#38BDF8FF")
        try check(w.outline! == ("#38BDF8", "#38BDF8"), "两端并成一种")
        w.chamfer = true
        w.set(.lift, 5)
        try check(w.chamfer && w.value(.lift) == 0, "底板不能上浮")
    }

    /// 换材质顺带放的主灯，换回哑光时一起去掉；自己调过的留着。去掉场景效果可以撤销
    private static func matte(_ root: URL) throws {
        let m = try Machine(root), vm = m.studio
        vm.newScene()
        m.save()
        let blank = vm.scene!.textWithoutName, ambient = vm.ambientIntensity
        func lights() -> Int { vm.scene!.parts.filter { $0.kind == .light }.count }
        vm.select(.panel)
        vm.setMaterial(preset("金属"))
        vm.setMaterial(preset("玻璃"))
        try equal(1, lights())
        vm.select(.scene)
        vm.select(.panel)
        vm.setMaterial(preset("哑光"))
        try check(lights() == 0 && vm.ambientIntensity == ambient && vm.materialIndex == preset("哑光"), "换回哑光时去掉顺带放的灯")
        vm.setMaterial(preset("金属"))
        vm.ambientIntensity = 77
        vm.setMaterial(preset("哑光"))
        try check(lights() == 1 && vm.ambientIntensity == 77, "自己调过的灯留着")
        while vm.canUndo { vm.undo() }
        try check(vm.sceneActive == false || vm.scene!.textWithoutName == blank, "撤销回空白场景")

        let n = try Machine(root), w = n.studio
        w.newScene()
        n.save()
        try check(!w.hasOtherScenes, "正在用的不算以前做的")
        w.removeScene()
        n.save()
        try check(!w.sceneActive && w.hasOtherScenes && n.own.count == 1, "去掉场景效果后还能找回")
        w.undo()
        try check(w.sceneActive, "撤销去掉场景效果")
    }

    private static func boards(_ root: URL) throws {
        let m = try Machine(root, scene: ("cards", cards)), vm = m.studio
        vm.select(.panel)
        try equal([.item, .header], vm.panelSlotsHere)
        vm.slot = .header
        vm.slot = .item
        vm.set(.opacity as Material, vm.value(.opacity as Material))
        vm.setMaterial(vm.materialIndex ?? -1)
        vm.set(.outlineSpeed, vm.value(.outlineSpeed))
        try check(!vm.canRestore, "看一眼不起草稿")
        vm.set(.thickness, 3)
        try equal([3, 0], [vm.scene!.materialNumber(.item, "thickness"), vm.scene!.materialNumber(.header, "thickness")])
        try equal(1, vm.scene!.parts.count)
        vm.setOutlineColor(end: true, "#FF0000")
        try check(vm.scene!.text.contains("#222222"), "渐变中间的颜色不动")
        vm.set(.opacity as Material, 50)
        try equal("#20304080", vm.color(\.panelBackgroundHex))
        vm.setColor(\.panelBackgroundHex, "#FF000080")
        try check(vm.recolored && vm.value(.opacity as Material) == 50, "改过颜色后不透明度在颜色里")
        vm.set(.opacity as Material, 100)
        try equal("#FF0000", vm.color(\.panelBackgroundHex))
        vm.select(.highlight)
        try equal([120, 3], [vm.value(.glow), vm.value(.lift)])
        vm.set(.glow, 0)
        try check(vm.boxEffects.contains("glow") && vm.scene!.text.contains("emission"), "调到 0 仍留着")
        vm.setBoxEffect("glow", false)
        let text = vm.scene!.text
        try check(!text.contains("emission") && text.contains("#35CDF7") && text.contains("#A855F7"), "渐变发光一起恢复")
        // 箭头在场景里先用序号的颜色，改过以后各用各的
        vm.resetColors()
        try check(!vm.recolored && vm.color(\.pagerColorHex) == vm.color(\.labelColorHex), "重置为场景配色")
        let label = vm.color(\.labelColorHex)
        vm.setColor(\.pagerColorHex, "#FF8800")
        try check(vm.color(\.pagerColorHex) == "#FF8800" && vm.color(\.labelColorHex) == label, "箭头颜色独立于序号")

        // 用场景自己的配色时，只改不能翻时的颜色也要马上起作用
        vm.resetColors()
        let arrow = vm.color(\.pagerColorHex)
        vm.select(.pager)
        vm.pagerDisabled = true
        vm.setTextColor("#00FF00")
        try check(vm.recolored && vm.textColor == "#00FF00" && vm.color(\.pagerColorHex) == arrow, "不能翻时的颜色在场景里起作用")
        m.save()
        let drawn = CandidateStyle(AppearanceSettings.load(from: m.dir), scene: try SceneTheme.load(vm.scene!.data) { _ in nil }).disabledPager
        try check(drawn?.r == 0 && drawn?.g == 0xFF && drawn?.b == 0, "候选窗里不能翻时的颜色")
        vm.resetColors()
        try check(vm.textColor == arrow, "换回场景配色后不再显示")
    }

    /// 推理标识颜色、灯面大小、光晕固定大小、呼吸和摆动错开
    private static func details(_ root: URL) throws {
        let m = try Machine(root, scene: ("cards", cards)), vm = m.studio
        vm.setMarkerColor(vm.markerColor)
        vm.setAmbientColor(vm.ambientColor)
        vm.ambientIntensity = vm.ambientIntensity
        try check(!vm.canRestore && vm.ambientIntensity == 0, "原值不起草稿；没写环境光就是没有")
        let comment = vm.color(\.commentColorHex)
        vm.setMarkerColor("#654321FF")
        try check(vm.markerColor == "#654321" && vm.color(\.commentColorHex) == comment, "标识颜色独立于注释")
        vm.setColor(\.commentColorHex, "#0A0B0C")
        vm.setMarkerColor("#ABCDEF")
        try check(vm.markerColor == "#ABCDEF" && vm.color(\.commentColorHex) == "#0A0B0C", "改过注释颜色后仍能单独改标识")

        vm.addPart(.halo)
        try equal("无", vm.motionSummary)
        vm.fixedSize = true
        try equal(60, vm.value(.diameter))
        vm.pulseEnabled = true
        vm.motionEnabled = true
        try equal("呼吸、摆动", vm.motionSummary)
        vm.set(.pulsePhase, 90)
        vm.set(.motionPhaseY, 45)
        try equal([90, 0, 45], [vm.value(.pulsePhase), vm.value(.motionPhaseX), vm.value(.motionPhaseY)])
        vm.fixedSize = false
        try check(!vm.scene!.has(vm.part!, "diameter"), "改回按比例")
        vm.addPart(.light)
        vm.set(.lightWidth, 200)
        try equal([200, 0], [vm.value(.lightWidth), vm.value(.lightHeight)])
        vm.setOpen("动画", true)
        vm.select(.panel)
        vm.select(.part(main))
        try check(vm.openGroups.contains("动画"), "换选元素后仍展开")
    }

    // MARK: 画布

    private static func canvas() throws {
        func region(_ t: CanvasTarget, _ x: Double, _ y: Double, _ w: Double, _ h: Double) -> CanvasRegion { .init(target: t, rect: CGRect(x: x, y: y, width: w, height: h)) }
        let native = [region(.panel, 0, 0, 400, 80), region(.highlight, 10, 5, 100, 70), region(.highlightText, 30, 20, 60, 40)]
        let halo = ScenePartID(kind: .halo, index: 0)
        func part(_ id: ScenePartID, _ behind: Bool, _ x: Double, _ y: Double, _ w: Double, _ h: Double, _ stroke: Double = 0) -> CanvasPart {
            .init(id: id, behind: behind, center: CGPoint(x: x, y: y), half: CGSize(width: w, height: h), stroke: stroke)
        }
        let all = CanvasHit.compose(native: native, box: CGSize(width: 400, height: 80), parts: [
            part(halo, true, 200, 40, 280, 100), part(ring, false, 200, 40, 240, 60, 2), part(gem, false, 200, -10, 30, 30), part(main, false, 200, -10, 0, 0)])
        func at(_ x: Double, _ y: Double, lights: Bool = true) -> [CanvasTarget] { CanvasHit.at(all, CGPoint(x: x, y: y), slop: 3, lights: lights) }
        try equal([.highlightText, .highlight, .panel, .part(halo)], at(60, 40, lights: false))
        try equal(.part(gem), at(200, -10, lights: false)[0])
        try equal(.part(main), at(200, -10)[0])
        try equal(.part(ring), at(440, 40)[0])
        try equal(.part(halo), at(460, 40)[0])
        try check(at(475, -50).isEmpty, "外框里、椭圆外")
        // 序号和箭头分得清是哪种状态
        let rows = CanvasHit.compose(native: native + [region(.label, 14, 20, 10, 40), region(.label, 130, 20, 10, 40), region(.pager, 350, 20, 10, 40), region(.pager, 370, 20, 10, 40)],
                                     box: CGSize(width: 400, height: 80))
        try equal([true, false], rows.filter { $0.target == .label }.map(\.state))
        try equal([true, false], rows.filter { $0.target == .pager }.map(\.state))
        try check(CanvasHit.state(rows, CGPoint(x: 135, y: 40), of: .label, slop: 3) == false && CanvasHit.state(rows, CGPoint(x: 60, y: 40), of: .highlight, slop: 3) == nil, "点到哪种状态")
        // 挪到前面的光晕盖住整个候选框，仍然先点到字
        let front = CanvasHit.compose(native: native, box: CGSize(width: 400, height: 80), parts: [part(halo, false, 200, 40, 280, 100), part(ring, true, 200, 40, 240, 60, 2)])
        try equal([.highlightText, .part(halo), .highlight, .panel], CanvasHit.at(front, CGPoint(x: 60, y: 40), slop: 3))
        try equal([.part(halo), .part(ring)], CanvasHit.at(front, CGPoint(x: 440, y: 40), slop: 3))
        var turned = all.first { $0.target == .part(ring) }!
        turned.part!.tilt = .pi / 2
        try check(turned.contains(CGPoint(x: 200, y: 280), slop: 3) && turned.contains(CGPoint(x: 260, y: 40), slop: 3)
                  && !turned.contains(CGPoint(x: 440, y: 40), slop: 3), "倾斜的光环")

        var hits = at(60, 40, lights: false)
        hits.removeLast()
        var e = hits[0]
        for want in [CanvasTarget.highlight, .panel, .highlightText] {
            e = CanvasHit.pick(hits, current: e, again: true)
            try equal(want, e)
        }
        let decor = CanvasHit.compose(native: native, box: CGSize(width: 400, height: 80), background: true, widget: CGRect(x: 300, y: -46, width: 40, height: 40))
        try equal(.widget, decor.last!.target)
        try equal([.background, .panel], CanvasHit.at(decor, CGPoint(x: 280, y: 75), slop: 0))
    }

    private static func viewport() throws {
        let box = CGSize(width: 500, height: 50), plain = CGRect(origin: .zero, size: box)
        func shown(_ v: inout CanvasViewport, _ w: Double, _ h: Double) -> (x: Double, w: Double) {
            let at = v.place(in: CGSize(width: w, height: h), box: box, solid: plain, backing: 2)
            return (at.x, 500 * v.zoom)
        }
        var v = CanvasViewport()
        try check(abs(shown(&v, 900, 400).w - 900 * 0.84) < 0.001 && v.renderScale == 1.75, "适应窗口按宽度放大")
        try check(abs(shown(&v, 420, 300).w - 420 * 0.84) < 0.001 && v.isFit && v.zoom < 0.71, "窄画布自动缩小")
        // 竖排按高度，很短的候选框最多两倍
        for (w, h, zoom) in [(200.0, 300.0, (540 - 144) / 300.0), (120, 50, 2)] {
            var fit = CanvasViewport()
            let size = CGSize(width: w, height: h), at = fit.place(in: CGSize(width: 856, height: 540), box: size, solid: CGRect(origin: .zero, size: size), backing: 2)
            try check(abs(fit.zoom - zoom) < 1e-6 && abs(at.x + w * zoom / 2 - 428) <= 0.5 && abs(at.y + h * zoom / 2 - 270) <= 0.5, "适应窗口居中 \(w)×\(h)")
        }
        // 左边伸出去的部件比右边多：连同它们一起居中，直接拖动也不跳
        var wide = CanvasViewport()
        let toy = CGSize(width: 399, height: 39), solid = CGRect(x: -38, y: -14, width: 440, height: 64), stage = CGSize(width: 685, height: 433)
        let at = wide.place(in: stage, box: toy, solid: solid, backing: 2)
        try check(abs(at.x + solid.midX * wide.zoom - 342.5) <= 0.5 && abs(at.y + solid.midY * wide.zoom - 216.5) <= 0.5, "连同部件居中")
        wide.pan(dx: 10, dy: 0)
        try check(abs(wide.place(in: stage, box: toy, solid: solid, backing: 2).x - at.x - 10) <= 0.5, "从适应窗口直接拖")
        // 出图倍数变了，候选框取整会让倍数微动，不能因此来回重画
        for width in stride(from: 300.0, to: 1400, by: 0.5) {
            var fit = CanvasViewport(), scale = 0.0
            for _ in 0..<4 {
                scale = fit.renderScale
                let k = 2 * scale, size = CGSize(width: (501.3 * k).rounded() / k, height: (50.4 * k).rounded() / k)
                _ = fit.place(in: CGSize(width: width, height: 540), box: size, solid: CGRect(origin: .zero, size: size), backing: 2)
            }
            try equal(scale, fit.renderScale)
        }
        // 小预览仍然放下全部画面，不放大
        let small = CanvasThumbnail.place(in: CGSize(width: 900, height: 400), box: box, content: CGRect(x: -100, y: -60, width: 700, height: 170), backing: 2)
        try check(small.zoom == 1 && small.origin == CGPoint(x: 200, y: 175), "小预览不放大：\(small)")
        for z in [0.5, 1, 1.5, 2, 3, 4] {
            v.setZoom(z)
            try check(shown(&v, 420, 300).w == 500 * z && (1...2).contains(v.renderScale), "缩放到 \(z)")
        }
        v.fit()
        _ = shown(&v, 900, 400)
        func ratio() -> Double { let s = shown(&v, 900, 400); return (600 - s.x) / s.w }
        let before = ratio()
        for _ in 0..<6 { v.zoom(by: 1.15, at: CGPoint(x: 150, y: 0)) }
        try check(abs(ratio() - before) < 0.003 && v.zoom > 2, "光标下的点不动")
        for _ in 0..<60 { v.zoom(by: 1.15, at: .zero) }
        try equal(4, v.zoom)
        for _ in 0..<90 { v.zoom(by: 1 / 1.15, at: .zero) }
        try equal(0.25, v.zoom)
        v.fit()
        let x = shown(&v, 900, 400).x
        v.pan(dx: 40, dy: 0)
        try equal(x + 40, shown(&v, 900, 400).x)
        v.pan(dx: -5000, dy: 5000)
        let far = shown(&v, 900, 400)
        try equal(48, far.x + far.w)
        v.pan(dx: 30, dy: 0)
        try equal(78, shown(&v, 900, 400).x + far.w)
    }
}
