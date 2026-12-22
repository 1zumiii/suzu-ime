import CryptoKit
import Foundation

/// 用户导入词库（ime-151）。导入、启用、定位都写在用户目录的 suzu_dicts/ 里，由核心合并出下一份词库；
/// 这里改完就请输入法部署，输入法部署时装上新词库，验证通过才切换，失败保留上一份。
@MainActor
final class DictStore: ObservableObject {
    struct Counts: Decodable, Equatable {
        let total: Int
        let with_reading: Int
        let from_file: Int
        let inferred: Int
        let low_confidence: Int
        let no_reading: Int
        let bad_file_reading: Int
        let ai_limited: Int
        let dup_main: Int
        let certain: Int
    }

    struct Dict: Decodable, Identifiable, Equatable {
        let id: String
        let name: String
        let format: String
        let source: String
        let mode: String
        let pending: String   // skip：待确认读音的词条先不导入；include：按推断读音导入
        let enabled: Bool
        let imported_at: Int
        let counts: Counts

        /// 还没校对、也没被导入的待确认词条数
        var pendingReview: Int { pending == "skip" ? counts.low_confidence : 0 }
    }

    struct Build: Decodable, Equatable {
        let state: String        // ok / building / waiting
        let last: String         // ok / failed / 空
        let message: String
        let time: Int
        let active_entries: Int
        /// 正在生效的条数里来自外部导入词库的（不含内置附加词库）；旧核心没有这一项
        let active_user_entries: Int?
        let next_entries: Int
        let compose_error: String
    }

    struct Entry: Decodable, Identifiable, Equatable {
        let word: String
        let reading: String
        let source: String
        let low: Bool
        let flags: String
        var id: String { word + "\t" + reading }
    }

    struct Weights: Decodable, Equatable {
        let supplement: Int
        let common: Int
    }

    struct Preview: Decodable, Equatable {
        let token: String
        let name: String
        let format: String
        let bad_lines: Int
        let dup_in_file: Int
        let counts: Counts
        let weights: Weights
        let samples: [Entry]
    }

    /// 名录（dicts.json）里的附加词库：和安卓共用一份，按需下载，可以关掉
    struct Addon: Decodable, Identifiable, Equatable {
        let id: String
        let title: String
        let source: String
        let license: String
        let url: String
        let sha256: String
        let size: Int
        let weight: String   // uniform：统一按补充档；preserve：保留文件里的权重
    }

    private struct Catalog: Decodable {
        let addons: [Addon]
    }

    private struct ListResult: Decodable {
        let dicts: [Dict]
        let build: Build
    }

    private struct EntriesResult: Decodable {
        let entries: [Entry]
        let matched: Int
    }

    private struct ErrorResult: Decodable {
        let error: String
    }

    @Published private(set) var dicts: [Dict] = []
    @Published private(set) var build: Build?
    @Published private(set) var preview: Preview?
    @Published private(set) var previewFileName = ""
    /// 正在校对读音的词库与当前页
    @Published private(set) var reviewing: Dict?
    @Published private(set) var reviewEntries: [Entry] = []
    @Published private(set) var reviewMatched = 0
    private var reviewEdited = false
    @Published private(set) var busy = false
    @Published private(set) var error: String?
    @Published private(set) var downloading: Set<String> = []
    /// 内置附加词库下载、导入出错时的提示，显示在内置词库分组下
    @Published private(set) var addonError: String?

    let addons: [Addon]

    let userDataDir: URL
    let sharedDataDir: URL?
    /// 自检时关掉：部署通知是全局的，会让正在运行的输入法重新部署
    var notifiesInputMethod = true
    private var pollTask: Task<Void, Never>?

    init(userDataDir: URL, sharedDataDir: URL? = DictStore.locateSharedData()) {
        self.userDataDir = userDataDir
        self.sharedDataDir = sharedDataDir
        addons = Self.loadAddons()
        refresh()
    }

