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
    case favorites
    case imported
    case custom

    var id: String { rawValue }

    var title: String {
        switch self {
        case .all: return String(localized: "全部")
        case .official: return String(localized: "官方")
        case .favorites: return String(localized: "收藏")
        case .imported: return String(localized: "已导入")
        case .custom: return String(localized: "自制")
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

/// 渲染迷你预览所需的图片缓存，按主题 id 存储。
struct GalleryPreviewMedia {
    var background: CGImage?
    var widget: CGImage?
    var frameTop: CGImage?
    /// 有动图或背景滚动：卡片右上角标“动态”
    var animated = false
}

@MainActor
final class ThemeLibraryStore: ObservableObject {
    @Published private(set) var items: [GalleryThemeItem] = []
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
    private var previewCache: [String: GalleryPreviewMedia] = [:]
    private var verifiedCache: [String: Bool] = [:]
    private var digestCache: [String: String] = [:]
    /// 最近一次从画廊应用的外观；当前外观与它不同时，“当前使用”标记随之消失
    var appliedAppearance: AppearanceSettings?

    /// 外观在别处被改动（方寸绘境里调整、菜单导入、恢复上一次）时清掉“当前使用”
    func appearanceChanged(to appearance: AppearanceSettings) {
        guard activeThemeId != nil else { return }
        if let applied = appliedAppearance {
            if applied != appearance { activeThemeId = nil }
        } else {
            appliedAppearance = appearance   // 刚启动：以当前外观为准
        }
    }
    let userDataDir: URL

    var themesRoot: URL {
        userDataDir.appendingPathComponent("gallery", isDirectory: true)
            .appendingPathComponent("themes", isDirectory: true)
    }

    private static let activeIdKey = "galleryActiveThemeId"

    init(userDataDir: URL) {
        self.userDataDir = userDataDir
        self.activeThemeId = UserDefaults.standard.string(forKey: Self.activeIdKey)
        refresh()
        // 官方预设摘要要解压、落盘、哈希全部内置外观包，只在打开画廊页时才算（见 GalleryView.onAppear）
    }

    private func showProgress(_ text: String) {
        toastIsProgress = true
        toast = text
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

    /// 官方外观：本地文件与导入时一致，且（签名能用内置公钥验过外观包指纹，或是签名规范定下前就在本机的官方外观）。
    /// 结果按 id 缓存；文件被改过就不再算官方
    func isVerifiedOfficial(_ item: GalleryThemeItem) -> Bool {
        if let cached = verifiedCache[item.id] { return cached }
        var ok = false
        if let hashes = item.meta.fileHashes {
            let intact = ThemeVerification.folderHashes(item.folderURL) == hashes
            let signed = item.meta.signature.flatMap { sig in
                item.meta.packageDigest.map { ThemeVerification.verifySignature(sig, digestHex: $0) }
            } ?? false
            ok = intact && (signed || item.meta.legacyOfficial)
        } else if let digest = contentDigest(of: item), ThemeVerification.legacyOfficialDigests.contains(digest) {
            // 升级前收入的官方外观：认出后改记文件哈希，以后不再依赖旧指纹算法
            ok = true
            var meta = item.meta
            meta.legacyOfficial = true
            meta.fileHashes = ThemeVerification.folderHashes(item.folderURL)
            if (try? Self.writeMeta(meta, to: item.folderURL)) != nil,
               let idx = items.firstIndex(where: { $0.id == item.id }) {
                items[idx].meta = meta
            }
        }
        verifiedCache[item.id] = ok
        return ok
    }

    /// 未验证的作者不能显示成官方作者名，免得只差一个图标就被当成官方
    func displayAuthor(for item: GalleryThemeItem) -> String {
        if isVerifiedOfficial(item) { return ThemeVerification.officialAuthorName }
        let author = ThemeVerification.sanitizedAuthor(item.meta.author)
        return author.caseInsensitiveCompare(ThemeVerification.officialAuthorName) == .orderedSame ? "" : author
    }

    private var orderFileURL: URL {
        userDataDir.appendingPathComponent("gallery", isDirectory: true)
            .appendingPathComponent("order.json")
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
        case .official: return items.filter { isVerifiedOfficial($0) }
        case .favorites: return items.filter { $0.meta.favorite }
        case .imported: return items.filter { $0.meta.source == .imported || $0.meta.source == .gallery }
        case .custom: return items.filter { $0.meta.source == .custom }
        }
    }

    func count(for filter: GalleryFilter) -> Int {
        filteredItems(for: filter).count
    }

    /// 卡片只有约 400×112 pt，按最长边 2048 像素取缩略图即可；原先整图解码，外观包里的大图（最多 6400 万像素）
    /// 会在主线程解出数百 MB 并常驻 previewCache。小于上限的图按原尺寸返回，像素画不受影响。
    nonisolated private static func previewImage(_ url: URL, maxPixel: Int = 2048) -> CGImage? {
        guard let src = CGImageSourceCreateWithURL(url as CFURL, [kCGImageSourceShouldCache: false] as CFDictionary),
              CGImageSourceGetCount(src) > 0 else { return nil }
        let options: [CFString: Any] = [
            kCGImageSourceCreateThumbnailFromImageAlways: true,
            kCGImageSourceCreateThumbnailWithTransform: true,
            kCGImageSourceShouldCacheImmediately: true,
            kCGImageSourceThumbnailMaxPixelSize: maxPixel,
        ]
        return CGImageSourceCreateThumbnailAtIndex(src, 0, options as CFDictionary)
    }

    func preview(for item: GalleryThemeItem) -> GalleryPreviewMedia {
        if let cached = previewCache[item.id] { return cached }
        var media = GalleryPreviewMedia()
        if item.settings.decorationsEnabled {
            if !item.settings.backgroundImage.isEmpty,
               let url = SkinImages.url(item.settings.backgroundImage, in: item.folderURL) {
                media.background = Self.previewImage(url)
            }
            if !item.settings.widgetImage.isEmpty,
               let url = SkinImages.url(item.settings.widgetImage, in: item.folderURL) {
                media.widget = Self.previewImage(url, maxPixel: 512)
            }
            if let topName = item.settings.framePieces[FramePiece.top.rawValue],
               !topName.isEmpty,
               let url = SkinImages.url(topName, in: item.folderURL) {
                media.frameTop = Self.previewImage(url)
            }
        }
        media.animated = ThemeMotion.isAnimated(item.settings, in: item.folderURL)
        previewCache[item.id] = media
        return media
    }

    func invalidateCaches(for id: String) {
        previewCache[id] = nil
        verifiedCache[id] = nil
        digestCache[id] = nil
    }

    /// 内容指纹：旧版导入的外观 meta 里没记，现场算一次并缓存
    func contentDigest(of item: GalleryThemeItem) -> String? {
        if let d = item.meta.contentDigest { return d }
        if let d = digestCache[item.id] { return d }
        let d = ThemeVerification.contentDigest(settings: item.settings, in: item.folderURL)
        digestCache[item.id] = d
        return d
    }

    func refresh() {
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

        let decoder = JSONDecoder()
        decoder.dateDecodingStrategy = .iso8601
        var loaded: [GalleryThemeItem] = []
        var seenIds = Set<String>()

        // 按文件夹名排序后去重：在 Finder 里复制主题文件夹会得到 meta.id 相同的两份，只保留一份，
        // 否则 ForEach 出现重复 id，拖拽排序后 order.json 也会写入重复 id。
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
        // order.json 可能被手工改过或含重复 id，uniqueKeysWithValues 遇到重复键会直接崩溃
        let orderIndex = Dictionary(savedOrder.enumerated().map { ($0.element, $0.offset) },
                                    uniquingKeysWith: { first, _ in first })
        loaded.sort { lhs, rhs in
            switch (orderIndex[lhs.id], orderIndex[rhs.id]) {
            case let (l?, r?): return l < r
            case (_?, nil): return false // 新导入/新保存的置前
            case (nil, _?): return true
            case (nil, nil):
                if lhs.meta.updatedAt != rhs.meta.updatedAt {
                    return lhs.meta.updatedAt > rhs.meta.updatedAt
                }
                return lhs.meta.name.localizedStandardCompare(rhs.meta.name) == .orderedAscending
            }
        }
        items = loaded
        // 还没有排序文件时按当前顺序写一份，之后重命名、更新不会让外观跑到最前
        if !loaded.isEmpty, !FileManager.default.fileExists(atPath: orderFileURL.path) {
            saveOrder(loaded.map(\.id))
        }
        let validIds = Set(loaded.map(\.id))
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

    /// 把当前「方寸绘境」外观保存为画廊中的独立自制主题。
    func saveCurrent(name: String, author: String = "", from settingsStore: SettingsStore, onDone: (@MainActor (Bool) -> Void)? = nil) {
        let trimmed = name.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty, !busy, !settingsStore.skinBusy, !settingsStore.themeBusy else { return }
        let current = settingsStore.appearance
        let srcDir = settingsStore.userDataDir
        let root = themesRoot
        let cleanAuthor = author.trimmingCharacters(in: .whitespacesAndNewlines)
        let id = UUID().uuidString.lowercased()
        let dest = root.appendingPathComponent(id, isDirectory: true)
        busy = true
        showProgress(String(localized: "正在保存外观…"))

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
                activeThemeId = id
                previewCache[id] = nil
                verifiedCache[id] = nil
                refresh()
                toast = String(localized: "已保存到方寸画廊：\(trimmed)")
                onDone?(true)
            } catch {
                toast = String(localized: "保存失败：\(error.localizedDescription)")
                onDone?(false)
            }
        }
    }

    /// 用当前「方寸绘境」外观覆盖更新一个已有画廊主题。
    func overwrite(_ item: GalleryThemeItem, from settingsStore: SettingsStore) {
        guard !busy, !settingsStore.skinBusy, !settingsStore.themeBusy else { return }
        let current = settingsStore.appearance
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
        showProgress(String(localized: "正在更新外观…"))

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
                activeThemeId = item.id
                previewCache[item.id] = nil
                verifiedCache[item.id] = nil
                refresh()
                toast = String(localized: "已用当前外观更新：\(item.meta.name)")
            } catch {
                toast = String(localized: "更新失败：\(error.localizedDescription)")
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
            toast = String(localized: "请选择 Suzu 外观 ZIP 文件")
            return
        }
        if zips.count == 1 {
            importArchive(from: zips[0], applyAfter: applySingle, to: settingsStore)
            return
        }
        guard !busy, !settingsStore.skinBusy, !settingsStore.themeBusy else {
            toast = String(localized: "正在处理其他外观，请稍后再导入")
            return
        }
        let root = themesRoot
        busy = true
        showProgress(String(localized: "正在导入 \(zips.count) 个外观包…"))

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
                toast = String(localized: "已批量导入 \(result.ok) 个外观")
            } else if result.ok > 0 {
                toast = String(localized: "已导入 \(result.ok) 个外观，\(result.failed) 个失败")
            } else {
                toast = String(localized: "导入失败：\(result.lastError ?? String(localized: "无法读取外观包"))")
            }
        }
    }

    /// 导入 ZIP 外观包进本地画廊，并按需立即应用到候选框。
    func importArchive(from url: URL, customName: String? = nil, applyAfter: Bool = true, to settingsStore: SettingsStore) {
        guard !busy, !settingsStore.skinBusy, !settingsStore.themeBusy else {
            toast = String(localized: "正在处理其他外观，请稍后再导入")
            return
        }
        let root = themesRoot
        let id = UUID().uuidString.lowercased()
        let dest = root.appendingPathComponent(id, isDirectory: true)
        let name = (customName?.trimmingCharacters(in: .whitespacesAndNewlines)).flatMap { $0.isEmpty ? nil : $0 }
            ?? ThemeArchive.suggestedName(for: url)
        busy = true
        showProgress(String(localized: "正在导入外观包…"))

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
                    apply(imported, to: settingsStore, toastPrefix: String(localized: "已导入并应用"))
                } else {
                    toast = String(localized: "已导入到方寸画廊：\(name)")
                }
            } catch {
                toast = String(localized: "导入失败：\(error.localizedDescription)")
            }
        }
    }

    /// 将画廊中的外观独立拷贝到当前运行目录并立即热生效。
    func apply(_ item: GalleryThemeItem, to settingsStore: SettingsStore, toastPrefix: String? = nil) {
        guard !settingsStore.skinBusy, !settingsStore.themeBusy else { return }
        let current = settingsStore.appearance
        let targetDir = settingsStore.userDataDir
        settingsStore.themeBusy = true
        showProgress(String(localized: "正在应用外观…"))

        Task {
            defer { settingsStore.themeBusy = false }
            do {
                let applied = try await Task.detached(priority: .userInitiated) {
                    // 画廊里的图片导入时已校验过：直接克隆文件（APFS 上不占额外空间），不再整包读进内存逐帧校验
                    let next = try ThemeArchive.cloneImages(item.settings, from: item.folderURL, into: targetDir)
                        .adoptingOtherStyle(from: current)
                    try next.save(to: targetDir)
                    return next
                }.value
                guard settingsStore.appearance == current else {
                    // 复制期间外观已被改动：install 已写了 appearance.json，写回内存里的当前值，避免两边不一致
                    try? settingsStore.appearance.save(to: targetDir)
                    toast = String(localized: "当前外观已更改，请重新应用")
                    return
                }
                settingsStore.previousAppearance = current
                settingsStore.appearance = applied
                settingsStore.reloadSkinPreview()
                AppearanceSettings.notifyChanged()
                activeThemeId = item.id
                appliedAppearance = applied
                settingsStore.pruneSkins()
                let prefix = toastPrefix ?? String(localized: "已应用外观")
                toast = "\(prefix)：\(item.meta.name)"
                settingsStore.appearanceToast = String(localized: "已应用外观：\(item.meta.name)")
            } catch {
                toast = String(localized: "应用失败：\(error.localizedDescription)")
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
            toast = String(localized: "已重命名为：\(trimmed)")
        } catch {
            toast = String(localized: "重命名失败：\(error.localizedDescription)")
        }
    }

    func export(_ item: GalleryThemeItem) {
        let panel = NSSavePanel()
        panel.allowedContentTypes = [.zip]
        panel.nameFieldStringValue = "\(item.meta.name).zip"
        panel.message = String(localized: "导出为标准 Suzu 外观 ZIP 包。")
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
        showProgress(String(localized: "正在导出外观…"))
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
                toast = String(localized: "已导出：\(item.meta.name)")
            } catch {
                toast = String(localized: "导出失败：\(error.localizedDescription)")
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
            toast = meta.favorite
                ? String(localized: "已收藏：\(item.meta.name)")
                : String(localized: "已取消收藏：\(item.meta.name)")
        } catch {
            toast = String(localized: "操作失败：\(error.localizedDescription)")
        }
    }

    func moveItem(fromId: String, toId: String) {
        guard fromId != toId,
              let fromIndex = items.firstIndex(where: { $0.id == fromId }),
              let toIndex = items.firstIndex(where: { $0.id == toId }) else { return }
        let moved = items.remove(at: fromIndex)
        items.insert(moved, at: toIndex)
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
            if activeThemeId == item.id { activeThemeId = nil }
            items.removeAll { $0.id == item.id }
            saveOrder(items.map(\.id))
            refresh()
            toast = String(localized: "已从方寸画廊移除：\(item.meta.name)")
        } catch {
            toast = String(localized: "删除失败：\(error.localizedDescription)")
        }
    }

    func revealInFinder(_ item: GalleryThemeItem) {
        NSWorkspace.shared.activateFileViewerSelecting([item.folderURL])
    }
}
