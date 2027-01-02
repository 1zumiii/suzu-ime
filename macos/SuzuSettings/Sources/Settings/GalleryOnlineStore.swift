import AppKit
import CryptoKit
import Foundation
import ImageIO

// MARK: - 在线画廊：索引、下载与校验
//
// 画廊源是一个静态站点（官方源即 suzu-gallery 仓库本身）：catalog.json 加上它用相对路径引用的外观包与预览图。
// 外观包下载后核对体积与 sha256，再走与本地导入相同的 ThemeArchive 解包流程。
// 签名选填：带签名的是官方外观，只用 App 内置公钥验签，并要求导入后重算的内容指纹与索引一致，
// 对不上就拒绝安装；没签名的照常安装，不显示官方标识。

struct GalleryCatalog: Decodable, Sendable {
    let schemaVersion: Int
    let themes: [Theme]

    struct Package: Decodable, Sendable {
        let path: String
        let size: Int
        let sha256: String
    }

    struct Previews: Decodable, Sendable {
        let background: String?
        let widget: String?
        let frameTop: String?
        /// 场景外观的效果图：场景随外观包下载，下载前画不出来
        var scene: String?
    }

    struct Theme: Decodable, Identifiable, Sendable {
        let id: String
        let name: String
        let author: String
        let version: String
        let minAppVersion: String
        /// 首次上架的日期（2026-12-25），旧索引没有时为空
        let publishedAt: String
        let tags: [String]
        let description: String
        let package: Package
        /// 外观包指纹（见 ThemeVerification），官方签名针对它
        let packageDigest: String?
        /// 旧算法指纹，只用来认出本机升级前手动导入的同一外观
        let contentDigest: String?
        let signature: String?
        let previews: Previews
        /// 有动图或背景滚动（由画廊脚本按包内图片判断）
        let animated: Bool
        /// 场景用到了光线追踪。旧索引没有这一项
        let traced: Bool
        /// 包内外观设置（不含图片），用来不下载就画出卡片预览；解不开时用默认外观
        let appearance: AppearanceSettings?

        enum CodingKeys: String, CodingKey {
            case id, name, author, version, minAppVersion, tags, description, package, packageDigest, contentDigest, signature
            case previews, appearance, animated, traced, publishedAt
        }

        init(from decoder: Decoder) throws {
            let c = try decoder.container(keyedBy: CodingKeys.self)
            id = try c.decode(String.self, forKey: .id)
            name = try c.decode(String.self, forKey: .name)
            author = String(try c.decode(String.self, forKey: .author).prefix(40))
            version = try c.decode(String.self, forKey: .version)
            minAppVersion = try c.decodeIfPresent(String.self, forKey: .minAppVersion) ?? "0.0.0"
            publishedAt = try c.decodeIfPresent(String.self, forKey: .publishedAt) ?? ""
            tags = try c.decodeIfPresent([String].self, forKey: .tags) ?? []
            description = try c.decodeIfPresent(String.self, forKey: .description) ?? ""
            package = try c.decode(Package.self, forKey: .package)
            packageDigest = try c.decodeIfPresent(String.self, forKey: .packageDigest)
            contentDigest = try c.decodeIfPresent(String.self, forKey: .contentDigest)
            signature = try c.decodeIfPresent(String.self, forKey: .signature)
            previews = try c.decodeIfPresent(Previews.self, forKey: .previews) ?? Previews(background: nil, widget: nil, frameTop: nil)
            appearance = (try? c.decodeIfPresent(AppearanceSettings.self, forKey: .appearance))?.clamped()
            animated = try c.decodeIfPresent(Bool.self, forKey: .animated) ?? false
            traced = try c.decodeIfPresent(Bool.self, forKey: .traced) ?? false
        }

        /// 上架那天的零点（UTC），没写或写错时是最早的时间
        var publishedDate: Date {
            (try? Date(String(publishedAt.prefix(10)), strategy: .iso8601.year().month().day())) ?? .distantPast
        }

