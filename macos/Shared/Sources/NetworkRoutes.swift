import Foundation

// MARK: - 应用级站点与 CDN 线路探测及路由

/// Suzu 外部资源涉及的五个站点/镜像节点
enum RouteEndpoint: String, CaseIterable, Codable, Identifiable, Sendable {
    case github
    case cloudflare
    case edgeone
    case huggingface
    case hfMirror

    var id: String { rawValue }

    var displayName: String {
        switch self {
        case .github: return "GitHub"
        case .cloudflare: return String(localized: "Cloudflare 镜像")
        case .edgeone: return String(localized: "EdgeOne 镜像")
        case .huggingface: return "Hugging Face"
        case .hfMirror: return "HF-Mirror"
        }
    }

    var host: String {
        switch self {
        case .github: return "github.com"
        case .cloudflare: return "download.suzu-ime.com"
        case .edgeone: return "mirror.suzu-ime.com"
        case .huggingface: return "huggingface.co"
        case .hfMirror: return "hf-mirror.com"
        }
    }

    /// 轻量探测地址（HEAD，不拉正文，不消耗 GitHub API 限额）
    var probeURL: URL {
        switch self {
        case .github: return URL(string: "https://github.com/1zumiii/suzu-ime/releases/latest")!
        case .cloudflare: return URL(string: "https://download.suzu-ime.com/latest.json")!
        case .edgeone: return URL(string: "https://mirror.suzu-ime.com/latest.json")!
        case .huggingface: return URL(string: "https://huggingface.co/")!
        case .hfMirror: return URL(string: "https://hf-mirror.com/")!
        }
    }
}

/// 资源与更新线路偏好（软件更新、词库、语法模型、在线画廊等）
enum ResourceRoutePreference: String, CaseIterable, Codable, Identifiable, Sendable {
    case auto
    case github
    case cloudflare
    case edgeone

    var id: String { rawValue }

    var title: String {
        switch self {
        case .auto: return String(localized: "自动")
        case .github: return "GitHub"
        case .cloudflare: return String(localized: "Cloudflare 镜像")
        case .edgeone: return String(localized: "EdgeOne 镜像")
        }
    }
}

/// 模型下载线路偏好（通用模型、Pleroma 模型）
enum ModelRoutePreference: String, CaseIterable, Codable, Identifiable, Sendable {
    case auto
    case huggingface
    case hfMirror
    case cloudflare
    case edgeone

    var id: String { rawValue }

    var title: String {
        switch self {
        case .auto: return String(localized: "自动")
        case .huggingface: return "Hugging Face"
        case .hfMirror: return "HF-Mirror"
        case .cloudflare: return String(localized: "Cloudflare 镜像")
        case .edgeone: return String(localized: "EdgeOne 镜像")
        }
    }
}

enum RouteProbeStatus: Equatable, Sendable {
    case unknown
    case probing
    case reachable(latencyMs: Int)
    case unreachable

    var isReachable: Bool {
        if case .reachable = self { return true }
        return false
    }

    var latencyMs: Int? {
        if case .reachable(let ms) = self { return ms }
        return nil
    }
}

struct NetworkRouteConfig: Codable, Equatable, Sendable {
    var resourceRoute: ResourceRoutePreference = .auto
    var modelRoute: ModelRoutePreference = .auto

    static let fileName = "network_routes.json"

    static func load(from userDataDir: URL) -> NetworkRouteConfig {
        let url = userDataDir.appendingPathComponent(fileName)
        guard let data = try? Data(contentsOf: url),
              let decoded = try? JSONDecoder().decode(NetworkRouteConfig.self, from: data) else {
            return NetworkRouteConfig()
        }
        return decoded
    }

    func save(to userDataDir: URL) {
        try? FileManager.default.createDirectory(at: userDataDir, withIntermediateDirectories: true)
        let url = userDataDir.appendingPathComponent(Self.fileName)
        let tmp = url.appendingPathExtension("tmp")
        let encoder = JSONEncoder()
        encoder.outputFormatting = [.prettyPrinted, .sortedKeys]
        guard let data = try? encoder.encode(self) else { return }
        do {
            try data.write(to: tmp, options: .atomic)
            _ = try FileManager.default.replaceItemAt(url, withItemAt: tmp)
        } catch {
            try? FileManager.default.removeItem(at: tmp)
        }
    }
}

