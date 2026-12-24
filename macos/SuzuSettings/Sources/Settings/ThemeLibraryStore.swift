import AppKit
import CryptoKit
import Foundation
import ImageIO
import UniformTypeIdentifiers

enum GalleryThemeSource: String, Codable, CaseIterable, Sendable {
    case imported
    case custom
    case gallery

    var title: String {
        switch self {
        case .imported: return String(localized: "已导入")
        case .custom: return String(localized: "自制")
        case .gallery: return String(localized: "画廊")
        }
    }
}

enum GalleryFilter: String, CaseIterable, Identifiable {
    case all
    case official
    case scene
    case favorites
    case imported
    case custom

    var id: String { rawValue }

    var title: String {
        switch self {
        case .all: return String(localized: "全部")
        case .official: return String(localized: "官方")
        case .scene: return String(localized: "实时渲染")
        case .favorites: return String(localized: "收藏")
        case .imported: return String(localized: "主题包")
        case .custom: return String(localized: "我的主题")
        }
    }
}

/// 单个本地外观的元数据，预留未来在线画廊清单与版本更新字段。
struct GalleryThemeMeta: Codable, Equatable, Sendable {
    var id: String
    var name: String
    var author: String = ""
    var source: GalleryThemeSource = .custom
    var version: String = "1.0.0"
    var createdAt: Date = Date()
    var updatedAt: Date = Date()
    var galleryId: String? = nil
    var favorite: Bool = false
    /// 内容 SHA-256 指纹（仅用于本地快速验真；展示认证图标时仍会与可信源比对，防篡改）
    var contentDigest: String? = nil
    /// 官方 Ed25519 私钥对 packageDigest 的 Base64 签名（来自外观包或画廊索引）
    var signature: String? = nil
    /// 导入时算出的外观包指纹（见 ThemeVerification.packageDigest）
    var packageDigest: String? = nil
    /// 导入时文件夹内各文件的 SHA-256，之后据此复核本地文件没被改过
    var fileHashes: [String: String]? = nil
    /// 签名规范定下前就在本机的官方外观，按旧指纹认出后记为官方
    var legacyOfficial: Bool = false

    static let fileName = "meta.json"

    enum CodingKeys: String, CodingKey {
        case id, name, author, source, version, createdAt, updatedAt, galleryId, favorite, contentDigest, signature
        case packageDigest, fileHashes, legacyOfficial
    }

    init(id: String, name: String, author: String = "", source: GalleryThemeSource = .custom,
         version: String = "1.0.0", createdAt: Date = Date(), updatedAt: Date = Date(),
         galleryId: String? = nil, favorite: Bool = false, contentDigest: String? = nil,
         signature: String? = nil, packageDigest: String? = nil, fileHashes: [String: String]? = nil) {
        self.packageDigest = packageDigest
        self.fileHashes = fileHashes
        self.id = id
        self.name = name
        self.author = author
        self.source = source
        self.version = version
        self.createdAt = createdAt
        self.updatedAt = updatedAt
        self.galleryId = galleryId
        self.favorite = favorite
        self.contentDigest = contentDigest
        self.signature = signature
    }

    init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        id = try c.decode(String.self, forKey: .id)
        name = try c.decode(String.self, forKey: .name)
        author = try c.decodeIfPresent(String.self, forKey: .author) ?? ""
        source = try c.decodeIfPresent(GalleryThemeSource.self, forKey: .source) ?? .custom
        version = try c.decodeIfPresent(String.self, forKey: .version) ?? "1.0.0"
        createdAt = try c.decodeIfPresent(Date.self, forKey: .createdAt) ?? Date()
        updatedAt = try c.decodeIfPresent(Date.self, forKey: .updatedAt) ?? Date()
        galleryId = try c.decodeIfPresent(String.self, forKey: .galleryId)
        favorite = try c.decodeIfPresent(Bool.self, forKey: .favorite) ?? false
        contentDigest = try c.decodeIfPresent(String.self, forKey: .contentDigest)
        signature = try c.decodeIfPresent(String.self, forKey: .signature)
        packageDigest = try c.decodeIfPresent(String.self, forKey: .packageDigest)
        fileHashes = try c.decodeIfPresent([String: String].self, forKey: .fileHashes)
        legacyOfficial = try c.decodeIfPresent(Bool.self, forKey: .legacyOfficial) ?? false
    }
}

