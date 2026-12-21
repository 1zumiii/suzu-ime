import CryptoKit
import Foundation

// MARK: - 语义化版本号

struct SemanticVersion: Comparable, Codable, Sendable, Hashable, CustomStringConvertible {
    let major: Int
    let minor: Int
    let patch: Int

    var description: String { "\(major).\(minor).\(patch)" }

    init(major: Int, minor: Int, patch: Int = 0) {
        self.major = major
        self.minor = minor
        self.patch = patch
    }

    /// 从版本串、tag 名或安装包名中提取第一组语义化版本号（如 "0.2.1"、"macos-v0.3.0"、"suzu-macos-0.3.1.pkg"）。
    /// 画廊每张卡片都要比版本，正则只编译一次
    private static let versionRegex = try? NSRegularExpression(pattern: #"(?:^|[^0-9])v?(\d+)\.(\d+)(?:\.(\d+))?(?:$|[^0-9])"#)

    static func parse(_ raw: String) -> SemanticVersion? {
        guard let regex = versionRegex,
              let match = regex.firstMatch(in: raw, range: NSRange(raw.startIndex..., in: raw)),
              let r1 = Range(match.range(at: 1), in: raw),
              let r2 = Range(match.range(at: 2), in: raw),
              let major = Int(raw[r1]),
              let minor = Int(raw[r2])
        else { return nil }
        let patch: Int
        if match.range(at: 3).location != NSNotFound,
           let r3 = Range(match.range(at: 3), in: raw),
           let p = Int(raw[r3]) {
            patch = p
        } else {
            patch = 0
        }
        return SemanticVersion(major: major, minor: minor, patch: patch)
    }

    static func < (lhs: SemanticVersion, rhs: SemanticVersion) -> Bool {
        if lhs.major != rhs.major { return lhs.major < rhs.major }
        if lhs.minor != rhs.minor { return lhs.minor < rhs.minor }
        return lhs.patch < rhs.patch
    }
}

// MARK: - Release 信息与持久化状态

struct GitHubReleaseInfo: Codable, Equatable, Sendable {
    let tagName: String
    let version: SemanticVersion
    let title: String
    let notes: String
    let htmlURL: URL
    let assetName: String
    let assetURL: URL
    let assetSize: Int64
    let assetSHA256: String?
    let publishedAt: String?
}

struct UpdateState: Codable, Equatable, Sendable {
    var autoCheckEnabled: Bool = true
    var lastCheckedAt: Date?
    var lastNotifiedVersion: String?
    var lastNotifiedAt: Date?
    var skippedVersion: String?
    var cachedLatest: GitHubReleaseInfo?

    /// 测试构建指向本机假发布服务时，状态写到另一份文件，不动真实的更新状态
    static var fileName: String { AppUpdater.devReleasesAPI == nil ? "update_state.json" : "update_state.dev.json" }

    static func load(from userDataDir: URL) -> UpdateState {
        let url = userDataDir.appendingPathComponent(fileName)
        guard let data = try? Data(contentsOf: url) else { return UpdateState() }
        let decoder = JSONDecoder()
        decoder.dateDecodingStrategy = .iso8601
        return (try? decoder.decode(UpdateState.self, from: data)) ?? UpdateState()
    }

    func save(to userDataDir: URL) {
        try? FileManager.default.createDirectory(at: userDataDir, withIntermediateDirectories: true)
        let url = userDataDir.appendingPathComponent(Self.fileName)
        let tmp = url.appendingPathExtension("tmp")
        let encoder = JSONEncoder()
        encoder.outputFormatting = [.prettyPrinted, .sortedKeys]
        encoder.dateEncodingStrategy = .iso8601
        guard let data = try? encoder.encode(self) else { return }
        do {
            try data.write(to: tmp, options: .atomic)
            _ = try FileManager.default.replaceItemAt(url, withItemAt: tmp)
        } catch {
            try? FileManager.default.removeItem(at: tmp)
        }
    }
}

// MARK: - 更新检查与下载核心

enum AppUpdaterError: LocalizedError {
    case httpStatus(Int)
    case integrityMismatch
    case invalidPackage