    /// 设置 App 在 Suzu.app/Contents/Helpers/ 里，内置方案在 Suzu.app/Contents/SharedSupport/。
    /// 单独运行（开发时）就找已安装的 Suzu.app。
    nonisolated static func locateSharedData() -> URL? {
        let fm = FileManager.default
        var candidates: [URL] = [
            Bundle.main.bundleURL.deletingLastPathComponent().deletingLastPathComponent()
                .appendingPathComponent("SharedSupport", isDirectory: true),
        ]
        for base in [fm.homeDirectoryForCurrentUser.appendingPathComponent("Library/Input Methods"),
                     URL(fileURLWithPath: "/Library/Input Methods")] {
            candidates.append(base.appendingPathComponent("Suzu.app/Contents/SharedSupport", isDirectory: true))
        }
        return candidates.first { fm.fileExists(atPath: $0.appendingPathComponent("cn_dicts").path) }
    }

    nonisolated static func loadAddons(from bundle: Bundle = .main) -> [Addon] {
        guard let url = bundle.url(forResource: "dicts", withExtension: "json"),
              let data = try? Data(contentsOf: url),
              let catalog = try? JSONDecoder().decode(Catalog.self, from: data) else { return [] }
        return catalog.addons
    }

    var isBuilding: Bool { build?.state == "building" }

    /// 用户自己导入的词库（不含内置附加词库）
    var imported: [Dict] {
        let ids = Set(addons.map(\.id))
        return dicts.filter { !ids.contains($0.id) }
    }

    /// 已下载的内置附加词库
    func installed(_ addon: Addon) -> Dict? { dicts.first { $0.id == addon.id } }

    /// 打开：没下载过就先下载、校验，再按名录的权重规则导入；关掉只改启用状态，文件留着
    func setAddonEnabled(_ addon: Addon, _ on: Bool) {
        if let dict = installed(addon) {
            setEnabled(dict, on)
            return
        }
        guard on, !downloading.contains(addon.id) else { return }
        guard let shared = sharedDataDir?.path else {
            addonError = String(localized: "找不到 Suzu 内置词库，请先安装 Suzu 输入法。")
            return
        }
        downloading.insert(addon.id)
        addonError = nil
        let user = userDataDir.path
        Task {
            defer { downloading.remove(addon.id) }
            do {
                let file = try await Self.download(addon)
                defer { try? FileManager.default.removeItem(at: file.deletingLastPathComponent()) }
                let (status, json) = await Task.detached {
                    Self.runPreview(user: user, shared: shared, path: file.path)
                }.value
                guard status == SUZU_OK, let p: Preview = Self.decode(json) else {
                    addonError = Self.failure(status, json, fallback: String(localized: "无法读取下载的词库"))
                    return
                }
                let opts = Self.json(["id": addon.id, "name": addon.title, "enabled": true,
                                      "mode": addon.weight == "preserve" ? "source" : "supplement"])
                _ = mutate { u, out in
                    shared.withCString { s in p.token.withCString { t in opts.withCString { o in
                        suzu_dicts_commit_json(u, s, t, o, &out)
                    } } }
                }
            } catch {
                addonError = String(localized: "下载\(addon.title)失败：\(error.localizedDescription)")
            }
        }
    }

    enum DownloadFailure: LocalizedError {
        case integrity
        var errorDescription: String? { String(localized: "下载的文件不完整，请重试") }
    }