struct GalleryThemeItem: Identifiable, Equatable, Sendable {
    var meta: GalleryThemeMeta
    var folderURL: URL
    var settings: AppearanceSettings

    var id: String { meta.id }
}

extension AppearanceSettings {
    /// 场景主题：底板、光影和动画由渲染引擎现画
    var usesScene: Bool { !sceneTheme.isEmpty }
}

/// 渲染迷你预览所需的图片缓存，按主题 id 存储。
struct GalleryPreviewMedia {
    var background: CGImage?
    var widget: CGImage?
    var frame: SkinFrame.Pieces = [:]
    /// 场景外观的效果图（2 倍像素），只有还没下载的在线外观用
    var scene: CGImage?
    /// 有动图或背景滚动：卡片右上角标“动态”
    var animated = false
}

@MainActor
final class ThemeLibraryStore: ObservableObject {
    @Published var items: [GalleryThemeItem] = []
    @Published var busy = false
    @Published var toast: String? {
        didSet { scheduleToastDismiss() }
    }
    @Published var activeThemeId: String? {
        didSet {
            UserDefaults.standard.set(activeThemeId, forKey: Self.activeIdKey)
        }
    }

    private var toastTask: Task<Void, Never>?
    /// 下一次 toast 赋值是否为“进行中”提示（不自动消失）。不再靠匹配“正在”二字，换语言后也成立。
    private var toastIsProgress = false
    // 卡片数据缓存，由 GalleryCardPrep.swift 在后台准备
    var previewCache: [String: GalleryPreviewMedia] = [:]
    var verifiedCache: [String: Bool] = [:]
    var digestCache: [String: String] = [:]
    /// 后台准备卡片的任务；切换页面或刷新时不重复启动
    var prepTask: Task<Void, Never>?
    /// 最近一次套用之后画布的样子
    var appliedLook: CanvasLook?
    /// 以下见 ThemeAutosave。临时画布，没改过主题包时为空
    @Published var scratch: GalleryThemeItem?
    weak var canvas: SettingsStore?
    /// 当前“我的主题”或临时画布里存着的样子；刚套用的主题包原来的样子
    var cardLook: CanvasLook?
    var packageLook: (id: String, look: CanvasLook)?
    var autosave: DispatchWorkItem?
    var quitObserver: NSObjectProtocol?
    let userDataDir: URL

    var themesRoot: URL {
        userDataDir.appendingPathComponent("gallery", isDirectory: true)
            .appendingPathComponent("themes", isDirectory: true)
    }

    static let activeIdKey = "galleryActiveThemeId"

    init(userDataDir: URL) {
        self.userDataDir = userDataDir
        self.activeThemeId = UserDefaults.standard.string(forKey: Self.activeIdKey)
        refresh()
        // 官方预设摘要要解压、落盘、哈希全部内置外观包，只在打开画廊页时才算（见 GalleryView.onAppear）
    }

    /// 画廊的提示：记在 toast 里（无窗口自检会读），并交给 AppToast 显示
    func say(_ text: String, _ style: AppToast.Style, action: AppToast.Action? = nil) {
        toastIsProgress = style == .progress
        toast = text
        AppToast.shared.show(text, style, action: action)
    }

    private func showProgress(_ text: String) {
        say(text, .progress)
    }

