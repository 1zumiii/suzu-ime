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
    }

    struct Theme: Decodable, Identifiable, Sendable {
        let id: String
        let name: String
        let author: String
        let version: String
        let minAppVersion: String
        let tags: [String]
        let description: String
        let package: Package
        let contentDigest: String?
        let signature: String?
        let previews: Previews
        /// 有动图或背景滚动（由画廊脚本按包内图片判断）
        let animated: Bool
        /// 包内外观设置（不含图片），用来不下载就画出卡片预览；解不开时用默认外观
        let appearance: AppearanceSettings?

        enum CodingKeys: String, CodingKey {
            case id, name, author, version, minAppVersion, tags, description, package, contentDigest, signature
            case previews, appearance, animated
        }

        init(from decoder: Decoder) throws {
            let c = try decoder.container(keyedBy: CodingKeys.self)
            id = try c.decode(String.self, forKey: .id)
            name = try c.decode(String.self, forKey: .name)
            author = String(try c.decode(String.self, forKey: .author).prefix(40))
            version = try c.decode(String.self, forKey: .version)
            minAppVersion = try c.decodeIfPresent(String.self, forKey: .minAppVersion) ?? "0.0.0"
            tags = try c.decodeIfPresent([String].self, forKey: .tags) ?? []
            description = try c.decodeIfPresent(String.self, forKey: .description) ?? ""
            package = try c.decode(Package.self, forKey: .package)
            contentDigest = try c.decodeIfPresent(String.self, forKey: .contentDigest)
            signature = try c.decodeIfPresent(String.self, forKey: .signature)
            previews = try c.decodeIfPresent(Previews.self, forKey: .previews) ?? Previews(background: nil, widget: nil, frameTop: nil)
            appearance = (try? c.decodeIfPresent(AppearanceSettings.self, forKey: .appearance))?.clamped()
            animated = try c.decodeIfPresent(Bool.self, forKey: .animated) ?? false
        }

        /// 索引声称的官方签名能用内置公钥验过（安装后还要再核对实际内容指纹）
        var claimsOfficial: Bool {
            guard let signature, let contentDigest else { return false }
            return ThemeVerification.verifySignature(signature, digestHex: contentDigest)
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
        case .tooLarge: return String(localized: "外观包过大")
        case .sizeMismatch, .hashMismatch: return String(localized: "下载的外观包不完整或已被改动")
        case .signatureMismatch: return String(localized: "外观包内容与官方签名不符，已拒绝安装")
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
    static let modeKey = "galleryOnlineMode"

    @Published private(set) var phase: Phase = .idle
    @Published private(set) var themes: [GalleryCatalog.Theme] = []
    @Published private(set) var downloading: Set<String> = []
    @Published private var media: [String: GalleryPreviewMedia] = [:]
    @Published private(set) var catalogURL: URL
    private let session: URLSession
    private var mediaTasks: Set<String> = []

    init(catalogURL: URL? = nil) {
        let override = UserDefaults.standard.string(forKey: Self.catalogURLKey).flatMap(URL.init(string:))
        self.catalogURL = catalogURL ?? override ?? Self.defaultCatalogURL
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
        themes = []
        media = [:]
        mediaTasks = []
        Task { await load() }
    }

    func load() async {
        phase = .loading
        do {
            let data = try await fetch(catalogURL)
            let catalog = try JSONDecoder().decode(GalleryCatalog.self, from: data)
            guard catalog.schemaVersion == 1 else { throw OnlineGalleryError.unsupportedCatalog }
            themes = catalog.themes
            phase = .loaded
        } catch {
            phase = .failed(error.localizedDescription)
        }
    }

    func isDownloading(_ theme: GalleryCatalog.Theme) -> Bool { downloading.contains(theme.id) }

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
            guard let path, let url = URL(string: path, relativeTo: catalogURL),
                  let data = try? await fetch(url, limit: 8 * 1024 * 1024),
                  let src = CGImageSourceCreateWithData(data as CFData, nil) else { return nil }
            return CGImageSourceCreateImageAtIndex(src, 0, nil)
        }
        m.background = await image(theme.previews.background)
        m.widget = await image(theme.previews.widget)
        m.frameTop = await image(theme.previews.frameTop)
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
        guard let url = URL(string: theme.package.path, relativeTo: catalogURL) else { throw OnlineGalleryError.badStatus(0) }
        let data = try await fetch(url)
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
    func localItem(for theme: GalleryCatalog.Theme) -> GalleryThemeItem? {
        if let hit = items.first(where: { $0.meta.galleryId == theme.id }) { return hit }
        guard let digest = theme.contentDigest else { return nil }
        return items.first(where: { $0.meta.galleryId == nil && contentDigest(of: $0) == digest })
    }

    /// 下载在线外观并收入本地画廊。已装过同一外观时原地更新，保留本地 id、收藏和创建时间。
    @discardableResult
    func installOnline(_ theme: GalleryCatalog.Theme, from online: OnlineGallery) async -> GalleryThemeItem? {
        guard !busy else { return nil }
        let root = themesRoot
        let existing = localItem(for: theme)
        busy = true
        toast = existing == nil ? String(localized: "正在下载：\(theme.name)") : String(localized: "正在更新：\(theme.name)")
        defer { busy = false }
        do {
            let zip = try await online.download(theme, into: root)
            defer { try? FileManager.default.removeItem(at: zip) }
            let item = try await Task.detached(priority: .userInitiated) {
                try Self.installGalleryPackage(zip, theme: theme, root: root, existing: existing)
            }.value
            invalidateCaches(for: item.id)
            refresh()
            toast = existing == nil ? String(localized: "已下载到方寸画廊：\(theme.name)")
                : String(localized: "已更新：\(theme.name) \(theme.version)")
            return item
        } catch {
            toast = String(localized: "下载失败：\(error.localizedDescription)")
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
            let digest = ThemeVerification.contentDigest(settings: contents.settings, in: temp)
            var signature: String?
            if let sig = theme.signature {
                // 官方外观：签名与实际内容都要对上，否则视为被改动过，不安装
                guard let digest, digest == theme.contentDigest,
                      ThemeVerification.verifySignature(sig, digestHex: digest) else {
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
                signature: signature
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

// MARK: - 无窗口自检：用 App 同一套代码从画廊源下载、安装到隔离目录并核对结果

/// SuzuSettings --gallery-sync <catalog.json 地址> <隔离的用户目录>
/// 每个外观装两遍（第二遍走原地更新），输出来源、版本、本地 id 与官方标识。不写真实用户目录。
@MainActor
func runGallerySync(catalog: String, userDataDir: String) async -> Int32 {
    guard let url = URL(string: catalog) else { fputs("地址无效\n", stderr); return 2 }
    let dir = URL(fileURLWithPath: userDataDir, isDirectory: true)
    let online = OnlineGallery(catalogURL: url)
    await online.load()
    guard online.phase == .loaded else {
        fputs("索引读取失败：\(online.phase)\n", stderr)
        return 1
    }
    let library = ThemeLibraryStore(userDataDir: dir)
    var failed = 0
    for theme in online.themes {
        let before = online.status(of: theme, in: library)
        guard let first = await library.installOnline(theme, from: online) else {
            print("✗ \(theme.id) \(library.toast ?? "")")
            failed += 1
            continue
        }
        let again = await library.installOnline(theme, from: online)
        library.refresh()
        let item = library.items.first(where: { $0.meta.galleryId == theme.id })
        let official = item.map { library.isVerifiedOfficial($0) } ?? false
        let animated = item.map { ThemeMotion.isAnimated($0.settings, in: $0.folderURL) } ?? false
        let ok = item != nil && again?.id == first.id && item?.meta.source == .gallery
            && item?.meta.version == theme.version && official == (theme.signature != nil)
            && library.items.filter({ $0.meta.galleryId == theme.id }).count == 1
            && animated == theme.animated
        if !ok { failed += 1 }
        print("\(ok ? "✓" : "✗") \(theme.id) \(theme.name) 安装前=\(before) 来源=\(item?.meta.source.rawValue ?? "-") "
            + "版本=\(item?.meta.version ?? "-") 更新后同一项=\(again?.id == first.id) 官方标识=\(official) 动态=\(animated) "
            + "作者=\(item.map { library.displayAuthor(for: $0) } ?? "-") 状态=\(online.status(of: theme, in: library))")
    }
    print("\(online.themes.count - failed)/\(online.themes.count) 通过")
    return failed == 0 ? 0 : 1
}