struct NetworkRouteSnapshot: Equatable, Sendable {
    var config: NetworkRouteConfig = NetworkRouteConfig()
    var statuses: [RouteEndpoint: RouteProbeStatus] = Dictionary(
        uniqueKeysWithValues: RouteEndpoint.allCases.map { ($0, .unknown) }
    )
    var lastProbedAt: Date?
    var isProbing: Bool = false

    func status(of endpoint: RouteEndpoint) -> RouteProbeStatus {
        statuses[endpoint] ?? .unknown
    }

    /// 两个 Suzu 镜像节点（Cloudflare / EdgeOne）的先后顺序。
    /// 手动偏好优先；否则按探测连通性与延迟排序（默认 Cloudflare 在前）。
    func orderedMirrorEndpoints(prefer preferred: RouteEndpoint? = nil) -> [RouteEndpoint] {
        let manual: RouteEndpoint? = preferred ?? {
            switch config.resourceRoute {
            case .edgeone: return .edgeone
            case .cloudflare: return .cloudflare
            default: return nil
            }
        }()
        if manual == .edgeone { return [.edgeone, .cloudflare] }
        if manual == .cloudflare { return [.cloudflare, .edgeone] }
        let cf = status(of: .cloudflare)
        let eo = status(of: .edgeone)
        switch (cf, eo) {
        case (.unreachable, .reachable):
            return [.edgeone, .cloudflare]
        case (.reachable(let cfMs), .reachable(let eoMs)) where eoMs + 40 < cfMs:
            return [.edgeone, .cloudflare]
        default:
            return [.cloudflare, .edgeone]
        }
    }

    /// 资源与更新（GitHub / Cloudflare / EdgeOne）的有序尝试队列。
    /// 手动选定线路或自动探测发现 GitHub 不可用时，镜像排最前，其余线路保留在后作兜底。
    func orderedResourceEndpoints() -> [RouteEndpoint] {
        switch config.resourceRoute {
        case .github:
            return [.github] + orderedMirrorEndpoints()
        case .cloudflare:
            return [.cloudflare, .edgeone, .github]
        case .edgeone:
            return [.edgeone, .cloudflare, .github]
        case .auto:
            let mirrors = orderedMirrorEndpoints()
            let gh = status(of: .github)
            if gh == .unreachable, mirrors.contains(where: { status(of: $0).isReachable }) {
                return mirrors + [.github]
            }
            return [.github] + mirrors
        }
    }

    /// 模型下载（Hugging Face / HF-Mirror / Cloudflare / EdgeOne）的有序尝试队列。
    /// 自动模式下：Hugging Face 通则优先直连；不通则优先 HF-Mirror，再按可用 Suzu 镜像兜底。
    func orderedModelEndpoints() -> [RouteEndpoint] {
        let mirrors = orderedMirrorEndpoints()
        switch config.modelRoute {
        case .huggingface:
            return [.huggingface, .hfMirror] + mirrors
        case .hfMirror:
            return [.hfMirror] + mirrors + [.huggingface]
        case .cloudflare:
            return [.cloudflare, .edgeone, .hfMirror, .huggingface]
        case .edgeone:
            return [.edgeone, .cloudflare, .hfMirror, .huggingface]
        case .auto:
            let hf = status(of: .huggingface)
            let hfm = status(of: .hfMirror)
            if hf == .unreachable {
                if hfm == .unreachable {
                    let reachableMirrors = mirrors.filter { status(of: $0).isReachable }
                    if !reachableMirrors.isEmpty {
                        return mirrors + [.hfMirror, .huggingface]
                    }
                }
                return [.hfMirror] + mirrors + [.huggingface]
            }
            // HF 可用或尚未探测：保持 HF -> HF-Mirror -> 镜像，避免直连可用时额外消耗镜像带宽
            if case .unreachable = hfm {
                return [.huggingface] + mirrors + [.hfMirror]
            }
            return [.huggingface, .hfMirror] + mirrors
        }
    }

    /// 自动模式下当前生效的首选资源节点（供诊断页显示）
    var effectiveResourceEndpoint: RouteEndpoint {
        orderedResourceEndpoints().first ?? .github
    }

    /// 自动模式下当前生效的首选模型节点（供诊断页显示）
    var effectiveModelEndpoint: RouteEndpoint {
        orderedModelEndpoints().first ?? .huggingface
    }

    /// 当前资源请求是否应直接优先走镜像（而非先打 GitHub）
    var prefersMirrorForResources: Bool {
        effectiveResourceEndpoint != .github
    }
}