    private func scheduleToastDismiss() {
        toastTask?.cancel()
        let sticky = toastIsProgress
        toastIsProgress = false
        guard let current = toast, !current.isEmpty else { return }
        // 进行中提示不提前消掉，等完成后的结果提示再自动淡出
        if sticky { return }
        toastTask = Task { [weak self] in
            try? await Task.sleep(for: .milliseconds(2500))
            guard !Task.isCancelled, let self, self.toast == current else { return }
            self.toast = nil
        }
    }

    /// 手动拖过才有的排序文件，没有就从新到旧排。旧的 order.json 是自动写的，不代表用户排过，不再读
    private var orderFileURL: URL {
        userDataDir.appendingPathComponent("gallery", isDirectory: true)
            .appendingPathComponent("custom-order.json")
    }

    private func loadOrder() -> [String] {
        guard let data = try? Data(contentsOf: orderFileURL),
              let ids = try? JSONDecoder().decode([String].self, from: data) else {
            return []
        }
        return ids
    }

    private func saveOrder(_ ids: [String]) {
        do {
            try FileManager.default.createDirectory(at: orderFileURL.deletingLastPathComponent(),
                                                    withIntermediateDirectories: true)
            let data = try JSONEncoder().encode(ids)
            try data.write(to: orderFileURL, options: .atomic)
        } catch {
            // 排序文件写入失败不阻断使用
        }
    }

    func filteredItems(for filter: GalleryFilter) -> [GalleryThemeItem] {
        switch filter {
        case .all: return items
        case .official: return items.filter { verifiedCache[$0.id] == true }   // 只看后台已核对的结果，不在主线程哈希
        case .scene: return items.filter(\.settings.usesScene)
        case .favorites: return items.filter { $0.meta.favorite }
        case .imported: return items.filter { $0.meta.source == .imported || $0.meta.source == .gallery }
        case .custom: return items.filter { $0.meta.source == .custom }
        }
    }

    func count(for filter: GalleryFilter) -> Int {
        filteredItems(for: filter).count
    }

    func invalidateCaches(for id: String) {
        previewCache[id] = nil
        verifiedCache[id] = nil
        digestCache[id] = nil
    }

    /// 旧算法指纹，只用来认出与在线外观相同的本地外观。主线程上只读 meta 和缓存，不现算：
    /// 缺的由后台核对时补算并写回 meta（见 GalleryCardPrep.prepareVerification）
    func contentDigest(of item: GalleryThemeItem) -> String? {
        item.meta.contentDigest ?? digestCache[item.id]
    }

    /// 无窗口自检等不经过后台核对的场合：没有就当场算
    func computeContentDigest(of item: GalleryThemeItem) -> String? {
        if let d = contentDigest(of: item) { return d }
        let d = ThemeVerification.contentDigest(settings: item.settings, in: item.folderURL)
        if let d { digestCache[item.id] = d }
        return d
    }

