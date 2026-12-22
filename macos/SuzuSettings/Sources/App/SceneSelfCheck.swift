import AppKit

/// 自检：场景文件的读写、绘境的编辑和撤销、材质、画布点选、外观包带场景。用例与 Windows 的 SuzuSettings.Tests 对应
@MainActor
enum SceneSelfCheck {
    private struct Failure: LocalizedError {
        let detail: String, line: Int
        var errorDescription: String? { "场景（第 \(line) 行）：\(detail)" }
    }

    private static func check(_ ok: Bool, _ detail: String, line: Int = #line) throws {
        if !ok { throw Failure(detail: detail, line: line) }
    }

    private static func equal<T: Equatable>(_ a: T, _ b: T, line: Int = #line) throws {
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
    private final class Machine {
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
        var own: [String] { files(".json", "my-") }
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
        let root = parent.appendingPathComponent("scenes-" + UUID().uuidString)
        try FileManager.default.createDirectory(at: root, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: root) }
        try json()
        try documents()
        try bundledThemes(root)
        try firstEdit(root)
        try parts(root)
        try linkedRings(root)
        try motion(root)
        try models(root)
        try blankAndMaterials(root)
        try boards(root)
        try boardsAndTexture(root)
        try details(root)
        for t in SceneThemeInfo.list(userDataDir: root) { try rebuild(t.id, root) }
        try canvas()
        try viewport()
        try packages(root)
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
        let own = s.fork(taken: ["轨道（我的）"])
        try check(own.isOwn && !s.isOwn && SceneFiles.isPlainName(own.id), "另存的编号不对")
        try equal(["orbit", "轨道（我的）2", "轨道"], [own.baseID, own.name, s.name])
        try equal("orbit", own.fork(taken: []).baseID)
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

    /// 内置主题都能读、引擎认得、能列出来
    private static func bundledThemes(_ root: URL) throws {
        let list = SceneThemeInfo.list(userDataDir: root)
        try equal(["celestial_orrery", "crystal", "frosted_glass", "liquid_prism", "paper_light"], list.map(\.id).sorted())
        for t in list {
            try check(t.name != t.id && t.colors.panel != nil && t.colors.text != nil, "内置主题 \(t.id) 读不出名称或颜色")
            try check(try PackagedScene.collect(id: t.id, in: root) == nil, "内置主题不该打进包")
        }
        try check(list.first { $0.id == "celestial_orrery" }?.moves == true, "天界仪轨会动")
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
        try check(!vm.isOwn && !vm.canUndo, "只看一眼却另存了")

        vm.set(.strength, 150)
        try check(vm.isOwn && vm.selected == .part(main) && vm.sceneTitle == "轨道（我的）", "第一次改动没有另存")
        m.save()
        try equal(1.5, m.saved().number(main, "intensity", 1))
        try equal(orbit, String(contentsOf: m.scenes.appendingPathComponent("orbit.json"), encoding: .utf8))
        try equal(vm.scene?.id, m.onDisk.sceneTheme)
        vm.setPartColor("#11223380")
        m.save()
        try equal("#112233", m.saved().string(main, "color"))

        vm.undo()
        try check(vm.isOwn && vm.partColor(main) == "#FFEEDD" && vm.value(.strength as SceneStudio.PartField) == 150, "撤销第一步")
        m.save()
        try equal("#FFEEDD", m.saved().string(main, "color"))
        vm.undo()
        try check(!vm.isOwn && vm.value(.strength as SceneStudio.PartField) == 100 && vm.sceneTitle == "轨道", "撤销到另存之前")
        m.save()
        try check(m.own.isEmpty && !vm.themes.contains { $0.id.hasPrefix("my-") }, "撤销后留下了没用的场景")
        vm.redo(); vm.redo()
        m.save()
        try check(m.saved().string(main, "color") == "#112233" && vm.isOwn && !vm.canRedo, "重做")

        // 拖一次滑块只算一步；改来改去又回到原样的不算
        for v in stride(from: 100.0, through: 200, by: 10) { vm.set(.strength, v) }
        vm.settle()
        vm.undo()
        try equal(150, vm.value(.strength as SceneStudio.PartField))
        vm.set(.strength, 90); vm.set(.strength, 150)
        vm.settle()
        try check(!vm.canRedo && vm.canUndo, "撤销记录")

        vm.renameScene("  夜航 ")
        vm.renameScene("")
        m.save()
        try check(vm.sceneName == "夜航" && m.saved().name == "夜航" && vm.themes.contains { $0.name == "夜航" }, "改名")
        vm.deleteScene()
        try check(m.own.isEmpty && m.onDisk.sceneTheme == "orbit" && !vm.canUndo && vm.sceneTitle == "轨道", "删除场景")

        // 改完马上换走，也要存下来
        vm.select(.part(gem))
        vm.set(.size, 50)
        vm.selectScene("")
        m.save()
        try check(m.saved().number(gem, "size", 0) == 50 && vm.themes.contains { $0.name == "轨道（我的）" }, "换走时丢了改动")
    }

    private static func parts(_ root: URL) throws {
        let m = try Machine(root, scene: ("orbit", orbit)), vm = m.studio
        let before = vm.structure.count
        let at = vm.structure.firstIndex { $0.target == .scene }!
        try equal(["场景", "主灯", "灯光 2", "模型", "光环", "个性装饰"], vm.structure[at..<at + 6].map(\.name))
        vm.select(.part(gem))
        vm.sceneExpanded = false
        try check(vm.selected == .scene && vm.structure[at + 1].target == .decor, "收起部件")
        vm.select(.part(ring))
        try check(vm.sceneExpanded, "点到收起的部件应展开")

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
        try check(!vm.isOwn && m.own.count == 1, "打不开的场景不能改")
    }

    /// 天界仪轨：线、两种刻度和两颗流星在同一条轨道上，另有一条外环
    private static func linkedRings(_ root: URL) throws {
        let m = try Machine(root) { $0.sceneTheme = "celestial_orrery" }, vm = m.studio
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
        let halo = ScenePartID(kind: .halo, index: 3)
        try equal([1, 20, -10], [vm.scene!.number(halo, "position", 0, index: 0), vm.scene!.number(halo, "offset", 0, index: 0),
                                 vm.scene!.number(halo, "offset", 0, index: 1)])
    }

    private static func motion(_ root: URL) throws {
        let fast = orbit.replacingOccurrences(of: "\"speed\": 10", with: "\"speed\": -300").replacingOccurrences(of: "[0, 40, 0]", with: "[0, 720, 0]")
        let m = try Machine(root, scene: ("orbit", fast)), vm = m.studio
        func track(_ p: ScenePartID) -> MotionTrack { vm.tracks.first { $0.target == .part(p) }! }
        try check(track(gem).range == -180...720 && track(gem).speed == 720 && track(ring).range == -300...180, "滑块范围要容得下现有的转速")
        for t in vm.tracks { vm.setSpeed(t.id, t.speed.clamped(to: t.range)) }
        try check(!vm.isOwn, "回传原值不算改动")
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
        try check(!vm.isOwn && m.files(".glb") == ["mine.glb"] && m.store.appearanceToast?.contains("贴图") == true, "带贴图的模型")
        m.importModel(file) { SceneModels.check($0) }
        try check(!vm.isOwn, "引擎应拒绝无效的模型")
        m.importModel(file) { _ in nil }
        try equal("小猫", vm.partName)
        m.importModel(file) { _ in nil }
        try equal(2, m.files(".glb").count)
        m.save()
        let stored = try m.saved().string(vm.part!, "file")
        try check(stored == "model-039058c6f2c0.glb" && m.files(".glb").contains(stored), "模型按指纹命名：\(stored)")

        // 有场景文件读不出来时什么也不删
        try Data([0xFF, 0xFE, 0x80]).write(to: m.scenes.appendingPathComponent("broken.json"))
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
        for (reason, text) in [("too many vertices", "减面"), ("too much overlapping surface", "叠在一起"), ("skinning is not supported", "骨骼"),
                               ("unsupported extension KHR_draco_mesh_compression", "压缩"), ("no triangles", "没有可以显示"), ("truncated chunk", "不是有效")] {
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
        try check(w.isOwn && w.materialIndex == preset("金属") && w.value(.smooth as Material) == 75 && w.value(.metal as Material) == 100, "金属")
        try equal(["主灯"], w.scene!.parts.map(w.scene!.name(of:)))
        try check(w.scene!.materialNumber(.panel, "metal") == 0 && w.scene!.slotNumber(.panel, "elevation") == 0, "只改选中框")
        n.save()
        w.undo()
        n.save()
        try check(!w.sceneActive && n.own.isEmpty, "一步撤销")
        w.redo()
        try equal(preset("金属"), w.materialIndex)
        w.selectScene("")
        w.addModel(file: "crystal.glb", name: "晶体")
        try equal(["主灯", "晶体"], w.scene!.parts.map(w.scene!.name(of:)))
        w.selectScene("")
        w.addPart(.light)
        try equal(1, w.scene!.parts.count)
        w.addPart(.light)
        try equal(2, w.scene!.parts.count)

        // 不透明度和发光来回换
        w.selectScene("")
        w.select(.panel)
        w.setMaterial(preset("玻璃"))
        try equal(70, w.value(.opacity as Material))
        w.setMaterial(preset("纸"))
        try equal(100, w.value(.opacity as Material))
        w.set(.opacity as Material, 55)
        w.setMaterial(preset("发光"))
        try check(w.value(.opacity as Material) == 55 && w.value(.glow) == 110 && w.materialIndex == preset("发光"), "自己调的不透明度不动")
        w.set(.thickness, 12)
        try equal(nil, w.materialIndex)
        w.set(.glow, 0)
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

    private static func boards(_ root: URL) throws {
        let m = try Machine(root, scene: ("cards", cards)), vm = m.studio
        vm.select(.panel)
        try equal([.item, .header], vm.panelSlotsHere)
        vm.slot = .header
        vm.slot = .item
        vm.set(.opacity as Material, vm.value(.opacity as Material))
        vm.setMaterial(vm.materialIndex ?? -1)
        vm.set(.outlineSpeed, vm.value(.outlineSpeed))
        try check(!vm.isOwn, "看一眼不另存")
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
        let text = vm.scene!.text
        try check(!text.contains("emission") && text.contains("#35CDF7") && text.contains("#A855F7"), "渐变发光一起恢复")
        // 箭头在场景里先用序号的颜色，改过以后各用各的
        vm.resetColors()
        try check(!vm.recolored && vm.color(\.pagerColorHex) == vm.color(\.labelColorHex), "恢复场景配色")
        let label = vm.color(\.labelColorHex)
        vm.setColor(\.pagerColorHex, "#FF8800")
        try check(vm.color(\.pagerColorHex) == "#FF8800" && vm.color(\.labelColorHex) == label, "箭头颜色独立于序号")
    }

    /// 增删底板、点阵、描边中间色，以及折叠分组的现状
    private static func boardsAndTexture(_ root: URL) throws {
        let m = try Machine(root) { $0.borderWidth = 1.5; $0.shadowMode = PanelShadowMode.none.rawValue }, vm = m.studio
        try equal(["1.5 pt", "无", "无"], [vm.borderSummary, vm.shadowSummary, vm.highlightShadowSummary])
        vm.select(.panel)
        try check(!vm.boardsEditable, "还没有场景，不能增删底板")
        vm.newScene()
        vm.select(.panel)
        try equal(["整块底板", "无", "1.5 pt"], [vm.boardsSummary, vm.textureSummary, vm.outlineSummary])
        m.save()

        // 选“独立卡片”就有卡片；打开卡片也会换成这个排版
        vm.layoutTemplate = SceneStudio.cardGrid
        try check(vm.hasBoard(.item), "独立卡片没有卡片")
        vm.settle()
        vm.undo()
        try check(!vm.hasBoard(.item) && vm.layoutTemplate.isEmpty, "一步撤销")
        vm.setBoard(.item, true)
        try check(vm.layoutTemplate == SceneStudio.cardGrid && vm.slot == .item && vm.value(.opacity as Material) == 16 && vm.hasOwnColor, "新加的卡片")
        vm.setMaterialColor("#112233FF")
        try equal("#112233", vm.materialColor)

        // 去掉整块底板后，剩下的几块不能还是半透明的
        vm.setBoard(.header, true)
        vm.setBoard(.panel, false)
        try equal([1, 1], [vm.scene!.materialNumber(.item, "opacity"), vm.scene!.materialNumber(.header, "opacity")])
        try equal([.item, .header], vm.panelSlotsHere)
        vm.slot = .item
        try check(!vm.hasOwnColor, "没有整块底板时，卡片用配色里的底板颜色")
        vm.setBoard(.panel, true)
        try equal("整块底板、候选卡片、输入码底板", vm.boardsSummary)

        vm.slot = .panel
        vm.hasDots = true
        vm.set(.dotSpacing, 20)
        try equal([20, 15], [vm.value(.dotSpacing), vm.value(.dotStrength)])
        vm.gradientEnabled = true
        try equal("渐变、点阵", vm.textureSummary)
        vm.setGradientColor("#FF8800")
        vm.set(.glow, 100)
        try equal("#FF8800", vm.gradient?.color)
        vm.setGradientColor("#A855F7")
        try check(vm.gradient?.color == "#A855F7" && vm.scene!.text.contains("\"color\": \"#A855F7\""), "发光的材质改的是光的颜色")
        vm.set(.glow, 0)
        try equal("#A855F7", vm.gradient?.color)
        vm.hasDots = false
        vm.gradientEnabled = false
        try check(!vm.scene!.text.contains("dots") && !vm.scene!.text.contains("gradient"), "关掉纹理")

        try check(!vm.outlineCanFlow, "只有一种颜色")
        for _ in 0..<3 { vm.addOutlineMiddle() }
        try check(vm.outlineMiddle.count == 2 && !vm.canAddOutlineMiddle, "中间色最多两个")
        vm.setOutlineMiddle(at: 1, "#FF0000")
        vm.set(.outlineAngle, 45)
        try check(vm.outlineCanFlow && vm.outlineMiddle == ["#FFFFFF", "#FF0000"] && vm.value(.outlineAngle) == 45, "两端相同、中间不同也能流动")
        vm.removeOutlineMiddle()
        vm.removeOutlineMiddle()
        try check(vm.outlineMiddle.isEmpty && !vm.outlineCanFlow, "去掉中间色")
        m.save()
        try equal(1, m.own.count)
    }

    /// 推理标识颜色、灯面大小、光晕固定大小、呼吸和摆动错开
    private static func details(_ root: URL) throws {
        let m = try Machine(root, scene: ("cards", cards)), vm = m.studio
        vm.setMarkerColor(vm.markerColor)
        vm.setAmbientColor(vm.ambientColor)
        vm.ambientIntensity = vm.ambientIntensity
        try check(!vm.isOwn && vm.ambientIntensity == 0, "原值不另存；没写环境光就是没有")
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
        vm.setOpen("动态效果", true)
        vm.select(.panel)
        vm.select(.part(main))
        try check(vm.openGroups.contains("动态效果"), "换选元素后仍展开")
    }

    /// 内置场景能用的东西，绘境里都要能调：从空白场景起，把每个控件拨成和内置场景一样的读数
    private static func rebuild(_ id: String, _ root: URL) throws {
        let source = try Machine(root) { $0.sceneTheme = id }, target = try Machine(root), a = source.studio, b = target.studio
        for key in [\AppearanceSettings.panelBackgroundHex, \.highlightBackgroundHex, \.textColorHex, \.highlightTextColorHex,
                    \.labelColorHex, \.commentColorHex] as [SceneStudio.ColorKey] { b.setColor(key, SceneHex.opaque(a.color(key))!) }
        b.newScene()
        let origin = a.scene!, size = CGSize(width: 424, height: 68)
        func same<T: Equatable>(_ x: T, _ y: T, _ what: String) throws { try check(x == y, "\(id) \(what)：要 \(x)，得到 \(y)") }

        // 灯先放，免得改材质时自动补一盏。种类的顺序就是灯在最前
        for p in origin.parts {
            a.select(.part(p))
            if p.kind == .model { b.addModel(file: origin.string(p, "file"), name: a.partName) } else { b.addPart(p.kind) }
            b.linked = false
            b.followsSelected = a.followsSelected
            b.behind = a.behind
            b.fixedSize = a.fixedSize
            b.trail = a.trail
            b.pulseEnabled = a.pulseEnabled
            b.motionEnabled = a.motionEnabled
            for f in SceneStudio.PartField.allCases { b.set(f, a.value(f)) }
            for f in SceneStudio.PartField.allCases { try same(a.value(f), b.value(f), "\(a.partName) \(f)") }
            b.setPartColor(a.partColor(p))
            b.partName = a.partName
            func at(_ key: String, _ i: Int, _ fallback: Double) -> Double { origin.number(p, key, fallback, index: i) }
            b.movePart(b.part!, to: CGPoint(x: at("position", 0, 0.5) * size.width + at("offset", 0, 0),
                                            y: at("position", 1, 0.5) * size.height + at("offset", 1, 0)), in: size)
        }

        a.select(.panel)
        b.select(.panel)
        b.layoutTemplate = a.layoutTemplate
        for s in [SceneSlot.panel, .item, .header] { b.setBoard(s, a.hasBoard(s)) }
        try same(a.panelSlotsHere, b.panelSlotsHere, "底板")
        for s in a.panelSlotsHere + [.selected] {
            for vm in [a, b] {
                vm.select(s == .selected ? .highlight : .panel)
                if s != .selected { vm.slot = s }
            }
            if b.hasOwnColor { b.setMaterialColor(a.materialColor) }
            func copy() { for f in Material.allCases { b.set(f, a.value(f)) } }
            copy()
            b.chamfer = a.chamfer
            b.hasDots = a.hasDots
            b.gradientEnabled = a.gradientEnabled
            if let end = a.gradient?.color { b.setGradientColor(end) }
            if let line = a.outline {
                b.setOutlineColor(end: false, line.from)
                b.setOutlineColor(end: true, line.to)
                while !b.outlineMiddle.isEmpty { b.removeOutlineMiddle() }
                for (i, hex) in a.outlineMiddle.enumerated() { b.addOutlineMiddle(); b.setOutlineMiddle(at: i, hex) }
            }
            copy()   // 渐变和点阵打开以后，方向、点距等才有地方写
            for f in Material.allCases { try same(a.value(f), b.value(f), "\(s) \(f)") }
            try same([a.chamfer, a.hasDots, a.gradientEnabled], [b.chamfer, b.hasDots, b.gradientEnabled], "\(s) 开关")
            try same([a.gradient?.color, a.outline?.from, a.outline?.to] + a.outlineMiddle, [b.gradient?.color, b.outline?.from, b.outline?.to] + b.outlineMiddle, "\(s) 颜色")
        }

        b.setAmbientColor(a.ambientColor)
        b.ambientIntensity = a.ambientIntensity
        b.glare = a.glare
        b.setMarkerColor(a.markerColor)
        try same([a.ambientColor, a.markerColor], [b.ambientColor, b.markerColor], "环境光和标识颜色")
        try same([a.ambientIntensity, a.glare], [b.ambientIntensity, b.glare], "环境光和泛光")
        do {
            _ = try SceneTheme.load(b.scene!.data) { name in
                SceneFiles.find(name, in: SceneFiles.directories(target.dir)).flatMap { SceneFiles.read($0, limit: SceneFiles.maxModelBytes) }
            }
        } catch let e as SceneTheme.LoadError {
            throw Failure(detail: "\(id) 重搭后引擎不认：\(e.reason)", line: #line)
        }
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
        let box = CGSize(width: 500, height: 50), content = CGRect(x: -100, y: -60, width: 700, height: 170)
        func shown(_ v: inout CanvasViewport, _ w: Double, _ h: Double) -> (x: Double, w: Double) {
            let at = v.place(in: CGSize(width: w, height: h), box: box, content: content, backing: 2)
            return (at.x, 500 * v.zoom)
        }
        var v = CanvasViewport()
        try equal(500, shown(&v, 900, 400).w)
        try check(shown(&v, 420, 300).w < 320 && v.isFit && v.zoom < 0.7, "窄画布自动缩小")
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
        try equal(78, shown(&v, 900, 400).x + 500)
    }

    // MARK: 外观包

    /// 选中夜航，导入一个模型，得到自己的一份
    private static let night = """
        { "version": 1, "name": "夜航", "materials": { "a": { "base": "#202040" } }, "slots": { "panel": { "material": "a" } },
          "lights": [ { "position": [0.5, -1, 80] } ] }
        """
    private static func author(_ root: URL) throws -> Machine {
        let m = try Machine(root, scene: ("night", night))
        let glb = root.appendingPathComponent("cat.glb")
        try Data([7, 7, 7]).write(to: glb)
        m.importModel(glb) { _ in nil }
        return m
    }

    private static func packages(_ root: URL) throws {
        let a = try author(root), zip = root.appendingPathComponent("look.zip")
        try a.export(to: zip)
        let b = try Machine(root)
        try b.use(zip)
        try check(b.studio.isOwn && b.studio.sceneTitle == "夜航（我的）" && b.files(".glb") == a.files(".glb")
                  && b.studio.scene?.textWithoutName == a.studio.scene?.textWithoutName && b.onDisk.sceneTheme == b.studio.scene?.id, "导入带场景的外观")
        // 再导入一次、改了名字再导入，都还是这一份
        try b.use(zip)
        b.studio.renameScene("朋友的夜航")
        try b.use(zip)
        try check(b.own.count == 1 && b.studio.sceneTitle == "朋友的夜航", "反复导入越存越多")
        // 改过内容再导入：改过的那份保留，另存一份原样的
        b.studio.addPart(.ring)
        b.studio.renameScene("夜航（我的）")
        try b.use(zip)
        try check(b.own.count == 2 && b.studio.sceneTitle == "夜航（我的） 2" && !b.studio.scene!.parts.contains { $0.kind == .ring }, "改过的场景被覆盖")
        try a.use(zip)
        try equal(1, a.own.count)

        // 不盖掉已有的同名场景
        let c = try Machine(root, scene: ("night", night)), other = root.appendingPathComponent("night.zip")
        try c.export(to: other)
        let mine = night.replacingOccurrences(of: "#202040", with: "#FFFFFF")
        let d = try Machine(root, scene: ("night", mine), select: false)
        try d.use(other)
        try check(d.studio.scene!.id.hasPrefix("my-night-") && d.studio.sceneTitle == "夜航 2", "同名场景")
        try equal(mine, String(contentsOf: d.scenes.appendingPathComponent("night.json"), encoding: .utf8))

        // 画廊里的副本不受删除影响，导出的包指纹相同
        let read = try ThemeArchive.read(zip), folder = root.appendingPathComponent("gallery")
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        try read.install(in: folder)
        try read.writePackageRecord(in: folder)
        a.studio.deleteScene()
        try check(a.own.isEmpty && a.files(".glb").isEmpty, "删除场景应连带清理模型")
        a.store.appearance = try ThemeArchive.apply(AppearanceSettings.load(from: folder), from: folder, into: a.dir, keepingOtherStyleOf: a.store.appearance)
        try check(a.studio.isOwn && a.files(".glb").count == 1, "从画廊应用")
        let again = root.appendingPathComponent("again.zip")
        try ThemeArchive.exportOriginal(from: folder, to: again, signature: nil)
        let copy = try ThemeArchive.read(again)
        try check(copy.scene?.id == read.scene?.id && copy.scene?.models.count == 1 && copy.packageDigest == read.packageDigest, "画廊导出的包")

        // 写外观失败时，删掉刚写的场景
        let e = try Machine(root)
        try FileManager.default.setAttributes([.posixPermissions: 0o500], ofItemAtPath: e.dir.path)
        defer { try? FileManager.default.setAttributes([.posixPermissions: 0o700], ofItemAtPath: e.dir.path) }
        try check((try? read.apply(in: e.dir, keepingOtherStyleOf: AppearanceSettings())) == nil && e.own.isEmpty, "保存失败时留下了场景")
    }

    private static func badPackages(_ root: URL) throws {
        let a = try author(root), zip = root.appendingPathComponent("good.zip")
        try a.export(to: zip)
        let scene = "scenes/\(a.studio.scene!.id).json", model = "scenes/\(a.files(".glb")[0])"
        let work = root.appendingPathComponent("work")
        func damaged(_ name: String, remove: [String], write: [String: String] = [:]) throws -> URL {
            let bad = root.appendingPathComponent(name + ".zip")
            try FileManager.default.copyItem(at: zip, to: bad)
            func tool(_ args: [String]) throws {
                let p = Process()
                p.executableURL = URL(fileURLWithPath: "/usr/bin/zip")
                p.arguments = ["-q"] + args
                p.currentDirectoryURL = work
                try p.run()
                p.waitUntilExit()
            }
            try FileManager.default.createDirectory(at: work.appendingPathComponent("scenes"), withIntermediateDirectories: true)
            if !remove.isEmpty { try tool(["-d", bad.path] + remove) }
            for (path, text) in write {
                try text.write(to: work.appendingPathComponent(path), atomically: true, encoding: .utf8)
                try tool([bad.path, path])
            }
            return bad
        }
        func refused(_ bad: URL, line: Int = #line) throws -> String {
            let m = try Machine(root), before = m.onDisk
            do { try m.use(bad) } catch {
                try check(m.files(".json").isEmpty && m.onDisk == before, "失败后留下了文件", line: line)
                return error.localizedDescription
            }
            throw Failure(detail: "接受了错误的外观包", line: line)
        }
        try check(refused(damaged("missing", remove: [model])).contains("缺少"), "缺模型的提示")
        _ = try refused(damaged("broken", remove: [scene], write: [scene: "{"]))
        _ = try refused(damaged("escape", remove: [scene], write: [scene: #"{"name":"x","models":[{"file":"../../evil.glb","position":[0,0]}]}"#]))
        // 没带场景的旧包照常导入，场景编号原样保留
        let plain = try Machine(root)
        try plain.use(damaged("old", remove: [scene, model]))
        try check(plain.onDisk.sceneTheme == a.studio.scene!.id && plain.files(".json").isEmpty, "旧包应照常导入")
    }
}