        /// 场景主题，见 AppearanceSettings.usesScene
        var usesScene: Bool { previews.scene != nil || appearance?.usesScene == true }

        /// 索引声称的官方签名能用内置公钥验过（安装后还要再核对实际内容指纹）
        var claimsOfficial: Bool {
            guard let signature, let packageDigest else { return false }
            return ThemeVerification.verifySignature(signature, digestHex: packageDigest)
        }
    }
}

enum OnlineGalleryError: LocalizedError {
    case badStatus(Int)
    case unsupportedCatalog
    case tooLarge
    case sizeMismatch
    case hashMismatch
    case signatureMismatch

    var errorDescription: String? {
        switch self {
        case .badStatus(let code): return String(localized: "画廊服务器返回 \(code)")
        case .unsupportedCatalog: return String(localized: "画廊索引版本不受支持，请更新 Suzu")
        case .tooLarge: return String(localized: "主题包过大")
        case .sizeMismatch, .hashMismatch: return String(localized: "下载的主题包不完整或已被改动")
        case .signatureMismatch: return String(localized: "主题包内容与官方签名不符，已拒绝安装")
        }
    }
}

/// 本地画廊里与某个在线外观的对应关系
enum OnlineThemeStatus: Equatable {
    case notInstalled
    case installed(localId: String)
    case updateAvailable(localId: String, from: String)
    case needsAppUpdate(String)
}

@MainActor
final class OnlineGallery: ObservableObject {
    enum Phase: Equatable {
        case idle, loading, loaded, failed(String)
    }

    /// 官方源：仓库公开后即可匿名读取。开发时用
    /// `defaults write izumiii.suzu.settings galleryCatalogURL http://127.0.0.1:8765/catalog.json` 指向本地服务
    static let defaultCatalogURL = URL(string: "https://raw.githubusercontent.com/1zumiii/suzu-gallery/main/catalog.json")!
    static let catalogURLKey = "galleryCatalogURL"
    static let mirrorCatalogURL = ReleaseMirror.base.appendingPathComponent("gallery/catalog.json")
    /// 自制外观“去画廊分享”打开的投稿说明
    static let shareURL = URL(string: "https://github.com/1zumiii/suzu-gallery/blob/main/CONTRIBUTING.md")!
    static let modeKey = "galleryOnlineMode"

    @Published private(set) var phase: Phase = .idle
    @Published private(set) var themes: [GalleryCatalog.Theme] = []
    @Published private(set) var refreshing = false
    /// 刷新失败时短暂显示，列表保持原样
    @Published private(set) var refreshError: String?
    @Published private(set) var downloading: Set<String> = []
    @Published private var media: [String: GalleryPreviewMedia] = [:]
    @Published private(set) var catalogURL: URL
    /// 外观包和预览图按这份索引的地址解析相对路径：官方源读不到时改读镜像，文件也从镜像取
    private var contentBase: URL
    private let session: URLSession
    private var mediaTasks: Set<String> = []

    init(catalogURL: URL? = nil) {
        let override = UserDefaults.standard.string(forKey: Self.catalogURLKey).flatMap(URL.init(string:))
        let source = catalogURL ?? override ?? Self.defaultCatalogURL
        self.catalogURL = source
        contentBase = source
        let config = URLSessionConfiguration.ephemeral
        config.requestCachePolicy = .reloadIgnoringLocalCacheData
        config.timeoutIntervalForRequest = 30
        session = URLSession(configuration: config)
    }

    /// 非官方源时在页面上注明来源
    var isCustomSource: Bool { catalogURL != Self.defaultCatalogURL }