    func refresh() {
        let previous = Dictionary(items.map { ($0.id, $0.meta.updatedAt) }, uniquingKeysWith: { a, _ in a })
        defer { warmUp(changedSince: previous) }
        let fm = FileManager.default
        guard let dirs = try? fm.contentsOfDirectory(
            at: themesRoot,
            includingPropertiesForKeys: [.isDirectoryKey],
            options: [.skipsHiddenFiles]
        ) else {
            items = []
            previewCache = [:]
            return
        }

        scratch = readScratch()
        let decoder = JSONDecoder()
        decoder.dateDecodingStrategy = .iso8601
        var loaded: [GalleryThemeItem] = []
        var seenIds = Set<String>()

        // 按文件夹名排序后去重：在 Finder 里复制主题文件夹会得到 meta.id 相同的两份，只保留一份，
        // 否则 ForEach 出现重复 id，拖拽排序后排序文件里也会写入重复 id。
        for dir in dirs.sorted(by: { $0.lastPathComponent < $1.lastPathComponent }) {
            guard (try? dir.resourceValues(forKeys: [.isDirectoryKey]).isDirectory) == true else { continue }
            let metaURL = dir.appendingPathComponent(GalleryThemeMeta.fileName)
            let appURL = dir.appendingPathComponent(AppearanceSettings.fileName)
            guard let metaData = try? Data(contentsOf: metaURL),
                  let meta = try? decoder.decode(GalleryThemeMeta.self, from: metaData),
                  let appData = try? Data(contentsOf: appURL),
                  let settings = try? JSONDecoder().decode(AppearanceSettings.self, from: appData) else {
                continue
            }
            guard seenIds.insert(meta.id).inserted else { continue }
            loaded.append(GalleryThemeItem(meta: meta, folderURL: dir, settings: settings.clamped()))
        }

        let savedOrder = loadOrder()
        // 排序文件可能被手工改过或含重复 id，uniqueKeysWithValues 遇到重复键会直接崩溃
        let orderIndex = Dictionary(savedOrder.enumerated().map { ($0.element, $0.offset) },
                                    uniquingKeysWith: { first, _ in first })
        loaded.sort { lhs, rhs in
            switch (orderIndex[lhs.id], orderIndex[rhs.id]) {
            case let (l?, r?): return l < r
            case (_?, nil): return false // 新导入/新保存的置前
            case (nil, _?): return true
            case (nil, nil):
                // 按加入的时间，改内容或改名不会让它跳到前面
                if lhs.meta.createdAt != rhs.meta.createdAt {
                    return lhs.meta.createdAt > rhs.meta.createdAt
                }
                return lhs.meta.name.localizedStandardCompare(rhs.meta.name) == .orderedAscending
            }
        }
        items = loaded
        let validIds = Set(loaded.map(\.id) + [Self.scratchID])
        previewCache = previewCache.filter { validIds.contains($0.key) }
        verifiedCache = verifiedCache.filter { validIds.contains($0.key) }
        if let active = activeThemeId, !validIds.contains(active) {
            activeThemeId = nil
        }
    }

    nonisolated static func writeMeta(_ meta: GalleryThemeMeta, to dir: URL) throws {
        let encoder = JSONEncoder()
        encoder.outputFormatting = [.prettyPrinted, .sortedKeys]
        encoder.dateEncodingStrategy = .iso8601
        let data = try encoder.encode(meta)
        try data.write(to: dir.appendingPathComponent(GalleryThemeMeta.fileName), options: .atomic)
    }

    /// 把当前「方寸绘境」外观保存进“我的主题”。
    func saveCurrent(name: String, author: String = "", from settingsStore: SettingsStore) {
        let trimmed = name.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty, !busy, !settingsStore.skinBusy, !settingsStore.themeBusy else { return }
        saveCard()   // 从自己的主题另存：原来那张先存完
        let look = settingsStore.savedLook, current = look.settings
        let srcDir = settingsStore.userDataDir
        let root = themesRoot
        let cleanAuthor = author.trimmingCharacters(in: .whitespacesAndNewlines)
        let id = UUID().uuidString.lowercased()
        let dest = root.appendingPathComponent(id, isDirectory: true)
        busy = true
        showProgress(String(localized: "正在保存主题…"))

        Task {
            defer { busy = false }
            do {
                try await Task.detached(priority: .userInitiated) {
                    let contents = try ThemeArchive.snapshot(current, from: srcDir)
                    let fm = FileManager.default
                    try fm.createDirectory(at: dest, withIntermediateDirectories: true)
                    do {
                        try contents.install(in: dest, settings: contents.settings)
                        try contents.writePackageRecord(in: dest)
                        let digest = ThemeVerification.contentDigest(settings: contents.settings, in: dest)
                        let now = Date()
                        let meta = GalleryThemeMeta(
                            id: id,
                            name: trimmed,
                            author: cleanAuthor,
                            source: .custom,
                            version: "1.0.0",
                            createdAt: now,
                            updatedAt: now,
                            contentDigest: digest
                        )
                        try Self.writeMeta(meta, to: dest)
                    } catch {
                        try? fm.removeItem(at: dest)
                        throw error
                    }
                }.value
                previewCache[id] = nil
                verifiedCache[id] = nil
                refresh()
                if activeThemeId == Self.scratchID { clearScratch() }
                opened(id, look)
                say(String(localized: "已保存到我的主题：\(trimmed)"), .success)
            } catch {
                say(String(localized: "保存失败：\(error.localizedDescription)"), .error)
            }
        }
    }

