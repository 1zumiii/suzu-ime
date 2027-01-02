import AppKit
import CoreGraphics
import Foundation
import ImageIO

// MARK: - 画廊卡片数据：在后台准备，主线程只读缓存
//
// 缩略图和官方标识在导入、保存、覆盖、下载时就生成（warmUp），浏览时只读缓存。
// 打开画廊页时后台核对全部外观的官方标识（筛选栏的“官方”计数要用），卡片按滚动位置分批显示，
// 缓存都在时一批只要几毫秒；没缓存的（首次升级、外部改动）才现做，卡片备好才出现，不先画占位再补图。
// - 缩略图存进外观文件夹里的 .thumbs/，按原图的大小和修改时间判断是否过期，以后打开直接读小图。
// - 官方标识的核对结果存进 .verify.json。大小和修改时间只用来判断缓存是否失效：没变时沿用上次按内容哈希
//   和签名得出的结果，变了就重新哈希。导出外观包、与在线画廊合并这类要对外的操作，始终按实际内容重新哈希。
// 以点开头的文件不算外观内容，不计入文件哈希。

struct GalleryCardPrep: Sendable {
    var media: GalleryPreviewMedia
    var verified: Bool
    /// 旧外观按旧指纹认成官方后要写回的 meta
    var upgradedMeta: GalleryThemeMeta?
}

extension GalleryPreviewMedia: @unchecked Sendable {}

extension ThemeLibraryStore {
    /// 导入、保存、覆盖、下载后（新出现或 updatedAt 变了的外观）立即在后台生成缩略图并核对，
    /// 之后浏览画廊只读缓存。启动时第一次读列表不做，交给打开画廊页时按需准备
    func warmUp(changedSince previous: [String: Date]) {
        guard !previous.isEmpty else { return }
        let changed = items.filter { previous[$0.id] != $0.meta.updatedAt }
        guard !changed.isEmpty else { return }
        Task(priority: .utility) { await prepareCards(changed) }
    }

    func isPrepared(_ id: String) -> Bool {
        previewCache[id] != nil && verifiedCache[id] != nil
    }

    /// 核对全部外观的官方标识（后台、有文件状态缓存，很快），供筛选计数用
    func prepareVerification() async {
        // 没记旧指纹的本地外观：后台补算并写回 meta，之后与在线画廊比对时主线程不用再哈希
        let noDigest = items.filter { $0.meta.galleryId == nil && $0.meta.packageDigest == nil && contentDigest(of: $0) == nil }
        if !noDigest.isEmpty {
            let digests = await Self.runConcurrently(noDigest, priority: .utility) { item in
                ThemeVerification.contentDigest(settings: item.settings, in: item.folderURL)
            }
            for (item, d) in zip(noDigest, digests) {
                guard let d else { continue }
                digestCache[item.id] = d
                if let cur = items.first(where: { $0.id == item.id }) {
                    var meta = cur.meta
                    meta.contentDigest = d
                    adopt(meta, for: cur)
                }
            }
        }
        let pending = items.filter { verifiedCache[$0.id] == nil }
        guard !pending.isEmpty else { objectWillChange.send(); return }
        let results = await Self.runConcurrently(pending, priority: .utility) { item in
            Self.verify(item)
        }
        for (item, (ok, upgraded)) in zip(pending, results) {
            verifiedCache[item.id] = ok
            if let upgraded { adopt(upgraded, for: item) }
        }
        objectWillChange.send()
    }

    /// 准备一批卡片（缩略图和官方标识），备好后卡片才显示
    func prepareCards(_ batch: [GalleryThemeItem]) async {
        let pending = batch.filter { !isPrepared($0.id) }
        guard !pending.isEmpty else { return }
        let results = await Self.runConcurrently(pending) { item in
            let (ok, upgraded) = Self.verify(item)
            return GalleryCardPrep(media: Self.thumbnails(item), verified: ok, upgradedMeta: upgraded)
        }
        for (item, r) in zip(pending, results) {
            previewCache[item.id] = r.media
            verifiedCache[item.id] = r.verified
            if let upgraded = r.upgradedMeta { adopt(upgraded, for: item) }
        }
        objectWillChange.send()
    }

    private func adopt(_ meta: GalleryThemeMeta, for item: GalleryThemeItem) {
        guard (try? Self.writeMeta(meta, to: item.folderURL)) != nil,
              let idx = items.firstIndex(where: { $0.id == item.id }) else { return }
        items[idx].meta = meta
    }

    /// 官方外观：本地文件与导入时一致，且（签名能用内置公钥验过外观包指纹，或是签名规范定下前就在本机的官方外观）。
    /// 主线程上只读缓存；没缓存时（无窗口自检、下载后立即核对）才当场算
    func isVerifiedOfficial(_ item: GalleryThemeItem) -> Bool {
        if let cached = verifiedCache[item.id] { return cached }
        let (ok, upgraded) = Self.verify(item)
        verifiedCache[item.id] = ok
        if let upgraded { adopt(upgraded, for: item) }
        return ok
    }

