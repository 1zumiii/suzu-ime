import AppKit

/// 画布上的样子：外观加上场景文件的内容。场景就地改时外观里的编号不变，只比外观看不出来
struct CanvasLook: Equatable {
    var settings: AppearanceSettings
    var scene: String

    /// 注释、AI 标记等使用习惯换主题时会保留，改它们不算改主题
    static func == (a: CanvasLook, b: CanvasLook) -> Bool {
        a.scene == b.scene && a.settings.adoptingOtherStyle(from: b.settings) == b.settings
    }
}

/// 套用主题之前的画布里，外观以外的部分：场景内容和当时用的主题
struct PreviousCanvas {
    var look: CanvasLook
    var themeID: String?
}

extension SettingsStore {
    /// 已写进文件的画布
    var savedLook: CanvasLook {
        flushPendingAppearance()
        return CanvasLook(settings: appearance, scene: Self.sceneText(appearance.sceneTheme, in: userDataDir))
    }

    /// 内置场景的内容不会变，不在用户目录里，记为空
    static func sceneText(_ id: String, in dir: URL) -> String {
        guard !id.isEmpty else { return "" }
        return SceneFiles.read(SceneFiles.directory(in: dir).appendingPathComponent(id + ".json"), limit: SceneFiles.maxThemeBytes)
            .map { String(decoding: $0, as: UTF8.self) } ?? ""
    }
}

// MARK: - 我的主题即改即存，主题包只读
//
// 用着“我的主题”时，画布上的改动停手后存回那张卡片，换主题、导出、退出前先存完。
// 用着主题包时不碰原件，改动放进临时画布：固定只有一份，切走再回来还在，改下一个主题包时换掉。另存后才成为一张卡片。

extension ThemeLibraryStore {
    private static let autosaveDelay = 1.0
    /// 前 6 位也用作场景编号的后缀
    static let scratchID = "000000-scratch"
    private var scratchFolder: URL { userDataDir.appendingPathComponent("gallery/scratch", isDirectory: true) }

    /// 当前用的卡片，含临时画布
    var activeItem: GalleryThemeItem? { activeThemeId == Self.scratchID ? scratch : items.first { $0.id == activeThemeId } }

    func readScratch() -> GalleryThemeItem? {
        let decoder = JSONDecoder()
        decoder.dateDecodingStrategy = .iso8601
        guard let raw = try? Data(contentsOf: scratchFolder.appendingPathComponent(GalleryThemeMeta.fileName)),
              let meta = try? decoder.decode(GalleryThemeMeta.self, from: raw),
              let look = try? Data(contentsOf: scratchFolder.appendingPathComponent(AppearanceSettings.fileName)),
              let settings = try? JSONDecoder().decode(AppearanceSettings.self, from: look) else { return nil }
        return GalleryThemeItem(meta: meta, folderURL: scratchFolder, settings: settings.clamped())
    }

    /// 让画布与主题库相互知道。启动时核对记着的主题是不是画布上这个：上次可能没来得及存，或外观在别处换过，那就不往卡片里写
    func attached(to store: SettingsStore) -> ThemeLibraryStore {
        canvas = store
        store.themes = self
        identify()
        watchFolder()
        quitObserver = NotificationCenter.default.addObserver(forName: NSApplication.willTerminateNotification, object: nil, queue: .main) { [weak self] _ in
            MainActor.assumeIsolated { self?.saveCard() }
        }
        return self
    }

    /// 外观整个换过之后，认出画布上是哪个主题，记着的优先。都不是就放进临时画布
    func identify() {
        autosave?.cancel()
        guard let canvas else { return }
        let look = canvas.savedLook, all = items + (scratch.map { [$0] } ?? [])
        let ordered = all.filter { $0.id == activeThemeId } + all.filter { $0.id != activeThemeId }
        if let item = ordered.first(where: { holds($0, look, in: canvas.userDataDir) }) {
            settle(item, look)
        } else {
            (activeThemeId, cardLook, packageLook) = (Self.scratchID, nil, nil)
            saveCard()
        }
    }