    /// 用当前「方寸绘境」外观覆盖更新一个已有画廊主题。
    func overwrite(_ item: GalleryThemeItem, from settingsStore: SettingsStore) {
        guard !busy, !settingsStore.skinBusy, !settingsStore.themeBusy else { return }
        saveCard()
        let look = settingsStore.savedLook, current = look.settings
        let srcDir = settingsStore.userDataDir
        let root = themesRoot
        let dest = item.folderURL
        let temp = root.appendingPathComponent(".tmp-\(UUID().uuidString.lowercased())", isDirectory: true)
        let updatedMeta = GalleryThemeMeta(
            id: item.meta.id,
            name: item.meta.name,
            author: item.meta.author,
            source: item.meta.source,
            version: item.meta.version,
            createdAt: item.meta.createdAt,
            updatedAt: Date(),
            galleryId: item.meta.galleryId,
            favorite: item.meta.favorite,
            contentDigest: nil,
            signature: nil
        )
        busy = true
        showProgress(String(localized: "正在更新主题…"))

        Task {
            defer { busy = false }
            do {
                try await Task.detached(priority: .userInitiated) {
                    let contents = try ThemeArchive.snapshot(current, from: srcDir)
                    let fm = FileManager.default
                    try fm.createDirectory(at: temp, withIntermediateDirectories: true)
                    do {
                        try contents.install(in: temp, settings: contents.settings)
                        let digest = ThemeVerification.contentDigest(settings: contents.settings, in: temp)
                        var finalMeta = updatedMeta
                        finalMeta.contentDigest = digest
                        try Self.writeMeta(finalMeta, to: temp)
                        if fm.fileExists(atPath: dest.path) {
                            _ = try fm.replaceItemAt(dest, withItemAt: temp)
                        } else {
                            try fm.moveItem(at: temp, to: dest)
                        }
                    } catch {
                        try? fm.removeItem(at: temp)
                        throw error
                    }
                }.value
                previewCache[item.id] = nil
                verifiedCache[item.id] = nil
                refresh()
                opened(item.id, look)
                say(String(localized: "主题已更新：\(item.meta.name)"), .success)
            } catch {
                say(String(localized: "更新失败：\(error.localizedDescription)"), .error)
            }
        }
    }

    func chooseAndImport(applyAfter: Bool = true, to settingsStore: SettingsStore) {
        let panel = NSOpenPanel()
        panel.allowedContentTypes = [.zip]
        panel.allowsMultipleSelection = true
        guard panel.runModal() == .OK, !panel.urls.isEmpty else { return }
        importArchives(from: panel.urls, applySingle: applyAfter, to: settingsStore)
    }