    var errorDescription: String? {
        switch self {
        case .httpStatus(let code):
            return String(localized: "GitHub 返回 HTTP \(code)，请稍后重试。")
        case .integrityMismatch:
            return String(localized: "安装包校验失败，请重新下载。")
        case .invalidPackage:
            return String(localized: "下载的安装包不完整，请重试。")
        }
    }
}

enum AppUpdater {
    static let githubReleasesAPI = URL(string: "https://api.github.com/repos/1zumiii/suzu-ime/releases?per_page=20")!
    /// 实际查询的发布列表地址。正式构建固定为 GitHub；Debug 构建可用环境变量 SUZU_DEV_RELEASES_API
    /// （只认本机地址，例如 http://127.0.0.1:8766/releases）换成本机假发布服务，走查“检查更新 → 弹窗 → 下载安装”。
    static var releasesAPI: URL { devReleasesAPI ?? githubReleasesAPI }

    static var devReleasesAPI: URL? {
        #if DEBUG
        if let value = ProcessInfo.processInfo.environment["SUZU_DEV_RELEASES_API"],
           let url = URL(string: value), url.scheme == "http" || url.scheme == "https",
           url.host == "127.0.0.1" || url.host == "localhost" {
            return url
        }
        #endif
        return nil
    }
    static let releasesPageURL = URL(string: "https://github.com/1zumiii/suzu-ime/releases")!
    static let stateChangedNotification = Notification.Name("izumiii.suzu.inputmethod.Suzu.updateStateChanged")
    static let openUpdateSheetNotification = Notification.Name("izumiii.suzu.inputmethod.Suzu.openUpdateSheet")

    /// 自动检查间隔：每 6 小时一次；睡眠唤醒后 2 小时起补查；打开设置窗口时 1 小时起顺手查
    static let checkInterval: TimeInterval = 6 * 3600
    static let wakeCheckInterval: TimeInterval = 2 * 3600
    static let settingsLaunchCheckInterval: TimeInterval = 3600
    /// 同一新版本的系统通知冷却期：每 3 天最多提醒一次（新版本号不受旧版冷却限制，应用内仍持续显示）
    static let notifyInterval: TimeInterval = 3 * 24 * 3600

    /// 输入法进程换上新版核心后，以新版本为准（Info.plist 是启动时的缓存）。
    nonisolated(unsafe) static var runningVersionOverride: String?

    static var currentVersion: SemanticVersion {
        let raw = runningVersionOverride
            ?? Bundle.main.infoDictionary?["CFBundleShortVersionString"] as? String ?? "0.0.0"
        return SemanticVersion.parse(raw) ?? SemanticVersion(major: 0, minor: 0, patch: 0)
    }

    static func shouldAutoCheck(state: UpdateState, now: Date = Date(), interval: TimeInterval = checkInterval) -> Bool {
        guard state.autoCheckEnabled else { return false }
        guard let last = state.lastCheckedAt else { return true }
        return now.timeIntervalSince(last) >= interval
    }

    static func shouldNotify(release: GitHubReleaseInfo, current: SemanticVersion, state: UpdateState, now: Date = Date()) -> Bool {
        guard release.version > current else { return false }
        let verStr = release.version.description
        if state.skippedVersion == verStr { return false }
        if state.lastNotifiedVersion == verStr, let lastAt = state.lastNotifiedAt {
            return now.timeIntervalSince(lastAt) >= notifyInterval
        }
        return true
    }

    static func hasAvailableUpdate(state: UpdateState, current: SemanticVersion = currentVersion) -> GitHubReleaseInfo? {
        guard let latest = state.cachedLatest, latest.version > current else { return nil }
        if state.skippedVersion == latest.version.description { return nil }
        return latest
    }