    /// 下载到临时目录并核对大小和 SHA-256，返回文件路径（调用方删掉所在目录）
    nonisolated static func download(_ addon: Addon) async throws -> URL {
        guard let url = URL(string: addon.url) else { throw DownloadFailure.integrity }
        let (tmp, response) = try await ReleaseMirror.download(from: url, mirror: ReleaseMirror.blobURL(sha256: addon.sha256))
        if let http = response as? HTTPURLResponse, !(200..<300).contains(http.statusCode) {
            try? FileManager.default.removeItem(at: tmp)
            throw URLError(.badServerResponse)
        }
        let dir = FileManager.default.temporaryDirectory.appendingPathComponent("suzu-dict-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        let file = dir.appendingPathComponent("\(addon.id).dict.yaml")
        try FileManager.default.moveItem(at: tmp, to: file)
        let data = try Data(contentsOf: file)
        let digest = SHA256.hash(data: data).map { String(format: "%02x", $0) }.joined()
        guard data.count == addon.size, digest == addon.sha256.lowercased() else {
            try? FileManager.default.removeItem(at: dir)
            throw DownloadFailure.integrity
        }
        return file
    }

    /// 编译中或出错时状态行要突出显示
    var buildNeedsAttention: Bool {
        guard let build else { return false }
        return !build.compose_error.isEmpty || build.state == "building" || (build.state == "waiting" && build.last == "failed")
    }

    /// 构建状态的一句话说明；没有启用任何附加或外部词库时不显示
    var buildSummary: String? {
        guard let build else { return nil }
        if let msg = Self.describe(build.compose_error), !build.compose_error.isEmpty {
            return String(localized: "合并词库失败：\(msg)")
        }
        switch build.state {
        case "building":
            return String(localized: "输入法正在编译词库…")
        case "waiting":
            if build.last == "failed" {
                let reason = Self.describe(build.message) ?? build.message
                return String(localized: "编译失败（\(reason)），仍在使用原有词库。")
            }
            return String(localized: "已保存，切换到 Suzu 输入时生效。")
        default:
            // 没有启用任何附加或外部词库时不显示状态
            // 只统计外部导入的词库，内置附加词库不算；没有外部词条时不显示
            let entries = build.active_user_entries ?? build.active_entries
            guard entries > 0 else { return nil }
            return String(localized: "词库已生效 · 有效附加词条 \(entries.formatted()) 条")
        }
    }

    // MARK: - 主词库更新

    /// 主词库的状态：内置的那份，或者盖住它的下载版本
    struct PackStatus: Decodable, Equatable {
        let pack: String
        let commit: String
        let bundled_commit: String
        let downloaded: Bool
    }

    /// 在线名录里的词库包；名录由 rime-suzu 的同步任务在上游有新提交时更新
    struct RemotePack: Decodable, Equatable {
        let id: String
        let repo: String
        let commit: String
        let url: String
        let sha256: String
        let size: Int
    }

    private struct RemoteCatalog: Decodable {
        let packs: [RemotePack]
    }

    enum PackPhase: Equatable {
        case idle, checking, upToDate, downloading, installing
    }

    nonisolated static let catalogURL = URL(string: "https://raw.githubusercontent.com/1zumiii/suzu-ime/main/dicts.json")!

    @Published private(set) var packStatus: PackStatus?
    /// 名录里有比正在用的更新的版本时不为空
    @Published private(set) var packUpdate: RemotePack?
    @Published private(set) var packPhase: PackPhase = .idle
    @Published private(set) var packError: String?

    var packBusy: Bool { [.checking, .downloading, .installing].contains(packPhase) }

    func refreshPackStatus() {
        guard let shared = sharedDataDir?.path else { return }
        let (status, json) = Self.raw { out in
            userDataDir.path.withCString { u in shared.withCString { s in suzu_dict_pack_status_json(u, s, &out) } }
        }
        if status == SUZU_OK, let value: PackStatus = Self.decode(json) { packStatus = value }
    }

    /// 每次打开词库页静默查一次；点“检查更新”时出错或已是最新都要告诉用户
    func checkPackUpdate(quiet: Bool) {
        guard !packBusy, let current = packStatus, !current.pack.isEmpty else { return }
        packPhase = .checking
        packError = nil
        Task {
            do {
                var update: RemotePack?
                if let remote = try await Self.fetchRemotePack(id: current.pack),
                   try await Self.isNewer(remote, than: current.commit) {
                    update = remote
                }
                packUpdate = update
                packPhase = packUpdate == nil && !quiet ? .upToDate : .idle
            } catch {
                packPhase = .idle
                if !quiet { packError = String(localized: "检查更新失败：\(error.localizedDescription)") }
            }
        }
    }

    nonisolated static func fetchRemotePack(id: String) async throws -> RemotePack? {
        // raw.githubusercontent.com 由 CDN 缓存 5 分钟；带上时间参数取最新的名录，避免同步刚完成时还拿到旧版本
        var parts = URLComponents(url: catalogURL, resolvingAgainstBaseURL: false)!
        parts.queryItems = [URLQueryItem(name: "t", value: String(Int(Date().timeIntervalSince1970)))]
        // 按应用级资源线路排序做延迟竞速；读到的不是有效名录（拦截页等）算失败
        let urls = NetworkRoutes.shared.orderedResourceURLs(github: parts.url!, mirror: ReleaseMirror.catalogURL("dicts.json"))
        let data = try await ReleaseMirror.hedged(urls.map { url in
            { @Sendable in
                let data = try await ReleaseMirror.fetchSmall(url)
                guard data.count < 256 * 1024 else { throw URLError(.cannotParseResponse) }
                _ = try JSONDecoder().decode(RemoteCatalog.self, from: data)
                return data
            }
        })
        let catalog = try JSONDecoder().decode(RemoteCatalog.self, from: data)
        let hex = { (s: String, n: Int) in s.utf8.count == n && s.utf8.allSatisfy { (48...57).contains($0) || (97...102).contains($0) } }
        return catalog.packs.first {
            $0.id == id && hex($0.commit, 40) && hex($0.sha256.lowercased(), 64) && githubSlug($0.repo) != nil
                && $0.url.hasPrefix("https://github.com/1zumiii/") && (1_048_576...512_000_000).contains($0.size)
        }
    }

    /// 上游仓库 https://github.com/<owner>/<repo>.git 的 owner/repo
    nonisolated static func githubSlug(_ repo: String) -> String? {
        let prefix = "https://github.com/", suffix = ".git"
        guard repo.hasPrefix(prefix), repo.hasSuffix(suffix) else { return nil }
        let slug = String(repo.dropFirst(prefix.count).dropLast(suffix.count))
        let parts = slug.split(separator: "/", omittingEmptySubsequences: false)
        let ok = parts.count == 2 && parts.allSatisfy { !$0.isEmpty && $0.allSatisfy { $0.isLetter || $0.isNumber || "-_.".contains($0) } && $0 != ".." }
        return ok ? slug : nil
    }

    /// 名录里的提交是否比正在用的新。名录和本机谁先谁后都可能（同步刚完成、本机装的是开发构建），
    /// 只比较是否相同会把旧版本当更新装回去。这里按上游仓库里两个提交的提交时间判断，查不到就当不是更新
    nonisolated static func isNewer(_ remote: RemotePack, than local: String) async throws -> Bool {
        guard remote.commit != local, let slug = githubSlug(remote.repo) else { return false }
        async let remoteDate = commitDate(slug: slug, sha: remote.commit)
        async let localDate = commitDate(slug: slug, sha: local)
        return try await remoteDate > localDate
    }

    /// 提交时间（ISO 8601，UTC，可以按字符串比较）。用提交列表接口，响应里不带改动内容
    nonisolated static func commitDate(slug: String, sha: String) async throws -> String {
        struct Item: Decodable {
            struct Commit: Decodable {
                struct Person: Decodable { let date: String }
                let committer: Person
            }
            let sha: String
            let commit: Commit
        }
        var request = URLRequest(url: URL(string: "https://api.github.com/repos/\(slug)/commits?sha=\(sha)&per_page=1")!,
                                 cachePolicy: .reloadIgnoringLocalCacheData, timeoutInterval: 15)
        request.setValue("application/vnd.github+json", forHTTPHeaderField: "Accept")
        let github = request
        // 按应用级资源线路策略在 GitHub API 与镜像之间延迟竞速
        return try await ReleaseMirror.hedgedResource(
            github: {
                let (data, response) = try await URLSession.shared.data(for: github)
                if let http = response as? HTTPURLResponse, !(200..<300).contains(http.statusCode) {
                    throw URLError(.badServerResponse)
                }
                guard let item = try JSONDecoder().decode([Item].self, from: data).first, item.sha == sha,
                      item.commit.committer.date.hasSuffix("Z") else { throw URLError(.cannotParseResponse) }
                return item.commit.committer.date
            },
            mirror: { try await ReleaseMirror.commitDate(sha: sha) }
        )
    }

    /// 下载、校验、解压，由核心换进用户目录，再请输入法部署（重新编译词库）
    func updatePack() {
        guard let offered = packUpdate, let current = packStatus, !packBusy, let shared = sharedDataDir?.path else { return }
        packPhase = .downloading
        packError = nil
        let user = userDataDir
        Task {
            let staging = user.appendingPathComponent(".dict-pack-\(UUID().uuidString)", isDirectory: true)
            defer { try? FileManager.default.removeItem(at: staging) }
            do {
                // 页面开着期间名录可能变了：下载前再读一次，以最新名录为准，和正在用的相同就不装
                guard let remote = try await Self.fetchRemotePack(id: offered.id),
                      try await Self.isNewer(remote, than: current.commit) else {
                    packUpdate = nil
                    packPhase = .upToDate
                    return
                }
                let dir = try await Self.downloadPack(remote, into: staging)
                packPhase = .installing
                let (status, json) = await Task.detached {
                    Self.raw { out in
                        user.path.withCString { u in shared.withCString { s in dir.path.withCString { d in
                            suzu_dict_pack_install_json(u, s, d, &out)
                        } } }
                    }
                }.value
                packPhase = .idle
                guard status == SUZU_OK, let value: PackStatus = Self.decode(json) else {
                    packError = Self.failure(status, json, fallback: String(localized: "更新白霜词库失败"))
                    return
                }
                packStatus = value
                packUpdate = nil
                refresh()
                if notifiesInputMethod {
                    SettingsBridge.notifyDeploy()
                    watchBuild()
                }
            } catch {
                packPhase = .idle
                packError = String(localized: "更新白霜词库失败：\(error.localizedDescription)")
            }
        }
    }

    /// 下载到 staging 并核对大小和 SHA-256，解压到 staging/pack，返回解压目录
    nonisolated static func downloadPack(_ remote: RemotePack, into staging: URL) async throws -> URL {
        guard let url = URL(string: remote.url) else { throw DownloadFailure.integrity }
        let fm = FileManager.default
        try fm.createDirectory(at: staging, withIntermediateDirectories: true)
        let (tmp, response) = try await ReleaseMirror.download(from: url, mirror: ReleaseMirror.blobURL(sha256: remote.sha256))
        if let http = response as? HTTPURLResponse, !(200..<300).contains(http.statusCode) {
            try? fm.removeItem(at: tmp)
            throw URLError(.badServerResponse)
        }
        let zip = staging.appendingPathComponent("pack.zip")
        try fm.moveItem(at: tmp, to: zip)
        let data = try Data(contentsOf: zip)
        let digest = SHA256.hash(data: data).map { String(format: "%02x", $0) }.joined()
        guard data.count == remote.size, digest == remote.sha256.lowercased() else { throw DownloadFailure.integrity }
        let dir = staging.appendingPathComponent("pack", isDirectory: true)
        let process = Process()
        process.executableURL = URL(fileURLWithPath: "/usr/bin/ditto")
        process.arguments = ["-x", "-k", zip.path, dir.path]
        try process.run()
        process.waitUntilExit()
        guard process.terminationStatus == 0 else { throw DownloadFailure.integrity }
        try? fm.removeItem(at: zip)
        return dir
    }

    func refresh() {
        guard let result: ListResult = call({ suzu_dicts_list_json($0, &$1) }) else { return }
        dicts = result.dicts.reversed()
        build = result.build
    }

    // MARK: - 导入

    func previewFile(_ url: URL) {
        guard let shared = sharedDataDir?.path else {
            error = String(localized: "找不到 Suzu 内置词库，请先安装 Suzu 输入法。")
            return
        }
        let user = userDataDir.path
        let path = url.path
        busy = true
        error = nil
        previewFileName = url.lastPathComponent
        Task {
            let result = await Task.detached { Self.runPreview(user: user, shared: shared, path: path) }.value
            busy = false
            applyPreview(result)
        }
    }

    /// 解析文件，大词库要一两秒，界面上放在后台线程跑
    nonisolated static func runPreview(user: String, shared: String, path: String) -> (SuzuStatus, String) {
        raw { out in
            user.withCString { u in shared.withCString { s in path.withCString { p in
                suzu_dicts_preview_json(u, s, p, &out)
            } } }
        }
    }

    func applyPreview(_ result: (SuzuStatus, String)) {
        let (status, json) = result
        if status == SUZU_OK, let p: Preview = Self.decode(json) {
            preview = p
        } else {
            error = Self.failure(status, json, fallback: String(localized: "无法读取这个文件"))
        }
    }

    func cancelPreview() {
        preview = nil
    }

    /// 读音处理：skip 跳过待确认词条；include 按推断读音全部导入；review 先跳过，导入后打开校对
    func commitPreview(name: String, mode: String, pending: String) {
        guard let preview, let shared = sharedDataDir?.path else { return }
        let opts = Self.json(["name": name, "mode": mode, "enabled": true,
                              "pending": pending == "include" ? "include" : "skip"])
        let token = preview.token
        var newID: String?
        let ok: Bool = mutate { user, out in
            let st = shared.withCString { s in token.withCString { t in opts.withCString { o in
                suzu_dicts_commit_json(user, s, t, o, &out)
            } } }
            if st == SUZU_OK, let out, let r: CommitResult = Self.decode(String(cString: out)) { newID = r.dict.id }
            return st
        }
        guard ok else { return }
        cancelPreview()
        if pending == "review", let id = newID, let dict = dicts.first(where: { $0.id == id }) { startReview(dict) }
    }

    private struct CommitResult: Decodable { let dict: Dict }

    // MARK: - 读音校对（导入后在词库列表里按需处理）

    static let reviewPage = 100

    func startReview(_ dict: Dict) {
        reviewing = dict
        reviewEdited = false
        loadReview(query: "", append: false)
    }

    func loadReview(query: String, append: Bool) {
        guard let dict = reviewing else { return }
        let offset = append ? reviewEntries.count : 0
        let q = query.trimmingCharacters(in: .whitespaces)
        guard let result: EntriesResult = call({ user, out in
            dict.id.withCString { s in q.withCString { qc in
                suzu_dicts_entries_json(user, s, "low", qc, Int32(offset), Int32(Self.reviewPage), &out)
            } }
        }) else { return }
        reviewEntries = append ? reviewEntries + result.entries : result.entries
        reviewMatched = result.matched
    }

    /// 关掉校对窗口：改过读音就合并一次并请输入法部署
    func finishReview() {
        guard let dict = reviewing else { return }
        reviewing = nil
        reviewEntries = []
        reviewMatched = 0
        if reviewEdited { update(dict, [:]) } else { refresh() }
    }

    /// 剩下的待确认词条全部按推断读音导入
    func acceptAllPending(_ dict: Dict) {
        reviewing = nil
        reviewEntries = []
        update(dict, ["pending": "include"])
    }

    /// 修正一条待确认的读音。返回是否成功；不成功时 error 说明原因
    @discardableResult
    func setReading(_ entry: Entry, to reading: String) -> Bool {
        guard let dict = reviewing, let shared = sharedDataDir?.path else { return false }
        let scope = dict.id
        let (status, json) = Self.raw { out in
            userDataDir.path.withCString { u in shared.withCString { s in scope.withCString { sc in
                entry.word.withCString { w in entry.reading.withCString { o in reading.withCString { n in
                    suzu_dicts_set_reading_json(u, s, sc, w, o, n, &out)
                } } }
            } } }
        }
        guard status == SUZU_OK else {
            error = Self.failure(status, json, fallback: String(localized: "读音修改失败"))
            return false
        }
        error = nil
        reviewEdited = true
        reviewEntries.removeAll { $0.id == entry.id }
        reviewMatched = max(0, reviewMatched - 1)
        return true
    }

    // MARK: - 管理

    func setEnabled(_ dict: Dict, _ enabled: Bool) { update(dict, ["enabled": enabled]) }
    func setMode(_ dict: Dict, _ mode: String) { update(dict, ["mode": mode]) }
    func rename(_ dict: Dict, _ name: String) { update(dict, ["name": name]) }
    func delete(_ dict: Dict) { update(dict, ["delete": true]) }

    func update(_ dict: Dict, _ changes: [String: Any]) {
        guard let shared = sharedDataDir?.path else { return }
        let body = Self.json(changes)
        _ = mutate { user, out in
            shared.withCString { s in dict.id.withCString { i in body.withCString { b in
                suzu_dicts_update_json(user, s, i, b, &out)
            } } }
        }
    }

    /// 修改类调用：成功后刷新列表、请输入法部署，并跟踪构建结果
    private func mutate(_ body: (UnsafePointer<CChar>, inout UnsafeMutablePointer<CChar>?) -> SuzuStatus) -> Bool {
        let (status, json) = Self.raw { out in userDataDir.path.withCString { body($0, &out) } }
        guard status == SUZU_OK else {
            error = Self.failure(status, json, fallback: String(localized: "操作失败"))
            refresh()
            return false
        }
        error = nil
        refresh()
        if notifiesInputMethod {
            SettingsBridge.notifyDeploy()
            watchBuild()
        }
        return true
    }

    /// 部署和验证在输入法进程里做，这边隔一秒读一次状态，最多三分钟
    private func watchBuild() {
        pollTask?.cancel()
        pollTask = Task { [weak self] in
            for _ in 0..<180 {
                try? await Task.sleep(for: .seconds(1))
                guard let self, !Task.isCancelled else { return }
                self.refresh()
                if self.build?.state == "ok" || (self.build?.state == "waiting" && self.build?.last == "failed") { return }
            }
        }
    }

    // MARK: - 与核心的接口

    private func call<T: Decodable>(_ body: (UnsafePointer<CChar>, inout UnsafeMutablePointer<CChar>?) -> SuzuStatus) -> T? {
        try? FileManager.default.createDirectory(at: userDataDir, withIntermediateDirectories: true)
        let (status, json) = Self.raw { out in userDataDir.path.withCString { body($0, &out) } }
        guard status == SUZU_OK, let value: T = Self.decode(json) else {
            error = Self.failure(status, json, fallback: String(localized: "读取词库状态失败"))
            return nil
        }
        return value
    }

    nonisolated static func raw(_ body: (inout UnsafeMutablePointer<CChar>?) -> SuzuStatus) -> (SuzuStatus, String) {
        var out: UnsafeMutablePointer<CChar>?
        let status = body(&out)
        defer { if let out { suzu_string_free(out) } }
        return (status, out.map { String(cString: $0) } ?? "")
    }

    nonisolated private static func decode<T: Decodable>(_ json: String) -> T? {
        try? JSONDecoder().decode(T.self, from: Data(json.utf8))
    }

    nonisolated private static func json(_ object: [String: Any]) -> String {
        let data = (try? JSONSerialization.data(withJSONObject: object, options: [.sortedKeys])) ?? Data("{}".utf8)
        return String(decoding: data, as: UTF8.self)
    }

    private static func failure(_ status: SuzuStatus, _ json: String, fallback: String) -> String {
        if let e: ErrorResult = decode(json), let text = describe(e.error) { return text }
        if status == SUZU_E_NOT_FOUND { return String(localized: "\(fallback)：文件不存在") }
        return String(localized: "\(fallback)（错误码 \(status.rawValue)）")
    }

    /// 核心返回的原因代码转成界面文字
    static func describe(_ code: String) -> String? {
        switch code {
        case "": return nil
        case "file_too_large": return String(localized: "文件太大")
        case "too_many_entries": return String(localized: "词条太多")
        case "no_entries": return String(localized: "文件里没有找到词条")
        case "unsupported_encoding": return String(localized: "文件编码无法识别，请存成 UTF-8")
        case "unsupported_columns": return String(localized: "这个 Rime 词库的列格式不支持")
        case "yaml_without_body": return String(localized: "Rime 词库缺少词条正文")
        case "scel_truncated", "scel_bad_header", "scel_no_pinyin": return String(localized: "搜狗词库文件已损坏或格式不对")
        case "main_dict_missing", "main_dict_empty": return String(localized: "找不到 Suzu 内置词库")
        case "invalid_reading": return String(localized: "读音里有不认识的音节")
        case "write_failed": return String(localized: "写入用户目录失败")
        case "table_missing", "table_empty", "table_unreadable", "table_stale", "table_bad_header":
            return String(localized: "词库编译失败")
        case "lookup_failed": return String(localized: "编译后查不到词")
        case "schema_failed", "session_failed": return String(localized: "输入方案加载失败")
        case "maintenance_timeout": return String(localized: "编译超时")
        case "pack_content_mismatch", "pack_missing_files": return String(localized: "下载的词库包内容不完整或不对")
        case "pack_not_bundled": return String(localized: "这个词库包和内置主词库不是同一个")
        default: return code
        }
    }

    static func sourceLabel(_ source: String) -> String {
        switch source {
        case "file": return String(localized: "原有读音")
        case "word": return String(localized: "内置词库")
        case "user": return String(localized: "手动修正")
        case "none": return String(localized: "无读音")
        default: return String(localized: "自动推断")
        }
    }

    static func formatLabel(_ format: String) -> String {
        switch format {
        case "rime_yaml": return String(localized: "Rime 词库")
        case "scel": return String(localized: "搜狗词库")
        case "txt": return String(localized: "文本词表")
        default: return format
        }
    }
}
