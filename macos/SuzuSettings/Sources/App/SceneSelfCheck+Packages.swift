import AppKit

/// 主题包带场景的导出、导入，以及从资源库套用
extension SceneSelfCheck {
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

    static func packages(_ root: URL) throws {
        let a = try author(root), zip = root.appendingPathComponent("look.zip")
        try a.export(to: zip)
        let b = try Machine(root)
        try b.use(zip)
        try check(b.studio.isOwn && b.studio.sceneTitle == "夜航" && b.files(".glb") == a.files(".glb")
                  && b.studio.scene?.textWithoutName == a.studio.scene?.textWithoutName && b.onDisk.sceneTheme == b.studio.scene?.id, "导入带场景的外观")
        // 再导入一次、改了名字再导入，都还是这一份
        try b.use(zip)
        b.studio.renameScene("朋友的夜航")
        try b.use(zip)
        try check(b.own.count == 1 && b.studio.sceneTitle == "朋友的夜航", "反复导入越存越多")
        // 改过内容再导入：改过的那份保留，另存一份原样的
        b.studio.addPart(.ring)
        b.studio.renameScene("夜航")
        try b.use(zip)
        try check(b.own.count == 2 && b.studio.sceneTitle == "夜航 2" && !b.studio.scene!.parts.contains { $0.kind == .ring }, "改过的场景被覆盖")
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

        // 本机已有一样的只读场景时直接用，不再多出“夜航 2”
        let same = try Machine(root, scene: ("night", night), select: false)
        try same.use(other)
        try check(same.onDisk.sceneTheme == "night" && same.files(".json") == ["night.json"], "一样的场景又存了一份")

        // 画廊里的副本不受删除影响，导出的包指纹相同
        let read = try ThemeArchive.read(zip), folder = root.appendingPathComponent("gallery")
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        try read.install(in: folder)
        try read.writePackageRecord(in: folder)
        a.studio.saveScene(as: "夜灯")
        a.studio.deleteScene()
        try check(a.own.isEmpty && a.files(".glb").isEmpty, "删除场景应连带清理模型")
        a.store.appearance = try ThemeArchive.apply(AppearanceSettings.load(from: folder), from: folder, into: a.dir, keepingOtherStyleOf: a.store.appearance, slot: "a1b2c3")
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

    /// 新出现的在线外观按日期插进本地外观之间，之后位置不动
    private static func galleryOrder() throws {
        func day(_ d: Int) -> String { "2026-12-\(d)" }
        func local(_ id: String, _ d: Int) throws -> GalleryThemeItem {
            let created = try Date(day(d), strategy: .iso8601.year().month().day())
            return GalleryThemeItem(meta: GalleryThemeMeta(id: id, name: id, author: "", source: .custom, createdAt: created),
                                    folderURL: URL(fileURLWithPath: "/"), settings: AppearanceSettings())
        }
        func remote(_ id: String, _ published: String) throws -> GalleryCatalog.Theme {
            let json = #"{"id":"\#(id)","name":"\#(id)","author":"","version":"1.0.0","publishedAt":"\#(published)","package":{"path":"p.zip","size":1,"sha256":"00"}}"#
            return try JSONDecoder().decode(GalleryCatalog.Theme.self, from: Data(json.utf8))
        }
        let locals = [try local("b", 28), try local("a", 20)]
        let online = [try remote("old", day(19)), try remote("undated", ""), try remote("mid", day(26)), try remote("new", day(29))]
        let first = GalleryOrdering.merge(slots: [], locals: locals, remote: online).map(\.id)
        try equal(["G:new", "L:b", "G:mid", "L:a", "G:old", "G:undated"], first)
        // 先只显示了本地的，目录后到，结果一样
        try equal(first, GalleryOrdering.merge(slots: ["L:b", "L:a"], locals: locals, remote: online).map(\.id))
        try equal(first, GalleryOrdering.merge(slots: first, locals: locals, remote: online).map(\.id))
    }

    /// 主题是整套换：上一个主题的场景不留。连着换几个，仍能回到自己最后调的样子。开关装饰只动开关本身
    static func themes(_ root: URL) throws {
        try galleryOrder()
        // 画廊库会把“当前使用”记进偏好，跑完还原
        let defaults = UserDefaults.standard, key = ThemeLibraryStore.activeIdKey, before = defaults.object(forKey: key)
        defer { defaults.set(before, forKey: key) }
        let m = try author(root), library = ThemeLibraryStore(userDataDir: m.dir).attached(to: m.store)
        func wait(_ start: () -> Void) {
            start()
            let limit = Date(timeIntervalSinceNow: 10)
            while library.busy || m.store.themeBusy, Date() < limit { RunLoop.main.run(mode: .default, before: Date(timeIntervalSinceNow: 0.02)) }
        }
        // 下面试的是主题包：只读，怎么改都不影响它
        func date(_ item: GalleryThemeItem, _ created: TimeInterval) throws {
            var meta = item.meta
            meta.source = .imported
            meta.createdAt = Date(timeIntervalSince1970: created)
            try ThemeLibraryStore.writeMeta(meta, to: item.folderURL)
        }
        wait { library.saveCurrent(name: "带场景", from: m.store) }
        try date(library.items[0], 2000)
        library.refresh()
        m.studio.removeScene()
        m.store.updateAppearance { $0.cornerRadius = 3 }
        wait { library.saveCurrent(name: "普通", from: m.store) }
        guard let scene = library.items.first(where: { $0.meta.name == "带场景" }), let plain = library.items.first(where: { $0.meta.name == "普通" }) else {
            throw Failure(detail: "没有存进我的主题", line: #line)
        }
        // 从新到旧，按加入的时间：改名不会跳到前面。拖过之后按拖的来，新加的仍在最前
        try date(scene, 2000); try date(plain, 1000)
        library.refresh()
        try equal(["带场景", "普通"], library.items.map(\.meta.name))
        library.rename(library.items[1], to: "普通二")
        try equal(["带场景", "普通二"], library.items.map(\.meta.name))
        library.adoptOrder(GalleryOrdering.keys(library.items).reversed())
        library.refresh()
        try equal(["带场景", "普通二"], library.items.map(\.meta.name))
        library.moveItem(fromId: plain.id, toId: scene.id); library.persistOrder(); library.refresh()
        try equal(["普通二", "带场景"], library.items.map(\.meta.name))
        library.identify()
        try equal(plain.id, library.activeThemeId)
        m.store.updateAppearance { $0.cornerRadius = 11 }
        m.save()
        try equal(ThemeLibraryStore.scratchID, library.activeThemeId)
        wait { library.apply(scene, to: m.store) }
        try check(m.studio.sceneActive && m.store.appearance.cornerRadius != 11, "套用带场景的主题")
        wait { library.apply(plain, to: m.store) }
        try check(!m.studio.sceneActive && m.store.appearance.cornerRadius == 3, "整套换掉")
        wait { library.apply(scene, to: m.store) }
        m.store.restorePreviousAppearance()
        try check(!m.studio.sceneActive && m.store.appearance.cornerRadius == 11, "回到最后一次自己调的样子")
        try check(!m.studio.canUndo, "恢复后没有可撤销的")

        // 套用后又调过：先撤销自己的改动，再撤销才回到套用之前
        wait { library.apply(plain, to: m.store) }
        try check(m.studio.canUndo, "刚套用就能撤销")
        m.store.updateAppearance { $0.cornerRadius = 8 }
        m.studio.undo()
        try check(m.store.appearance.cornerRadius == 3 && m.studio.canUndo, "先撤销自己的改动")
        m.studio.undo()
        try check(m.store.appearance.cornerRadius == 11 && !m.studio.canUndo && m.onDisk.cornerRadius == 11, "再撤销回到套用之前")

        // 提示上的“撤销”，只对那一次套用起作用
        func undoButton() throws -> AppToast.Action {
            guard let action = AppToast.shared.current?.action else { throw Failure(detail: "提示没有带撤销", line: #line) }
            return action
        }
        wait { library.apply(plain, to: m.store) }
        let first = try undoButton()
        first.run()
        try check(m.store.appearance.cornerRadius == 11, "按提示上的撤销")
        wait { library.apply(plain, to: m.store) }
        first.run()
        try check(m.store.appearance.cornerRadius == 3, "旧提示的按钮不再起作用")
        try undoButton().run()

        var off = m.store.appearance
        off.decorationsEnabled.toggle()
        m.studio.setShown(.decor, off.decorationsEnabled)
        try equal(off, m.store.appearance)
    }

    /// 我的主题即改即存；主题包只读，改动只进临时画布，另存才留下
    static func autosave(_ root: URL) throws {
        let defaults = UserDefaults.standard, key = ThemeLibraryStore.activeIdKey, before = defaults.object(forKey: key)
        defer { defaults.set(before, forKey: key) }
        defaults.removeObject(forKey: key)
        let m = try author(root), library = ThemeLibraryStore(userDataDir: m.dir).attached(to: m.store)
        func wait(_ start: () -> Void) {
            start()
            let limit = Date(timeIntervalSinceNow: 10)
            while library.busy || m.store.themeBusy, Date() < limit { RunLoop.main.run(mode: .default, before: Date(timeIntervalSinceNow: 0.02)) }
        }
        func card(_ name: String, line: Int = #line) throws -> GalleryThemeItem {
            guard let item = library.items.first(where: { $0.meta.name == name }) else { throw Failure(detail: "没有 \(name)", line: line) }
            return item
        }
        func rings(_ item: GalleryThemeItem) -> Int {
            SceneDocument(id: item.settings.sceneTheme, text: SettingsStore.sceneText(item.settings.sceneTheme, in: item.folderURL))?.parts.filter { $0.kind == .ring }.count ?? -1
        }
        func apply(_ name: String) throws { let item = try card(name); wait { library.apply(item, to: m.store) } }
        func canvasRings() -> Int { m.studio.scene?.parts.filter { $0.kind == .ring }.count ?? -1 }

        for name in ["甲", "乙", "包"] { wait { library.saveCurrent(name: name, from: m.store) } }
        var meta = try card("包").meta
        meta.source = .imported
        try ThemeLibraryStore.writeMeta(meta, to: card("包").folderURL)
        library.refresh()

        // 改了马上换走：场景和外观的改动都在，别的卡片不受影响
        try apply("甲")
        m.store.updateAppearance { $0.cornerRadius = 7 }
        m.studio.addPart(.ring)
        try apply("乙")
        try check(try card("甲").settings.cornerRadius == 7 && rings(card("甲")) == 1 && rings(card("乙")) == 0 && canvasRings() == 0, "换走前没存好")
        try apply("甲")
        try check(m.store.appearance.cornerRadius == 7 && canvasRings() == 1, "回来后改动不在")

        // 停手后自己存，改名和收藏不丢
        m.store.updateAppearance { $0.cornerRadius = 9 }
        let limit = Date(timeIntervalSinceNow: 6)
        while try card("甲").settings.cornerRadius != 9, Date() < limit { RunLoop.main.run(mode: .default, before: Date(timeIntervalSinceNow: 0.05)) }
        try equal(9, card("甲").settings.cornerRadius)

        // 恢复到打开时的样子，再撤销，卡片跟着画布
        let opened = try card("甲")
        try check(library.canRevert(opened), "改过却不能恢复")
        wait { library.revert(opened) }
        try check(m.store.appearance.cornerRadius == 7 && (try card("甲")).settings.cornerRadius == 7 && !library.canRevert(try card("甲")), "恢复到打开时")
        m.store.restorePreviousAppearance()
        library.saveCard()
        try check(m.store.appearance.cornerRadius == 9 && (try card("甲")).settings.cornerRadius == 9, "撤销恢复")

        // 套用后点撤销：回到原来的主题，之后改的也是它
        try apply("乙")
        m.store.restorePreviousAppearance()
        try equal(try card("甲").id, library.activeThemeId)
        m.store.updateAppearance { $0.cornerRadius = 10 }
        library.saveCard()
        try check(try card("甲").settings.cornerRadius == 10 && card("乙").settings.cornerRadius != 10, "撤销后存错了卡片")

        // 主题包：反复套用、反复改，卡片不变，不多出卡片，也不多出场景文件
        let packed = try ThemeLibraryStore.fileStamps(card("包").folderURL)
        try apply("包")
        let scenes = m.own.count
        for radius in [2.0, 4, 6] {
            try apply("包")
            m.studio.addPart(.ring)
            m.store.updateAppearance { $0.cornerRadius = radius }
            library.saveCard()
            try equal(ThemeLibraryStore.scratchID, library.activeThemeId)
        }
        try equal(packed, ThemeLibraryStore.fileStamps(card("包").folderURL))
        try check(library.items.count == 3 && m.own.count == scenes, "主题包改一次就多一份")

        // 切走再点临时画布，改动还在；撤回原样又算主题包
        try apply("乙")
        let scratch = library.scratch!
        wait { library.apply(scratch, to: m.store) }
        try check(m.store.appearance.cornerRadius == 6 && canvasRings() == 1 && library.activeThemeId == ThemeLibraryStore.scratchID, "临时画布没留住")
        try apply("包")
        m.store.updateAppearance { $0.showCommentText.toggle() }
        m.save()
        try equal(try card("包").id, library.activeThemeId)
        m.store.updateAppearance { $0.cornerRadius = 5 }
        m.save()
        m.studio.undo()
        m.save()
        try equal(try card("包").id, library.activeThemeId)

        // 另存后成为自己的卡片，临时画布清空
        m.store.updateAppearance { $0.cornerRadius = 12 }
        library.saveCard()
        wait { library.saveCurrent(name: "丙", from: m.store) }
        m.store.updateAppearance { $0.cornerRadius = 13 }
        library.saveCard()
        try check(try library.scratch == nil && card("丙").settings.cornerRadius == 13, "另存之后")

        // 重开：认得出当前的主题；画布在别处换过就不写进卡片
        let again = ThemeLibraryStore(userDataDir: m.dir).attached(to: m.store)
        try equal(try card("丙").id, again.activeThemeId)
        m.store.appearance.cornerRadius = 1
        let third = ThemeLibraryStore(userDataDir: m.dir).attached(to: m.store)
        try check(third.activeThemeId == ThemeLibraryStore.scratchID && third.items.first { $0.meta.name == "丙" }?.settings.cornerRadius == 13
                  && third.scratch?.settings.cornerRadius == 1, "别处换过的外观写进了卡片")

        // 删掉正在用的：画布不变，留在临时画布里
        try third.delete(card("甲"))
        try check(third.items.count == 3 && m.store.appearance.cornerRadius == 1, "删除")
    }

    static func badPackages(_ root: URL) throws {
        let a = try author(root), zip = root.appendingPathComponent("good.zip")
        try a.export(to: zip)
        let sceneID = try ThemeArchive.read(zip).scene!.id
        try check(sceneID.hasPrefix("my-night-"), "草稿的编号不出本机")
        let scene = "scenes/\(sceneID).json", model = "scenes/\(a.files(".glb")[0])"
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
        try check(plain.onDisk.sceneTheme == sceneID && plain.files(".json").isEmpty, "旧包应照常导入")
    }
}
