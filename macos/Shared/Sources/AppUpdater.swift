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
    static func parse(_ raw: String) -> SemanticVersion? {
        let pattern = #"(?:^|[^0-9])v?(\d+)\.(\d+)(?:\.(\d+))?(?:$|[^0-9])"#
        guard let regex = try? NSRegularExpression(pattern: pattern),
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

    /// 自动检查间隔：每天最多一次
    static let checkInterval: TimeInterval = 24 * 3600
    /// 同一新版本的系统通知冷却期：每 3 天最多提醒一次（应用内仍持续显示）
    static let notifyInterval: TimeInterval = 3 * 24 * 3600

    /// 输入法进程换上新版核心后，以新版本为准（Info.plist 是启动时的缓存）。
    nonisolated(unsafe) static var runningVersionOverride: String?

    static var currentVersion: SemanticVersion {
        let raw = runningVersionOverride
            ?? Bundle.main.infoDictionary?["CFBundleShortVersionString"] as? String ?? "0.0.0"
        return SemanticVersion.parse(raw) ?? SemanticVersion(major: 0, minor: 0, patch: 0)
    }

    static func shouldAutoCheck(state: UpdateState, now: Date = Date()) -> Bool {
        guard state.autoCheckEnabled else { return false }
        guard let last = state.lastCheckedAt else { return true }
        return now.timeIntervalSince(last) >= checkInterval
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

    static func fetchLatestRelease(currentVersion: SemanticVersion = currentVersion) async throws -> GitHubReleaseInfo? {
        var req = URLRequest(url: releasesAPI)
        req.timeoutInterval = 15
        req.setValue("application/vnd.github+json", forHTTPHeaderField: "Accept")
        req.setValue("Suzu-macOS/\(currentVersion.description)", forHTTPHeaderField: "User-Agent")

        let (data, response) = try await URLSession.shared.data(for: req)
        if let http = response as? HTTPURLResponse, !(200...299).contains(http.statusCode) {
            throw AppUpdaterError.httpStatus(http.statusCode)
        }
        return try selectLatestMacRelease(from: data)
    }

    /// 流式下载安装包到缓存目录，实时汇报进度并在有 digest 时校验 SHA-256。
    static func downloadPackage(
        release: GitHubReleaseInfo,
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

        var req = URLRequest(url: release.assetURL)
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

        if let expectedSHA = release.assetSHA256 {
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