    /// 批量导入一个或多个 ZIP 外观包。单个时按需立即应用，多个时全部入库并汇总结果。
    func importArchives(from urls: [URL], applySingle: Bool = true, to settingsStore: SettingsStore) {
        let zips = urls.filter { $0.pathExtension.lowercased() == "zip" }
        guard !zips.isEmpty else {
            say(String(localized: "请选择 Suzu 主题包 ZIP 文件"), .success)
            return
        }
        if zips.count == 1 {
            importArchive(from: zips[0], applyAfter: applySingle, to: settingsStore)
            return
        }
        guard !busy, !settingsStore.skinBusy, !settingsStore.themeBusy else {
            say(String(localized: "正在处理其他主题，请稍后再导入"), .progress)
            return
        }
        let root = themesRoot
        busy = true
        showProgress(String(localized: "正在导入 \(zips.count) 个主题包…"))

        Task {
            defer { busy = false }
            let result = await Task.detached(priority: .userInitiated) { () -> (ok: Int, failed: Int, lastError: String?) in
                var ok = 0
                var failed = 0
                var lastError: String?
                let fm = FileManager.default
                for url in zips {
                    let id = UUID().uuidString.lowercased()
                    let dest = root.appendingPathComponent(id, isDirectory: true)
                    let name = ThemeArchive.suggestedName(for: url)
                    do {
                        let contents = try ThemeArchive.read(url)
                        try fm.createDirectory(at: dest, withIntermediateDirectories: true)
                        do {
                            try contents.install(in: dest, settings: contents.settings)
                            try contents.writePackageRecord(in: dest)
                            let digest = ThemeVerification.contentDigest(settings: contents.settings, in: dest)
                            let now = Date()
                            let meta = GalleryThemeMeta(
                                id: id,
                                name: name,
                                author: contents.author,
                                source: .imported,
                                version: "1.0.0",
                                createdAt: now,
                                updatedAt: now,
                                contentDigest: digest,
                                signature: contents.signature,
                                packageDigest: contents.packageDigest,
                                fileHashes: ThemeVerification.folderHashes(dest)
                            )
                            try Self.writeMeta(meta, to: dest)
                            ok += 1
                        } catch {
                            try? fm.removeItem(at: dest)
                            throw error
                        }
                    } catch {
                        failed += 1
                        lastError = error.localizedDescription
                    }
                }
                return (ok, failed, lastError)
            }.value

            refresh()
            if result.failed == 0 {
                say(String(localized: "已导入 \(result.ok) 个主题"), .success)
            } else if result.ok > 0 {
                say(String(localized: "已导入 \(result.ok) 个主题，\(result.failed) 个失败"), .error)
            } else {
                say(String(localized: "导入失败：\(result.lastError ?? String(localized: "无法读取主题包"))"), .error)
            }
        }
    }

    /// 导入 ZIP 外观包进本地画廊，并按需立即应用到候选框。
    func importArchive(from url: URL, customName: String? = nil, applyAfter: Bool = true, to settingsStore: SettingsStore) {
        guard !busy, !settingsStore.skinBusy, !settingsStore.themeBusy else {
            say(String(localized: "正在处理其他主题，请稍后再导入"), .progress)
            return
        }
        let root = themesRoot
        let id = UUID().uuidString.lowercased()
        let dest = root.appendingPathComponent(id, isDirectory: true)
        let name = (customName?.trimmingCharacters(in: .whitespacesAndNewlines)).flatMap { $0.isEmpty ? nil : $0 }
            ?? ThemeArchive.suggestedName(for: url)
        busy = true
        showProgress(String(localized: "正在导入主题包…"))

        Task {
            defer { busy = false }
            do {
                let imported = try await Task.detached(priority: .userInitiated) {
                    let contents = try ThemeArchive.read(url)
                    let fm = FileManager.default
                    try fm.createDirectory(at: dest, withIntermediateDirectories: true)
                    do {
                        try contents.install(in: dest, settings: contents.settings)
                        try contents.writePackageRecord(in: dest)
                        let digest = ThemeVerification.contentDigest(settings: contents.settings, in: dest)
                        let now = Date()
                        let meta = GalleryThemeMeta(
                            id: id,
                            name: name,
                            author: contents.author,
                            source: .imported,
                            version: "1.0.0",
                            createdAt: now,
                            updatedAt: now,
                            contentDigest: digest,
                            signature: contents.signature,
                            packageDigest: contents.packageDigest,
                            fileHashes: ThemeVerification.folderHashes(dest)
                        )
                        try Self.writeMeta(meta, to: dest)
                        return GalleryThemeItem(meta: meta, folderURL: dest, settings: contents.settings.clamped())
                    } catch {
                        try? fm.removeItem(at: dest)
                        throw error
                    }
                }.value
                previewCache[id] = nil
                verifiedCache[id] = nil
                refresh()
                if applyAfter {
                    apply(imported, to: settingsStore, toastPrefix: String(localized: "已导入并套用"))
                } else {
                    say(String(localized: "已导入到主题包：\(name)"), .success)
                }
            } catch {
                say(String(localized: "导入失败：\(error.localizedDescription)"), .error)
            }
        }
    }