    /// 换下载源：nil 恢复官方源。换源后清掉已读的索引与预览，并立即重新读取
    func setSource(_ url: URL?) {
        if let url, url != Self.defaultCatalogURL {
            UserDefaults.standard.set(url.absoluteString, forKey: Self.catalogURLKey)
        } else {
            UserDefaults.standard.removeObject(forKey: Self.catalogURLKey)
        }
        let next = url ?? Self.defaultCatalogURL
        guard next != catalogURL else { return }
        catalogURL = next
        contentBase = next
        themes = []
        media = [:]
        mediaTasks = []
        Task { await load() }
    }

    func load() async {
        phase = .loading
        do {
            try await readCatalog()
        } catch {
            phase = .failed(error.localizedDescription)
        }
    }

    /// 重新读索引。读的时候和读失败时，已有的列表都留着
    func refresh() async {
        guard !refreshing, phase != .loading else { return }
        guard phase == .loaded else { return await load() }
        refreshing = true
        refreshError = nil
        do {
            try await readCatalog()
            refreshing = false
        } catch {
            refreshing = false
            refreshError = String(localized: "刷新失败，请稍后再试")
            try? await Task.sleep(for: .seconds(3))
            refreshError = nil
        }
    }

    private func readCatalog() async throws {
        // 延迟竞速：先读官方源（GitHub），1 秒还没结果再加读 Cloudflare、EdgeOne，失败就立刻读下一个，先拿到有效索引的就用。
        // 返回拦截页、错误页的同样算失败。
        // 外观包照样核对哈希和官方签名
        let source = catalogURL
        let sources = isCustomSource
            ? [source]
            : NetworkRoutes.shared.orderedResourceURLs(github: source, mirror: Self.mirrorCatalogURL)
        let (catalog, base) = try await firstCatalog(sources)
        guard source == catalogURL else { return }     // 读的时候换了下载源，由新的那次读取接手
        // 换了版本的，预览图重新取
        let known = Dictionary(themes.map { ($0.id, $0.version) }, uniquingKeysWith: { a, _ in a })
        for t in catalog.themes where known[t.id] != nil && known[t.id] != t.version {
            media[t.id] = nil
            mediaTasks.remove(t.id)
        }
        contentBase = base
        themes = catalog.themes
        phase = .loaded
    }

    func isDownloading(_ theme: GalleryCatalog.Theme) -> Bool { downloading.contains(theme.id) }
    func hasMedia(_ theme: GalleryCatalog.Theme) -> Bool { media[theme.id] != nil }

    func media(for theme: GalleryCatalog.Theme) -> GalleryPreviewMedia {
        if let m = media[theme.id] { return m }
        if !mediaTasks.contains(theme.id) {
            mediaTasks.insert(theme.id)
            Task { await loadMedia(theme) }
        }
        return GalleryPreviewMedia()
    }

    private func loadMedia(_ theme: GalleryCatalog.Theme) async {
        var m = GalleryPreviewMedia()
        m.animated = theme.animated
        func image(_ path: String?) async -> CGImage? {
            guard let path, let url = URL(string: path, relativeTo: contentBase),
                  let data = try? await fetch(url, limit: 8 * 1024 * 1024),
                  let src = CGImageSourceCreateWithData(data as CFData, nil) else { return nil }
            return CGImageSourceCreateImageAtIndex(src, 0, nil)
        }
        m.background = await image(theme.previews.background)
        m.widget = await image(theme.previews.widget)
        if let top = await image(theme.previews.frameTop) { m.frame = [.top: top] }
        m.scene = await image(theme.previews.scene)
        media[theme.id] = m
    }

    func status(of theme: GalleryCatalog.Theme, in library: ThemeLibraryStore) -> OnlineThemeStatus {
        if let need = SemanticVersion.parse(theme.minAppVersion), need > AppUpdater.currentVersion {
            return .needsAppUpdate(need.description)
        }
        guard let local = library.localItem(for: theme) else { return .notInstalled }
        if let have = SemanticVersion.parse(local.meta.version), let latest = SemanticVersion.parse(theme.version),
           have < latest {
            return .updateAvailable(localId: local.id, from: local.meta.version)
        }
        return .installed(localId: local.id)
    }