    /// 未验证的作者不能显示成官方作者名，免得只差一个图标就被当成官方
    func displayAuthor(for item: GalleryThemeItem) -> String {
        if verifiedCache[item.id] == true { return ThemeVerification.officialAuthorName }
        let author = ThemeVerification.sanitizedAuthor(item.meta.author)
        return author.caseInsensitiveCompare(ThemeVerification.officialAuthorName) == .orderedSame ? "" : author
    }

    /// 卡片预览图；没缓存时当场生成（只有无窗口自检和在线卡片走到这里）
    func preview(for item: GalleryThemeItem) -> GalleryPreviewMedia {
        if let cached = previewCache[item.id] { return cached }
        let media = Self.thumbnails(item)
        previewCache[item.id] = media
        return media
    }

    // MARK: 后台计算

    nonisolated static func runConcurrently<T: Sendable>(_ items: [GalleryThemeItem], priority: TaskPriority = .userInitiated,
                                                         _ work: @escaping @Sendable (GalleryThemeItem) -> T) async -> [T] {
        await withTaskGroup(of: (Int, T).self) { group in
            var out = [T?](repeating: nil, count: items.count)
            var next = 0
            let width = min(4, items.count)
            func add() {
                let i = next, item = items[i]
                next += 1
                group.addTask(priority: priority) { (i, work(item)) }
            }
            for _ in 0..<width { add() }
            while let (i, r) = await group.next() {
                out[i] = r
                if next < items.count { add() }
            }
            return out.map { $0! }
        }
    }

    private struct VerifyRecord: Codable {
        var key: String
        var stamps: [String: String]
        var ok: Bool
    }

    /// 文件夹里除 meta.json 和点开头的文件外，每个文件的“大小-修改时间”
    nonisolated static func fileStamps(_ dir: URL) -> [String: String] {
        let keys: [URLResourceKey] = [.isRegularFileKey, .fileSizeKey, .contentModificationDateKey]
        guard let walker = FileManager.default.enumerator(at: dir, includingPropertiesForKeys: keys,
                                                          options: [.skipsHiddenFiles]) else { return [:] }
        let base = dir.standardizedFileURL.path + "/"
        var out: [String: String] = [:]
        for case let url as URL in walker {
            guard let v = try? url.resourceValues(forKeys: Set(keys)), v.isRegularFile == true else { continue }
            let rel = String(url.standardizedFileURL.path.dropFirst(base.count))
            if rel == GalleryThemeMeta.fileName { continue }
            out[rel] = "\(v.fileSize ?? -1)-\(v.contentModificationDate?.timeIntervalSince1970 ?? 0)"
        }
        return out
    }

    nonisolated static func verify(_ item: GalleryThemeItem) -> (Bool, GalleryThemeMeta?) {
        let r = verify(item, cacheOnly: false)
        return (r.0 ?? false, r.1)
    }

    nonisolated static func verify(_ item: GalleryThemeItem, cacheOnly: Bool) -> (Bool?, GalleryThemeMeta?) {
        let m = item.meta
        // 签名、指纹或记录的文件哈希变了，缓存就作废
        let key = [m.signature ?? "", m.packageDigest ?? "", m.legacyOfficial ? "L" : "",
                   (m.fileHashes ?? [:]).sorted { $0.key < $1.key }.map { "\($0.key)=\($0.value)" }.joined(separator: ",")]
            .joined(separator: "|")
        let recordURL = item.folderURL.appendingPathComponent(".verify.json")
        let stamps = fileStamps(item.folderURL)
        if let data = try? Data(contentsOf: recordURL),
           let rec = try? JSONDecoder().decode(VerifyRecord.self, from: data),
           rec.key == key, rec.stamps == stamps {
            return (rec.ok, nil)
        }
        if cacheOnly { return (nil, nil) }
        var ok = false
        var upgraded: GalleryThemeMeta?
        if let hashes = m.fileHashes {
            let intact = ThemeVerification.folderHashes(item.folderURL) == hashes
            let signed = m.signature.flatMap { sig in
                m.packageDigest.map { ThemeVerification.verifySignature(sig, digestHex: $0) }
            } ?? false
            ok = intact && (signed || m.legacyOfficial)
        } else if let digest = ThemeVerification.contentDigest(settings: item.settings, in: item.folderURL),
                  ThemeVerification.legacyOfficialDigests.contains(digest) {
            // 升级前收入的官方外观：按实际文件现算旧指纹（不信 meta 里记的），认出后改记文件哈希
            ok = true
            var meta = m
            meta.legacyOfficial = true
            meta.fileHashes = ThemeVerification.folderHashes(item.folderURL)
            upgraded = meta
        }
        if upgraded == nil {
            let rec = VerifyRecord(key: key, stamps: stamps, ok: ok)
            try? JSONEncoder().encode(rec).write(to: recordURL, options: .atomic)
        }
        return (ok, upgraded)
    }

