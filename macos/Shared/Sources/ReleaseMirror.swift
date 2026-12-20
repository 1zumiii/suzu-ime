import Foundation

/// Cloudflare R2 上的下载镜像（download.suzu-ime.com）。GitHub 连不上时，检查更新和下载安装包改走这里。
/// 镜像由仓库的 Sync Release Mirror 工作流维护：四个安装包都对过 GitHub 发布的 SHA-256，才更新 latest.json。
enum ReleaseMirror {
    static let base = URL(string: "https://download.suzu-ime.com/")!
    static let manifestURL = base.appendingPathComponent("latest.json")
    /// 第二个镜像：腾讯云 EdgeOne 全球加速，回源到同一个 R2，内容相同。Cloudflare 那条线不通时再试它
    static let backupHost = "mirror.suzu-ime.com"

    /// 镜像地址依次可试的线路：Cloudflare，再 EdgeOne。不是镜像的地址原样返回
    static func alternates(_ url: URL) -> [URL] {
        guard url.host == base.host, var c = URLComponents(url: url, resolvingAgainstBaseURL: true) else { return [url] }
        c.host = backupHost
        return [url] + (c.url.map { [$0] } ?? [])
    }

    /// 依次试每个地址，第一个成功的结果返回；用户取消时不再换线路
    static func firstSuccess<T>(_ urls: [URL], _ body: (URL) async throws -> T) async throws -> T {
        var last: Error = URLError(.badURL)
        for url in urls {
            do {
                return try await body(url)
            } catch {
                if isCancellation(error) || Task.isCancelled { throw error }
                last = error
            }
        }
        throw last
    }

    private struct Manifest: Decodable {
        struct File: Decodable {
            let name: String
            let sha256: String
        }

        let version: String
        let title: String?
        let notes: String?
        let files: [String: File]
    }

    /// 清单里某个平台的安装包。文件名必须是这一版按命名规则拼出的名字，哈希必须是 64 位十六进制
    static func entry(_ data: Data, key: String,
                      name: (SemanticVersion) -> String)
        -> (version: SemanticVersion, name: String, sha256: String, title: String?, notes: String)? {
        guard let manifest = try? JSONDecoder().decode(Manifest.self, from: data), manifest.version.hasPrefix("v"),
              let version = SemanticVersion.parse(manifest.version),
              let file = manifest.files[key], file.name == name(version) else { return nil }
        let sha = file.sha256.lowercased()
        guard sha.count == 64, sha.allSatisfy({ $0.isHexDigit }) else { return nil }
        let title = manifest.title.flatMap { $0.isEmpty ? nil : $0 }
        return (version, file.name, sha, title, manifest.notes ?? "")
    }

    static func fetchManifest(userAgent: String) async throws -> Data {
        try await firstSuccess(alternates(manifestURL)) { url in
            var request = URLRequest(url: url)
            request.timeoutInterval = 15
            request.cachePolicy = .reloadIgnoringLocalCacheData
            request.setValue(userAgent, forHTTPHeaderField: "User-Agent")
            let (data, response) = try await URLSession.shared.data(for: request)
            if let http = response as? HTTPURLResponse, http.statusCode != 200 { throw AppUpdaterError.httpStatus(http.statusCode) }
            return data
        }
    }

    /// 用户取消不换线路
    static func isCancellation(_ error: Error) -> Bool {
        error is CancellationError || (error as? URLError)?.code == .cancelled
    }

    /// 词库包、模型等按 SHA-256 存放的文件（Sync Catalog Mirror 工作流上传前已核对哈希，下载方仍要自己核对）
    static func blobURL(sha256: String) -> URL { base.appendingPathComponent("blob/\(sha256.lowercased())") }

    /// 词库与模型目录的镜像（内容与仓库 main 分支上的相同）
    static func catalogURL(_ name: String) -> URL { base.appendingPathComponent("catalog/\(name)") }