    /// 将画廊中的外观独立拷贝到当前运行目录并立即热生效。
    func apply(_ item: GalleryThemeItem, to settingsStore: SettingsStore, toastPrefix: String? = nil) {
        guard !settingsStore.skinBusy, !settingsStore.themeBusy else { return }
        saveCard()   // 当前是自己的主题：先存完再换，改动不丢
        let item = items.first { $0.id == item.id } ?? item
        let before = settingsStore.savedLook, current = before.settings, beforeID = activeThemeId
        let targetDir = settingsStore.userDataDir
        settingsStore.themeBusy = true
        showProgress(String(localized: "正在套用主题…"))

        Task {
            defer { settingsStore.themeBusy = false }
            do {
                let applied = try await Task.detached(priority: .userInitiated) {
                    // 画廊里的图片导入时已校验过：直接克隆文件（APFS 上不占额外空间），不再整包读进内存逐帧校验
                    try ThemeArchive.apply(item.settings, from: item.folderURL, into: targetDir, keepingOtherStyleOf: current, slot: String(item.id.prefix(6)))
                }.value
                guard settingsStore.appearance == current else {
                    // 复制期间外观已被改动：install 已写了 appearance.json，写回内存里的当前值，避免两边不一致
                    try? settingsStore.appearance.save(to: targetDir)
                    say(String(localized: "样式刚刚改过，请重试"), .error)
                    return
                }
                // 连着换几个主题看看时，仍能回到最后一次自己调过的样子
                if settingsStore.previousAppearance == nil || before != appliedLook {
                    settingsStore.previousAppearance = current
                    settingsStore.previousCanvas = PreviousCanvas(look: before, themeID: beforeID)
                }
                settingsStore.appearance = applied
                settingsStore.reloadSkinPreview()
                AppearanceSettings.notifyChanged(in: targetDir)
                let look = settingsStore.savedLook
                opened(item.id, look)
                appliedLook = look
                let theme = AppliedTheme(appearance: applied)
                settingsStore.appliedTheme = theme
                settingsStore.pruneSkins()
                let prefix = toastPrefix ?? String(localized: "已套用主题")
                settingsStore.appearanceToast = String(localized: "已套用主题：\(item.meta.name)")
                say("\(prefix)：\(item.meta.name)", .success, action: settingsStore.undoThemeAction(theme))
            } catch {
                say(String(localized: "套用失败：\(error.localizedDescription)"), .error)
            }
        }
    }

    func rename(_ item: GalleryThemeItem, to newName: String) {
        let trimmed = newName.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty, trimmed != item.meta.name else { return }
        var meta = item.meta
        meta.name = trimmed
        meta.updatedAt = Date()
        do {
            try Self.writeMeta(meta, to: item.folderURL)
            refresh()
            say(String(localized: "已重命名为：\(trimmed)"), .success)
        } catch {
            say(String(localized: "重命名失败：\(error.localizedDescription)"), .error)
        }
    }