/// 应用级网络线路状态中心（线程安全，供所有下载/更新模块和设置界面共用）
final class NetworkRoutes: @unchecked Sendable {
    static let shared = NetworkRoutes()
    static let changedNotification = Notification.Name("Suzu.networkRoutesChanged")

    private let lock = NSLock()
    private var _snapshot = NetworkRouteSnapshot()
    private var userDataDir: URL?
    private var probeTask: Task<Void, Never>?

    var snapshot: NetworkRouteSnapshot {
        lock.withLock { _snapshot }
    }

    /// 绑定用户数据目录并载入已保存的线路偏好（SuzuSettings 与 SuzuInput 启动时调用）
    func bind(userDataDir: URL) {
        let loaded = NetworkRouteConfig.load(from: userDataDir)
        lock.withLock {
            self.userDataDir = userDataDir
            _snapshot.config = loaded
        }
        postChanged()
    }

    func setResourceRoute(_ pref: ResourceRoutePreference) {
        let dir: URL?
        let cfg: NetworkRouteConfig
        (dir, cfg) = lock.withLock {
            _snapshot.config.resourceRoute = pref
            return (userDataDir, _snapshot.config)
        }
        if let dir { cfg.save(to: dir) }
        postChanged()
    }

    func setModelRoute(_ pref: ModelRoutePreference) {
        let dir: URL?
        let cfg: NetworkRouteConfig
        (dir, cfg) = lock.withLock {
            _snapshot.config.modelRoute = pref
            return (userDataDir, _snapshot.config)
        }
        if let dir { cfg.save(to: dir) }
        postChanged()
    }

    /// 测试或诊断用：直接写入探测状态快照
    func applyForTesting(config: NetworkRouteConfig? = nil, statuses: [RouteEndpoint: RouteProbeStatus]? = nil) {
        lock.withLock {
            if let config { _snapshot.config = config }
            if let statuses {
                for (k, v) in statuses { _snapshot.statuses[k] = v }
            }
        }
        postChanged()
    }

    func resetForTesting() {
        lock.withLock {
            userDataDir = nil
            _snapshot = NetworkRouteSnapshot()
        }
        postChanged()
    }

    // MARK: - 路由解析助手

    /// 按当前路由策略排列镜像节点对应的主机顺序（Cloudflare / EdgeOne）
    func orderedMirrorHosts(prefer preferred: RouteEndpoint? = nil) -> [String] {
        snapshot.orderedMirrorEndpoints(prefer: preferred).map(\.host)
    }

    /// 把一个 GitHub URL 和对应的 Suzu 镜像 URL 按当前资源线路策略排好序
    func orderedResourceURLs(github: URL, mirror: URL) -> [URL] {
        let snap = snapshot
        var out: [URL] = []
        for endpoint in snap.orderedResourceEndpoints() {
            switch endpoint {
            case .github:
                out.append(github)
            case .cloudflare:
                if let url = Self.mirrorURL(mirror, host: RouteEndpoint.cloudflare.host) { out.append(url) }
            case .edgeone:
                if let url = Self.mirrorURL(mirror, host: RouteEndpoint.edgeone.host) { out.append(url) }
            default:
                break
            }
        }
        return out
    }

    /// 按当前模型下载策略排列模型下载源（Hugging Face / HF-Mirror / Cloudflare / EdgeOne）
    func orderedModelURLs(repo: String, revision: String, remotePath: String, sha256: String) -> [URL] {
        let snap = snapshot
        let blob = ReleaseMirror.blobURL(sha256: sha256)
        var out: [URL] = []
        for endpoint in snap.orderedModelEndpoints() {
            switch endpoint {
            case .huggingface:
                out.append(URL(string: "https://huggingface.co")!.appendingPathComponent("\(repo)/resolve/\(revision)/\(remotePath)"))
            case .hfMirror:
                out.append(URL(string: "https://hf-mirror.com")!.appendingPathComponent("\(repo)/resolve/\(revision)/\(remotePath)"))
            case .cloudflare:
                if let url = Self.mirrorURL(blob, host: RouteEndpoint.cloudflare.host) { out.append(url) }
            case .edgeone:
                if let url = Self.mirrorURL(blob, host: RouteEndpoint.edgeone.host) { out.append(url) }
            default:
                break
            }
        }
        return out
    }