    static func postStateChanged() {
        DistributedNotificationCenter.default().postNotificationName(
            stateChangedNotification, object: nil, userInfo: nil, deliverImmediately: true
        )
    }

    static func postOpenUpdateSheet() {
        DistributedNotificationCenter.default().postNotificationName(
            openUpdateSheetNotification, object: nil, userInfo: nil, deliverImmediately: true
        )
    }

    // MARK: - GitHub API 解析

    private struct RawRelease: Decodable {
        struct Asset: Decodable {
            let name: String
            let size: Int64
            let digest: String?
            let browser_download_url: URL
        }

        let tag_name: String
        let name: String?
        let body: String?
        let html_url: URL
        let draft: Bool
        let prerelease: Bool
        let published_at: String?
        let assets: [Asset]
    }

    /// 从 GitHub Releases 列表 JSON 中选出版本号最高的 macOS 正式版（自动忽略 Android/Windows/草稿/预发布）。
    static func selectLatestMacRelease(from data: Data) throws -> GitHubReleaseInfo? {
        let releases = try JSONDecoder().decode([RawRelease].self, from: data)
        var best: GitHubReleaseInfo?

        for rel in releases where !rel.draft && !rel.prerelease {
            let tagLower = rel.tag_name.lowercased()
            let isMacTag = tagLower.hasPrefix("macos-") || tagLower.hasPrefix("mac-")

            let macAsset = rel.assets.first(where: { isMacPackage($0.name, preferPkg: true, allowAnyPkg: isMacTag) })
                ?? rel.assets.first(where: { isMacPackage($0.name, preferPkg: false, allowAnyPkg: isMacTag) })
            guard let asset = macAsset else { continue }

            // 优先从安装包名解析版本号（适配多平台共发同一 Release 时文件名带独立版本号的情况）
            guard let ver = SemanticVersion.parse(asset.name) ?? SemanticVersion.parse(rel.tag_name) else { continue }

            let sha256: String?
            if let digest = asset.digest, digest.lowercased().hasPrefix("sha256:") {
                let hex = String(digest.dropFirst("sha256:".count)).trimmingCharacters(in: .whitespacesAndNewlines)
                sha256 = hex.count == 64 ? hex.lowercased() : nil
            } else {
                sha256 = nil
            }

            let info = GitHubReleaseInfo(
                tagName: rel.tag_name,
                version: ver,
                title: (rel.name?.isEmpty == false ? rel.name! : rel.tag_name),
                notes: (rel.body ?? "").trimmingCharacters(in: .whitespacesAndNewlines),
                htmlURL: rel.html_url,
                assetName: asset.name,
                assetURL: asset.browser_download_url,
                assetSize: asset.size,
                assetSHA256: sha256,
                publishedAt: rel.published_at
            )
            if best == nil || info.version > best!.version {
                best = info
            }
        }
        return best
    }

    private static func isMacPackage(_ name: String, preferPkg: Bool, allowAnyPkg: Bool) -> Bool {
        let lower = name.lowercased()
        let isPkg = lower.hasSuffix(".pkg")
        let isDmg = lower.hasSuffix(".dmg")
        if preferPkg && !isPkg { return false }
        if !preferPkg && !isDmg { return false }
        if allowAnyPkg { return true }
        return lower.contains("macos") || lower.contains("mac-") || lower.contains("-mac.")
    }

    /// 先读公开发布页 releases/latest 的跳转得到最新正式版的 tag，本地比较版本号；只有发现新版本才调用 API 取更新说明与附件。
    /// 未登录的 API 每个地址每小时 60 次，共用出口的用户很快用完：API 返回 403、429 时按命名规则拼出安装包地址，哈希读同名 .sha256。
    /// 发布页读不到时退回只用 API。GitHub 整个连不上时改读 Cloudflare 镜像的清单；测试用的本机假发布服务不走镜像。
    static func fetchLatestRelease(currentVersion: SemanticVersion = currentVersion) async throws -> GitHubReleaseInfo? {
        guard devReleasesAPI == nil else { return try await fetchFromGitHub(currentVersion: currentVersion) }
        let current = currentVersion
        return try await ReleaseMirror.hedgedResource(
            github: { try await fetchFromGitHub(currentVersion: current) },
            mirror: {
                guard let mirror = try await fetchMirrorRelease() else { throw URLError(.cannotParseResponse) }
                return mirror
            }
        )
    }