    /// 延迟竞速读索引：先读第一个地址（官方源），1 秒还没结果再加读下一个，失败就立刻读下一个；
    /// 返回最先读到的有效的一份，都失败时抛出官方源的错误
    private func firstCatalog(_ urls: [URL]) async throws -> (GalleryCatalog, URL) {
        let (data, url) = try await ReleaseMirror.hedged(urls.map { url in
            { @Sendable [self] in
                let data = try await fetch(url)
                _ = try Self.decodeCatalog(data)
                return (data, url)
            }
        })
        return (try Self.decodeCatalog(data), url)
    }

    nonisolated static func decodeCatalog(_ data: Data) throws -> GalleryCatalog {
        let catalog = try JSONDecoder().decode(GalleryCatalog.self, from: data)
        guard catalog.schemaVersion == 1 else { throw OnlineGalleryError.unsupportedCatalog }
        return catalog
    }

    nonisolated private func fetch(_ url: URL, limit: Int = ThemeArchive.limit) async throws -> Data {
        let (data, response) = try await session.data(from: url.absoluteURL)
        if let http = response as? HTTPURLResponse, http.statusCode != 200 {
            throw OnlineGalleryError.badStatus(http.statusCode)
        }
        guard data.count <= limit else { throw OnlineGalleryError.tooLarge }
        return data
    }

    /// 下载并核对外观包，返回本地临时文件
    func download(_ theme: GalleryCatalog.Theme, into dir: URL) async throws -> URL {
        downloading.insert(theme.id)
        defer { downloading.remove(theme.id) }
        guard theme.package.size <= ThemeArchive.limit else { throw OnlineGalleryError.tooLarge }
        var bases = [contentBase]
        if !isCustomSource {
            bases += NetworkRoutes.shared.orderedResourceURLs(github: catalogURL, mirror: Self.mirrorCatalogURL)
                .filter { $0 != contentBase }
        }
        var data = Data()
        for (i, base) in bases.enumerated() {
            guard let url = URL(string: theme.package.path, relativeTo: base) else { throw OnlineGalleryError.badStatus(0) }
            do {
                data = try await fetch(url)
                break
            } catch {
                guard i + 1 < bases.count, !ReleaseMirror.isCancellation(error) else { throw error }
            }
        }
        guard data.count == theme.package.size else { throw OnlineGalleryError.sizeMismatch }
        let hex = SHA256.hash(data: data).map { String(format: "%02x", $0) }.joined()
        guard hex == theme.package.sha256.lowercased() else { throw OnlineGalleryError.hashMismatch }
        try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        let file = dir.appendingPathComponent(".download-\(UUID().uuidString.lowercased()).zip")
        try data.write(to: file, options: .atomic)
        return file
    }
}

extension ThemeLibraryStore {
    /// 本地画廊里对应这个在线外观的一项：先按 galleryId 找；找不到时按内容指纹认出以前手动导入的同一外观，
    /// 下载时原地转成画廊来源，不另存一份
    /// compute：下载、更新时要确保认出旧外观，缺旧指纹就当场算；界面上只用已有的
    func localItem(for theme: GalleryCatalog.Theme, compute: Bool = false) -> GalleryThemeItem? {
        if let hit = items.first(where: { $0.meta.galleryId == theme.id }) { return hit }
        if let pd = theme.packageDigest,
           let hit = items.first(where: { $0.meta.galleryId == nil && $0.meta.packageDigest == pd }) { return hit }
        guard let digest = theme.contentDigest else { return nil }
        return items.first(where: { $0.meta.galleryId == nil && $0.meta.packageDigest == nil
            && (compute ? computeContentDigest(of: $0) : contentDigest(of: $0)) == digest })
    }