    // MARK: 缩略图

    private struct ThumbRecord: Codable {
        var sources: [String: String]   // 角色 → 原图“文件名-大小-修改时间”
        var animated: Bool
    }

    /// 只读磁盘缓存（.thumbs/ 和 .verify.json），都命中时直接记进内存，返回 true。
    /// 一张卡片约 2 ms，浏览已建好缓存的画廊时首屏同步就能出来，不用等后台任务
    func loadCachedCard(_ item: GalleryThemeItem) -> Bool {
        if isPrepared(item.id) { return true }
        guard let verified = Self.verify(item, cacheOnly: true).0,
              let media = Self.thumbnails(item, cacheOnly: true) else { return false }
        previewCache[item.id] = media
        verifiedCache[item.id] = verified
        return true
    }

    nonisolated static func thumbnails(_ item: GalleryThemeItem) -> GalleryPreviewMedia {
        thumbnails(item, cacheOnly: false) ?? GalleryPreviewMedia()
    }

    /// 卡片只有约 400×112 pt：背景取最长边 1024 像素，挂件 512 像素
    nonisolated static func thumbnails(_ item: GalleryThemeItem, cacheOnly: Bool) -> GalleryPreviewMedia? {
        let s = item.settings
        var sources: [String: (URL, Int)] = [:]
        if s.decorationsEnabled {
            if !s.backgroundImage.isEmpty, let u = SkinImages.url(s.backgroundImage, in: item.folderURL) { sources["background"] = (u, 1024) }
            if !s.widgetImage.isEmpty, let u = SkinImages.url(s.widgetImage, in: item.folderURL) { sources["widget"] = (u, 512) }
        }
        func stamp(_ u: URL) -> String {
            let v = try? u.resourceValues(forKeys: [.fileSizeKey, .contentModificationDateKey])
            return "\(u.lastPathComponent)-\(v?.fileSize ?? -1)-\(v?.contentModificationDate?.timeIntervalSince1970 ?? 0)"
        }
        let stamps = sources.mapValues { stamp($0.0) }
        let dir = item.folderURL.appendingPathComponent(".thumbs", isDirectory: true)
        let recordURL = dir.appendingPathComponent("thumbs.json")
        func assign(_ media: inout GalleryPreviewMedia, _ role: String, _ image: CGImage?) {
            switch role {
            case "background": media.background = image
            default: media.widget = image
            }
        }
        // 边缘装饰按原图像素定位，不能缩；图本来就小，直接读
        let frame = s.decorationsEnabled ? SkinFrame.load(s, from: item.folderURL) : [:]
        var media = GalleryPreviewMedia(frame: frame)
        if let data = try? Data(contentsOf: recordURL),
           let rec = try? JSONDecoder().decode(ThumbRecord.self, from: data), rec.sources == stamps {
            var complete = true
            for role in stamps.keys {
                let u = dir.appendingPathComponent(role + ".png")
                guard let src = CGImageSourceCreateWithURL(u as CFURL, nil),
                      let img = CGImageSourceCreateImageAtIndex(src, 0, [kCGImageSourceShouldCacheImmediately: true] as CFDictionary)
                else { complete = false; break }
                assign(&media, role, img)
            }
            if complete {
                media.animated = rec.animated
                media.traced = SceneDocument.traced(s.sceneTheme, in: item.folderURL)
                return media
            }
            media = GalleryPreviewMedia(frame: frame)
        }
        if cacheOnly { return nil }
        try? FileManager.default.removeItem(at: dir)
        try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        for (role, (url, maxPixel)) in sources {
            let img = thumbnail(url, maxPixel: maxPixel)
            assign(&media, role, img)
            if let img, let dest = CGImageDestinationCreateWithURL(dir.appendingPathComponent(role + ".png") as CFURL,
                                                                    "public.png" as CFString, 1, nil) {
                CGImageDestinationAddImage(dest, img, nil)
                CGImageDestinationFinalize(dest)
            }
        }
        media.animated = ThemeMotion.isAnimated(s, in: item.folderURL)
        media.traced = SceneDocument.traced(s.sceneTheme, in: item.folderURL)
        if let data = try? JSONEncoder().encode(ThumbRecord(sources: stamps, animated: media.animated)) {
            try? data.write(to: recordURL, options: .atomic)
        }
        return media
    }

    /// 小于上限的图按原尺寸返回，像素画不受影响
    nonisolated private static func thumbnail(_ url: URL, maxPixel: Int) -> CGImage? {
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
}