    func export(_ item: GalleryThemeItem) {
        saveCard()
        let item = items.first { $0.id == item.id } ?? item
        let panel = NSSavePanel()
        panel.allowedContentTypes = [.zip]
        panel.nameFieldStringValue = "\(item.meta.name).zip"
        panel.message = String(localized: "导出为 Suzu 主题包（ZIP）。")
        guard panel.runModal() == .OK, let url = panel.url else { return }
        let settings = item.settings
        let dir = item.folderURL
        let author = item.meta.author
        let signature = item.meta.signature
        // 本地文件与导入时一致、且留有外观包原样记录时原样导出，签名仍然有效；否则按当前设置重新打包，不带签名
        let original = item.meta.fileHashes != nil
            && FileManager.default.fileExists(atPath: dir.appendingPathComponent(ThemeArchive.packageRecordDir).path)
            && ThemeVerification.folderHashes(dir) == item.meta.fileHashes
        busy = true
        showProgress(String(localized: "正在导出主题包…"))
        Task {
            defer { busy = false }
            do {
                try await Task.detached(priority: .userInitiated) {
                    if original {
                        try ThemeArchive.exportOriginal(from: dir, to: url, signature: signature)
                    } else {
                        try ThemeArchive.export(settings, from: dir, to: url, author: author)
                    }
                }.value
                say(String(localized: "已导出：\(item.meta.name)"), .success)
            } catch {
                say(String(localized: "导出失败：\(error.localizedDescription)"), .error)
            }
        }
    }

    func toggleFavorite(_ item: GalleryThemeItem) {
        var meta = item.meta
        meta.favorite.toggle()
        do {
            try Self.writeMeta(meta, to: item.folderURL)
            if let idx = items.firstIndex(where: { $0.id == item.id }) {
                items[idx].meta.favorite = meta.favorite
            }
            say(meta.favorite
                ? String(localized: "已收藏：\(item.meta.name)")
                : String(localized: "已取消收藏：\(item.meta.name)"), .success)
        } catch {
            say(String(localized: "操作失败：\(error.localizedDescription)"), .error)
        }
    }

    func moveItem(fromId: String, toId: String) {
        guard fromId != toId,
              let fromIndex = items.firstIndex(where: { $0.id == fromId }),
              let toIndex = items.firstIndex(where: { $0.id == toId }) else { return }
        let allKeys = GalleryOrdering.keys(items)
        let fromKey = allKeys[fromIndex], toKey = allKeys[toIndex]
        let moved = items.remove(at: fromIndex)
        items.insert(moved, at: toIndex)
        // 显示顺序里也挪过去（在线外观可能夹在中间）
        if let a = displaySlots.firstIndex(of: fromKey), let b = displaySlots.firstIndex(of: toKey) {
            let k = displaySlots.remove(at: a)
            displaySlots.insert(k, at: b)
        }
    }

    /// 画廊页“全部”上一次显示的顺序（位置键，见 GalleryOrdering），只在本次打开期间有效
    var displaySlots: [String] = []

    private var hasCustomOrder: Bool { FileManager.default.fileExists(atPath: orderFileURL.path) }

    /// 按界面上的合并顺序调整本地顺序（在线外观下载后占回原位）。手动排过的才写进排序文件
    func adoptOrder(_ keys: [String]) {
        let byKey = Dictionary(zip(GalleryOrdering.keys(items), items).map { ($0.0, $0.1) }, uniquingKeysWith: { a, _ in a })
        let reordered = keys.compactMap { byKey[$0] }
        guard reordered.count == items.count, reordered.map(\.id) != items.map(\.id) else { return }
        items = reordered
        if hasCustomOrder { saveOrder(reordered.map(\.id)) }
    }

    /// 拖拽排序松手时写一次排序文件（拖动途中只改内存）
    func persistOrder() {
        saveOrder(items.map(\.id))
    }

    func delete(_ item: GalleryThemeItem) {
        do {
            try FileManager.default.removeItem(at: item.folderURL)
            previewCache[item.id] = nil
            verifiedCache[item.id] = nil
            items.removeAll { $0.id == item.id }
            if hasCustomOrder { saveOrder(items.map(\.id)) }
            refresh()
            removed(item.id)
            say(String(localized: "已删除：\(item.meta.name)"), .success)
        } catch {
            say(String(localized: "删除失败：\(error.localizedDescription)"), .error)
        }
    }

    func revealInFinder(_ item: GalleryThemeItem) {
        NSWorkspace.shared.activateFileViewerSelecting([item.folderURL])
    }
}