    /// 原站请求失败（连不上、非 2xx）时换镜像地址重试一次；取消不换线路
    static func data(for request: URLRequest, mirror: URL) async throws -> (Data, URLResponse) {
        do {
            let (data, response) = try await URLSession.shared.data(for: request)
            if let http = response as? HTTPURLResponse, !(200..<300).contains(http.statusCode) { throw URLError(.badServerResponse) }
            return (data, response)
        } catch {
            guard !isCancellation(error) else { throw error }
            return try await firstSuccess(alternates(mirror)) { url in
                var retry = request
                retry.url = url
                let (data, response) = try await URLSession.shared.data(for: retry)
                if let http = response as? HTTPURLResponse, !(200..<300).contains(http.statusCode) { throw URLError(.badServerResponse) }
                return (data, response)
            }
        }
    }

    /// 同上，下载到临时文件
    static func download(from url: URL, mirror: URL) async throws -> (URL, URLResponse) {
        do {
            let (file, response) = try await URLSession.shared.download(from: url)
            if let http = response as? HTTPURLResponse, !(200..<300).contains(http.statusCode) {
                try? FileManager.default.removeItem(at: file)
                throw URLError(.badServerResponse)
            }
            return (file, response)
        } catch {
            guard !isCancellation(error) else { throw error }
            return try await firstSuccess(alternates(mirror)) { url in
                let (file, response) = try await URLSession.shared.download(from: url)
                if let http = response as? HTTPURLResponse, !(200..<300).contains(http.statusCode) {
                    try? FileManager.default.removeItem(at: file)
                    throw URLError(.badServerResponse)
                }
                return (file, response)
            }
        }
    }

    /// 上游提交的提交时间。GitHub API 连不上时读镜像上的 catalog/commits.json（工作流记下的词库各版本提交时间）
    static func commitDate(sha: String) async throws -> String {
        let (data, response) = try await firstSuccess(alternates(catalogURL("commits.json"))) { url in
            let (data, response) = try await URLSession.shared.data(for: URLRequest(
                url: url, cachePolicy: .reloadIgnoringLocalCacheData, timeoutInterval: 15))
            guard (response as? HTTPURLResponse)?.statusCode == 200 else { throw URLError(.badServerResponse) }
            return (data, response)
        }
        guard (response as? HTTPURLResponse)?.statusCode == 200, data.count < 1_048_576,
              let dates = try? JSONDecoder().decode([String: String].self, from: data),
              let date = dates[sha], date.hasSuffix("Z") else { throw URLError(.cannotParseResponse) }
        return date
    }
}

extension AppUpdater {
    static let mirrorKey = "mirror-macos"

    static func macPackageName(_ version: SemanticVersion) -> String { "suzu-macos-v\(version.description).pkg" }

    /// 镜像清单对应的 macOS 发布：下载地址走镜像，哈希取清单，发布页仍指向 GitHub。标题和更新说明取清单里的（旧清单没有时为空）
    static func mirrorRelease(from data: Data) -> GitHubReleaseInfo? {
        guard let entry = ReleaseMirror.entry(data, key: mirrorKey, name: macPackageName) else { return nil }
        let tag = "Suzu-ime-v\(entry.version.description)"
        guard let page = URL(string: "\(repoWebURL)/releases/tag/\(tag)") else { return nil }
        return GitHubReleaseInfo(tagName: tag, version: entry.version, title: entry.title ?? tag, notes: entry.notes, htmlURL: page,
                                 assetName: entry.name, assetURL: ReleaseMirror.base.appendingPathComponent(entry.name),
                                 assetSize: 0, assetSHA256: entry.sha256, publishedAt: nil)
    }

    static func fetchMirrorRelease() async throws -> GitHubReleaseInfo? {
        mirrorRelease(from: try await ReleaseMirror.fetchManifest(userAgent: "Suzu-macOS/\(currentVersion.description)"))
    }
}