    private static func fetchFromGitHub(currentVersion: SemanticVersion) async throws -> GitHubReleaseInfo? {
        let page = devReleasesAPI == nil ? try? await latestTagFromReleasePage(currentVersion: currentVersion) : nil
        if let page, let probe = fallbackRelease(tag: page.tag, pageURL: page.url, sha256: nil, size: 0),
           probe.version <= currentVersion {
            return probe
        }

        var req = URLRequest(url: releasesAPI)
        req.timeoutInterval = 15
        req.setValue("application/vnd.github+json", forHTTPHeaderField: "Accept")
        req.setValue("Suzu-macOS/\(currentVersion.description)", forHTTPHeaderField: "User-Agent")

        let (data, response) = try await URLSession.shared.data(for: req)
        if let http = response as? HTTPURLResponse, !(200...299).contains(http.statusCode) {
            if http.statusCode == 403 || http.statusCode == 429, let page,
               let release = try? await releaseFromAssetNames(tag: page.tag, pageURL: page.url, currentVersion: currentVersion) {
                return release
            }
            throw AppUpdaterError.httpStatus(http.statusCode)
        }
        return try selectLatestMacRelease(from: data)
    }

    // MARK: - API 限流时的备用路径

    static let repoWebURL = "https://github.com/1zumiii/suzu-ime"
    private static let releaseTagPath = "/1zumiii/suzu-ime/releases/tag/"

    /// 发布页 releases/latest 跳转地址里的 tag；不是本仓库的发布页时返回 nil。
    static func tagOfReleaseURL(_ url: URL) -> String? {
        guard url.scheme == "https", url.host == "github.com", url.path.hasPrefix(releaseTagPath) else { return nil }
        let tag = String(url.path.dropFirst(releaseTagPath.count))
        return tag.isEmpty || tag.contains("/") ? nil : tag
    }

    /// .sha256 文件（“哈希  文件名”）里的哈希。
    static func sha256FromChecksumFile(_ text: String) -> String? {
        guard let first = text.split(whereSeparator: { $0 == " " || $0 == "\t" || $0 == "\n" || $0 == "\r" }).first else { return nil }
        let hex = first.lowercased()
        return hex.count == 64 && hex.allSatisfy({ $0.isHexDigit }) ? hex : nil
    }

    /// 三端版本号与 tag 一致（1.9.0 起），安装包名由版本号拼出：suzu-macos-v<版本>.pkg
    static func fallbackRelease(tag: String, pageURL: URL, sha256: String?, size: Int64) -> GitHubReleaseInfo? {
        guard let ver = SemanticVersion.parse(tag) else { return nil }
        let name = "suzu-macos-v\(ver.description).pkg"
        guard let assetURL = URL(string: "\(repoWebURL)/releases/download/\(tag)/\(name)") else { return nil }
        return GitHubReleaseInfo(tagName: tag, version: ver, title: tag, notes: "", htmlURL: pageURL,
                                 assetName: name, assetURL: assetURL, assetSize: size, assetSHA256: sha256, publishedAt: nil)
    }

    private final class NoRedirect: NSObject, URLSessionTaskDelegate {
        func urlSession(_ session: URLSession, task: URLSessionTask, willPerformHTTPRedirection response: HTTPURLResponse,
                        newRequest request: URLRequest) async -> URLRequest? { nil }
    }

