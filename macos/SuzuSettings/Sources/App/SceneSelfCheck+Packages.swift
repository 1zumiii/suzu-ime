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

    /// 主题是整套换：上一个主题的场景不留。连着换几个，仍能回到自己最后调的样子。开关装饰只动开关本身
    static func themes(_ root: URL) throws {
        // 画廊库会把“当前使用”记进偏好，跑完还原
        let defaults = UserDefaults.standard, key = ThemeLibraryStore.activeIdKey, before = defaults.object(forKey: key)
        defer { defaults.set(before, forKey: key) }
        let m = try author(root), library = ThemeLibraryStore(userDataDir: m.dir)
        func wait(_ start: () -> Void) {
            start()
            let limit = Date(timeIntervalSinceNow: 10)
            while library.busy || m.store.themeBusy, Date() < limit { RunLoop.main.run(mode: .default, before: Date(timeIntervalSinceNow: 0.02)) }
        }
        wait { library.saveCurrent(name: "带场景", from: m.store) }
        m.studio.removeScene()
        m.store.updateAppearance { $0.cornerRadius = 3 }
        wait { library.saveCurrent(name: "普通", from: m.store) }
        guard let scene = library.items.first(where: { $0.meta.name == "带场景" }), let plain = library.items.first(where: { $0.meta.name == "普通" }) else {
            throw Failure(detail: "没有存进我的主题", line: #line)
        }
        try equal(2, library.filteredItems(for: .custom).count)
        m.store.updateAppearance { $0.cornerRadius = 11 }
        m.save()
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