    /// 画布上就是这张卡片的样子
    private func settle(_ item: GalleryThemeItem, _ look: CanvasLook) {
        activeThemeId = item.id
        let own = item.id == Self.scratchID || item.meta.source == .custom
        cardLook = own ? look : nil
        packageLook = own ? nil : (item.id, look)
    }

    /// 画布存进文件之后
    func canvasSaved() {
        guard let canvas, !canvas.themeBusy else { return }
        autosave?.cancel()
        let look = canvas.savedLook
        if let packageLook {
            // 撤销回主题包原来的样子，又算在用它
            if packageLook.look == look, items.contains(where: { $0.id == packageLook.id }) { activeThemeId = packageLook.id; return }
            if activeThemeId == packageLook.id { cardLook = nil }
        }
        if activeItem?.meta.source != .custom { activeThemeId = Self.scratchID }
        guard look != cardLook else { return }
        let work = DispatchWorkItem { [weak self] in self?.saveCard() }
        autosave = work
        DispatchQueue.main.asyncAfter(deadline: .now() + Self.autosaveDelay, execute: work)
    }

    /// 把画布存回当前的“我的主题”或临时画布。没改过、用的是主题包时什么也不做
    func saveCard() {
        autosave?.cancel()
        autosave = nil
        guard let canvas else { return }
        let look = canvas.savedLook   // 还有没写的改动时会先走到 canvasSaved，用着主题包的就转到临时画布
        let temporary = activeThemeId == Self.scratchID
        guard look != cardLook, temporary || activeItem?.meta.source == .custom else { return }
        guard !busy, !canvas.skinBusy, !canvas.themeBusy else { return canvasSaved() }
        do {
            var meta = activeItem?.meta ?? GalleryThemeMeta(id: Self.scratchID, name: String(localized: "临时画布"))
            if let item = activeItem, !temporary { keepOpened(item) }
            meta.updatedAt = Date()
            (meta.contentDigest, meta.signature, meta.packageDigest, meta.fileHashes) = (nil, nil, nil, nil)
            try Self.replaceCard(at: activeItem?.folderURL ?? scratchFolder, meta: meta) { try ThemeArchive.store(look.settings, from: canvas.userDataDir, in: $0) }
            // 图片没换时预览还能用，卡片不闪
            if cardLook.map({ ThemeArchive.referencedImages($0.settings) }) != ThemeArchive.referencedImages(look.settings) { previewCache[meta.id] = nil }
            digestCache[meta.id] = nil
            cardLook = look
            refresh()
        } catch {
            say(String(localized: "主题没有存上：\(error.localizedDescription)"), .error)
        }
    }

    /// 换上了某个主题，或把画布存成了一张新卡片
    func opened(_ id: String, _ look: CanvasLook) {
        autosave?.cancel()
        try? FileManager.default.removeItem(at: openedRoot)
        if let item = id == Self.scratchID ? scratch : items.first(where: { $0.id == id }) { settle(item, look) }
        canvasSaved()   // 存的时候又改过
    }

    /// 临时画布已经另存成卡片，不用再留
    func clearScratch() {
        try? FileManager.default.removeItem(at: scratchFolder)
        invalidateCaches(for: Self.scratchID)
        scratch = nil
    }

    /// 撤销套用之后：回到当时的主题。那张卡片与画布不一样时跟着存回去
    func returned(to id: String?) {
        guard let canvas else { return }
        autosave?.cancel()
        try? FileManager.default.removeItem(at: openedRoot)
        activeThemeId = id == Self.scratchID || items.contains { $0.id == id } ? id : Self.scratchID
        (cardLook, packageLook) = (nil, nil)
        let look = canvas.savedLook
        if let item = activeItem, holds(item, look, in: canvas.userDataDir) { settle(item, look) } else { canvasSaved() }
    }

    /// 卡片删掉了，画布上的样子不受影响
    func removed(_ id: String) {
        guard activeThemeId == id else { return }
        (activeThemeId, cardLook, packageLook) = (Self.scratchID, nil, nil)
        canvasSaved()
    }

    // MARK: 恢复到打开时的样子