    /// releases/latest 跳转（不跟过去）里的 tag。发布页本身跳过草稿与预发布，也不计入 API 次数。
    static func latestTagFromReleasePage(currentVersion: SemanticVersion) async throws -> (tag: String, url: URL)? {
        var head = URLRequest(url: URL(string: "\(repoWebURL)/releases/latest")!)
        head.httpMethod = "HEAD"
        head.timeoutInterval = 15
        head.setValue("Suzu-macOS/\(currentVersion.description)", forHTTPHeaderField: "User-Agent")
        let (_, resp) = try await URLSession.shared.data(for: head, delegate: NoRedirect())
        guard let http = resp as? HTTPURLResponse, (300...399).contains(http.statusCode),
              let loc = http.value(forHTTPHeaderField: "Location"), let url = URL(string: loc),
              let tag = tagOfReleaseURL(url) else { return nil }
        return (tag, url)
    }

    /// API 限流时：取同名 .sha256 与安装包大小，下载地址走 github.com。没有 .sha256 就当作这一版没有 macOS 包。
    static func releaseFromAssetNames(tag: String, pageURL: URL, currentVersion: SemanticVersion) async throws -> GitHubReleaseInfo? {
        guard let probe = fallbackRelease(tag: tag, pageURL: pageURL, sha256: nil, size: 0) else { return nil }
        let ua = "Suzu-macOS/\(currentVersion.description)"
        var shaReq = URLRequest(url: probe.assetURL.appendingPathExtension("sha256"))
        shaReq.timeoutInterval = 15
        shaReq.setValue(ua, forHTTPHeaderField: "User-Agent")
        let (shaData, shaResp) = try await URLSession.shared.data(for: shaReq)
        guard let shaHTTP = shaResp as? HTTPURLResponse, shaHTTP.statusCode == 200,
              let sha = sha256FromChecksumFile(String(decoding: shaData, as: UTF8.self)) else { return nil }

        var sizeReq = URLRequest(url: probe.assetURL)
        sizeReq.httpMethod = "HEAD"
        sizeReq.timeoutInterval = 15
        sizeReq.setValue(ua, forHTTPHeaderField: "User-Agent")
        let size = (try? await URLSession.shared.data(for: sizeReq).1.expectedContentLength).map { max($0, 0) } ?? 0
        return fallbackRelease(tag: tag, pageURL: pageURL, sha256: sha, size: size)
    }

    /// 流式下载安装包到缓存目录，实时汇报进度并在有 digest 时校验 SHA-256。
    /// 从 GitHub 下载失败（连不上、中断、校验不符）时，同名安装包改从 Cloudflare 镜像重下一次，哈希缺了就用镜像清单的。
    static func downloadPackage(
        release: GitHubReleaseInfo,
        progress: @escaping @Sendable (Int64, Int64) -> Void
    ) async throws -> URL {
        // 镜像地址：按当前镜像线路偏好（Cloudflare / EdgeOne）依次尝试
        if release.assetURL.host == ReleaseMirror.base.host || release.assetURL.host == ReleaseMirror.backupHost {
            return try await ReleaseMirror.firstSuccess(ReleaseMirror.alternates(release.assetURL)) {
                try await download(release, from: $0, sha256: release.assetSHA256, progress: progress)
            }
        }
        // 应用级线路偏好走镜像（手动选择镜像或启动探测发现 GitHub 不通）时，先走镜像，失败再兜底 GitHub（不再重复试镜像）
        var mirrorTried = false
        if release.assetURL.host == "github.com", NetworkRoutes.shared.snapshot.prefersMirrorForResources,
           let mirror = try? await fetchMirrorRelease(), mirror.assetName == release.assetName {
            mirrorTried = true
            do {
                return try await ReleaseMirror.firstSuccess(ReleaseMirror.alternates(mirror.assetURL)) {
                    try await download(release, from: $0, sha256: release.assetSHA256 ?? mirror.assetSHA256, progress: progress)
                }
            } catch {
                guard !ReleaseMirror.isCancellation(error) else { throw error }
            }
        }
        do {
            return try await download(release, from: release.assetURL, sha256: release.assetSHA256, progress: progress)
        } catch {
            guard !ReleaseMirror.isCancellation(error) else { throw error }
            guard !mirrorTried, release.assetURL.host == "github.com",
                  let mirror = try? await fetchMirrorRelease(), mirror.assetName == release.assetName else { throw error }
            return try await ReleaseMirror.firstSuccess(ReleaseMirror.alternates(mirror.assetURL)) {
                try await download(release, from: $0, sha256: release.assetSHA256 ?? mirror.assetSHA256, progress: progress)
            }
        }
    }