    /// 按当前模型下载策略排列（权重 + 词表）成对源
    func orderedModelPairs(
        repo: String, revision: String, weightsFile: String, vocabFile: String,
        weightsSHA256: String, vocabSHA256: String
    ) -> [(weights: URL, vocab: URL)] {
        let weights = orderedModelURLs(repo: repo, revision: revision, remotePath: weightsFile, sha256: weightsSHA256)
        let vocabs = orderedModelURLs(repo: repo, revision: revision, remotePath: vocabFile, sha256: vocabSHA256)
        return Array(zip(weights, vocabs))
    }

    static func mirrorURL(_ url: URL, host: String) -> URL? {
        guard var components = URLComponents(url: url, resolvingAgainstBaseURL: true) else { return nil }
        components.host = host
        return components.url
    }

    // MARK: - 应用级并发探测

    /// 若本次启动尚未探测（或距上次探测超过 10 分钟），并发探测全部 5 个站点；已有进行中的探测则直接复用
    func probeIfNeeded(maxAge: TimeInterval = 600) async {
        let existing: Task<Void, Never>? = lock.withLock {
            if let task = probeTask { return task }
            if let last = _snapshot.lastProbedAt, Date().timeIntervalSince(last) < maxAge {
                return nil
            }
            return nil
        }
        if let existing {
            await existing.value
            return
        }
        let shouldStart = lock.withLock {
            if probeTask != nil { return false }
            if let last = _snapshot.lastProbedAt, Date().timeIntervalSince(last) < maxAge { return false }
            return true
        }
        if shouldStart {
            await probeAll()
        }
    }

    /// 强制重新并发探测全部 5 个站点；每完成一个节点立即广播更新
    func probeAll(timeout: TimeInterval = 3.5) async {
        let task: Task<Void, Never> = lock.withLock {
            if let existing = probeTask { return existing }
            _snapshot.isProbing = true
            for endpoint in RouteEndpoint.allCases {
                _snapshot.statuses[endpoint] = .probing
            }
            let created = Task.detached(priority: .utility) { [weak self] in
                guard let self else { return }
                await self.runProbes(timeout: timeout)
            }
            probeTask = created
            return created
        }
        postChanged()
        await task.value
    }

    private func runProbes(timeout: TimeInterval) async {
        let config = URLSessionConfiguration.ephemeral
        config.timeoutIntervalForRequest = timeout
        config.timeoutIntervalForResource = timeout
        config.waitsForConnectivity = false
        let delegate = NoRedirectDelegate()
        let session = URLSession(configuration: config, delegate: delegate, delegateQueue: nil)
        defer { session.finishTasksAndInvalidate() }

        await withTaskGroup(of: (RouteEndpoint, RouteProbeStatus).self) { group in
            for endpoint in RouteEndpoint.allCases {
                group.addTask {
                    let result = await Self.probe(endpoint, session: session, timeout: timeout)
                    return (endpoint, result)
                }
            }
            for await (endpoint, status) in group {
                lock.withLock {
                    _snapshot.statuses[endpoint] = status
                }
                postChanged()
            }
        }

        lock.withLock {
            _snapshot.isProbing = false
            _snapshot.lastProbedAt = Date()
            probeTask = nil
        }
        postChanged()
    }

    private static func probe(_ endpoint: RouteEndpoint, session: URLSession, timeout: TimeInterval) async -> RouteProbeStatus {
        var req = URLRequest(url: endpoint.probeURL)
        req.httpMethod = "HEAD"
        req.cachePolicy = .reloadIgnoringLocalCacheData
        req.timeoutInterval = timeout
        req.setValue("Suzu-macOS/\(AppUpdater.currentVersion.description)", forHTTPHeaderField: "User-Agent")
        let start = CFAbsoluteTimeGetCurrent()
        do {
            let (_, response) = try await session.data(for: req)
            guard let http = response as? HTTPURLResponse, (200..<400).contains(http.statusCode) else {
                return .unreachable
            }
            let ms = max(1, Int(((CFAbsoluteTimeGetCurrent() - start) * 1000).rounded()))
            return .reachable(latencyMs: ms)
        } catch {
            return .unreachable
        }
    }

    private func postChanged() {
        NotificationCenter.default.post(name: Self.changedNotification, object: nil)
    }

    private final class NoRedirectDelegate: NSObject, URLSessionTaskDelegate, @unchecked Sendable {
        func urlSession(
            _ session: URLSession,
            task: URLSessionTask,
            willPerformHTTPRedirection response: HTTPURLResponse,
            newRequest request: URLRequest
        ) async -> URLRequest? {
            nil
        }
    }
}