    /// 下载在线外观并收入本地画廊。已装过同一外观时原地更新，保留本地 id、收藏和创建时间。
    @discardableResult
    func installOnline(_ theme: GalleryCatalog.Theme, from online: OnlineGallery) async -> GalleryThemeItem? {
        guard !busy else { return nil }
        let root = themesRoot
        let existing = localItem(for: theme, compute: true)
        busy = true
        say(existing == nil ? String(localized: "正在下载：\(theme.name)") : String(localized: "正在更新：\(theme.name)"), .progress)
        defer { busy = false }
        do {
            let zip = try await online.download(theme, into: root)
            defer { try? FileManager.default.removeItem(at: zip) }
            let item = try await Task.detached(priority: .userInitiated) {
                try Self.installGalleryPackage(zip, theme: theme, root: root, existing: existing)
            }.value
            invalidateCaches(for: item.id)
            refresh()
            say(existing == nil ? String(localized: "已下载到方寸画廊：\(theme.name)")
                : String(localized: "已更新：\(theme.name) \(theme.version)"), .success)
            return item
        } catch {
            say(String(localized: "下载失败：\(error.localizedDescription)"), .error)
            return nil
        }
    }

    nonisolated static func installGalleryPackage(_ zip: URL, theme: GalleryCatalog.Theme, root: URL,
                                                  existing: GalleryThemeItem?) throws -> GalleryThemeItem {
        let fm = FileManager.default
        let contents = try ThemeArchive.read(zip)
        let temp = root.appendingPathComponent(".tmp-\(UUID().uuidString.lowercased())", isDirectory: true)
        try fm.createDirectory(at: temp, withIntermediateDirectories: true)
        do {
            try contents.install(in: temp, settings: contents.settings)
            try contents.writePackageRecord(in: temp)
            let digest = ThemeVerification.contentDigest(settings: contents.settings, in: temp)
            var signature: String?
            if let sig = theme.signature ?? contents.signature {
                // 官方外观：签名必须对得上包的实际内容，否则视为被改动过，不安装
                guard let pd = contents.packageDigest, theme.packageDigest == nil || theme.packageDigest == pd,
                      ThemeVerification.verifySignature(sig, digestHex: pd) else {
                    throw OnlineGalleryError.signatureMismatch
                }
                signature = sig
            }
            let now = Date()
            let id = existing?.id ?? UUID().uuidString.lowercased()
            let meta = GalleryThemeMeta(
                id: id,
                name: existing?.meta.name ?? theme.name,
                author: theme.author,
                source: .gallery,
                version: theme.version,
                createdAt: existing?.meta.createdAt ?? now,
                updatedAt: now,
                galleryId: theme.id,
                favorite: existing?.meta.favorite ?? false,
                contentDigest: digest,
                signature: signature,
                packageDigest: contents.packageDigest,
                fileHashes: ThemeVerification.folderHashes(temp)
            )
            try writeMeta(meta, to: temp)
            let dest = existing?.folderURL ?? root.appendingPathComponent(id, isDirectory: true)
            if fm.fileExists(atPath: dest.path) {
                _ = try fm.replaceItemAt(dest, withItemAt: temp)
            } else {
                try fm.moveItem(at: temp, to: dest)
            }
            return GalleryThemeItem(meta: meta, folderURL: dest, settings: contents.settings.clamped())
        } catch {
            try? fm.removeItem(at: temp)
            throw error
        }
    }
}

/// 外观里是否有动态元素：背景滚动，或背景、挂件、边框任一图片是多帧动图
enum ThemeMotion {
    static func isAnimated(_ s: AppearanceSettings, in dir: URL) -> Bool {
        guard s.decorationsEnabled else { return false }
        if s.backgroundScroll && !s.backgroundImage.isEmpty { return true }
        let names = [s.backgroundImage, s.widgetImage, s.frameImage] + Array(s.framePieces.values)
        return names.contains { name in
            guard !name.isEmpty, let url = SkinImages.url(name, in: dir),
                  let src = CGImageSourceCreateWithURL(url as CFURL, nil) else { return false }
            return CGImageSourceGetCount(src) > 1
        }
    }
}