    private static func download(
        _ release: GitHubReleaseInfo, from url: URL, sha256: String?,
        progress: @escaping @Sendable (Int64, Int64) -> Void
    ) async throws -> URL {
        let caches = FileManager.default.urls(for: .cachesDirectory, in: .userDomainMask)[0]
            .appendingPathComponent("izumiii.suzu.settings/updates", isDirectory: true)
        try FileManager.default.createDirectory(at: caches, withIntermediateDirectories: true)

        let safeName = (release.assetName as NSString).lastPathComponent
        let dest = caches.appendingPathComponent(safeName)
        // 只留本次下载的安装包：以前下载过的版本和中断留下的半截文件都清掉，免得每次升级多占一份空间
        for old in (try? FileManager.default.contentsOfDirectory(at: caches, includingPropertiesForKeys: nil)) ?? []
            where old.lastPathComponent != safeName {
            try? FileManager.default.removeItem(at: old)
        }
        let part = dest.appendingPathExtension("part")
        try? FileManager.default.removeItem(at: part)

        var req = URLRequest(url: url)
        req.timeoutInterval = 60
        req.setValue("Suzu-macOS/\(currentVersion.description)", forHTTPHeaderField: "User-Agent")

        let (bytes, response) = try await URLSession.shared.bytes(for: req)
        if let http = response as? HTTPURLResponse, !(200...299).contains(http.statusCode) {
            throw AppUpdaterError.httpStatus(http.statusCode)
        }

        let expectedTotal = release.assetSize > 0 ? release.assetSize : response.expectedContentLength
        FileManager.default.createFile(atPath: part.path, contents: nil)
        let handle = try FileHandle(forWritingTo: part)
        defer { try? handle.close() }

        var hasher = SHA256()
        var received: Int64 = 0
        var chunk = Data()
        chunk.reserveCapacity(64 * 1024)
        var lastReported: Int64 = 0

        do {
            for try await byte in bytes {
                try Task.checkCancellation()
                chunk.append(byte)
                if chunk.count >= 64 * 1024 {
                    try handle.write(contentsOf: chunk)
                    hasher.update(data: chunk)
                    received += Int64(chunk.count)
                    chunk.removeAll(keepingCapacity: true)
                    if received - lastReported >= 128 * 1024 {
                        lastReported = received
                        progress(received, expectedTotal)
                    }
                }
            }
            if !chunk.isEmpty {
                try handle.write(contentsOf: chunk)
                hasher.update(data: chunk)
                received += Int64(chunk.count)
            }
            progress(received, expectedTotal)
        } catch {
            try? FileManager.default.removeItem(at: part)
            throw error
        }

        guard received > 0 else {
            try? FileManager.default.removeItem(at: part)
            throw AppUpdaterError.invalidPackage
        }

        if let expectedSHA = sha256 {
            let actual = hasher.finalize().map { String(format: "%02x", $0) }.joined()
            if actual != expectedSHA {
                try? FileManager.default.removeItem(at: part)
                throw AppUpdaterError.integrityMismatch
            }
        }

        if FileManager.default.fileExists(atPath: dest.path) {
            try? FileManager.default.removeItem(at: dest)
        }
        try FileManager.default.moveItem(at: part, to: dest)
        return dest
    }
}