    /// 当前主题打开时的原样，第一次改动前留一份，只留当前这一个
    private var openedRoot: URL { userDataDir.appendingPathComponent("gallery/opened", isDirectory: true) }
    private func openedCopy(_ item: GalleryThemeItem) -> URL { openedRoot.appendingPathComponent(item.id, isDirectory: true) }

    private func keepOpened(_ item: GalleryThemeItem) {
        let fm = FileManager.default, copy = openedCopy(item)
        guard !fm.fileExists(atPath: copy.path) else { return }
        try? fm.removeItem(at: openedRoot)
        try? fm.createDirectory(at: openedRoot, withIntermediateDirectories: true)
        try? fm.copyItem(at: item.folderURL, to: copy)
    }

    func canRevert(_ item: GalleryThemeItem) -> Bool {
        item.id == activeThemeId && item.id != Self.scratchID && FileManager.default.fileExists(atPath: openedCopy(item).path)
    }

    /// 卡片和画布都回到打开时的样子。名称和收藏不变，可以撤销
    func revert(_ item: GalleryThemeItem) {
        guard canRevert(item), let canvas, !busy, !canvas.skinBusy, !canvas.themeBusy else { return }
        saveCard()
        let copy = openedCopy(item)
        do {
            var meta = items.first { $0.id == item.id }?.meta ?? item.meta
            meta.updatedAt = Date()
            try Self.replaceCard(at: item.folderURL, meta: meta) { temp in
                try FileManager.default.removeItem(at: temp)
                try FileManager.default.copyItem(at: copy, to: temp)
            }
            invalidateCaches(for: item.id)
            refresh()
            if let now = items.first(where: { $0.id == item.id }) { apply(now, to: canvas, toastPrefix: String(localized: "已恢复")) }
        } catch {
            say(String(localized: "恢复失败：\(error.localizedDescription)"), .error)
        }
    }

    // MARK: 文件

    /// 在旁边写好再整个换上，中途失败时原来的不动
    private static func replaceCard(at folder: URL, meta: GalleryThemeMeta, _ fill: (URL) throws -> Void) throws {
        let fm = FileManager.default
        let temp = folder.deletingLastPathComponent().appendingPathComponent(".tmp-\(UUID().uuidString.lowercased())", isDirectory: true)
        try fm.createDirectory(at: temp, withIntermediateDirectories: true)
        do {
            try fill(temp)
            try writeMeta(meta, to: temp)
            if fm.fileExists(atPath: folder.path) { _ = try fm.replaceItemAt(folder, withItemAt: temp) } else { try fm.moveItem(at: temp, to: folder) }
        } catch {
            try? fm.removeItem(at: temp)
            throw error
        }
    }

    /// 卡片和画布是不是一个样子。图片、场景的编号在两边不同，按内容比；换主题时保留的使用习惯不算
    private func holds(_ item: GalleryThemeItem, _ look: CanvasLook, in dir: URL) -> Bool {
        func plain(_ s: AppearanceSettings) -> AppearanceSettings {
            var s = s.adoptingOtherStyle(from: look.settings)
            s.otherBasicStyle = nil
            s.sceneTheme = SceneIdentity(s.sceneTheme).baseID
            return s.clamped()
        }
        func scene(_ id: String, _ dir: URL) -> String {
            guard !id.isEmpty, let data = SceneFiles.find(id + ".json", in: SceneFiles.directories(dir)).flatMap({ SceneFiles.read($0, limit: SceneFiles.maxThemeBytes) }) else { return "" }
            return SceneDocument(id: id, text: String(decoding: data, as: UTF8.self))?.textWithoutName ?? ""
        }
        let a = plain(item.settings), b = plain(look.settings)
        guard a.sceneTheme == b.sceneTheme, a.fontSize == b.fontSize, a.decorationsEnabled == b.decorationsEnabled,
              scene(item.settings.sceneTheme, item.folderURL) == scene(look.settings.sceneTheme, dir) else { return false }
        return ThemeVerification.contentDigest(settings: a, in: item.folderURL) == ThemeVerification.contentDigest(settings: b, in: dir)
    }
}
