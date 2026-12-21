import Foundation

/// 下载镜像清单（download.suzu-ime.com/latest.json）的解析
enum MirrorChecks {
    private struct Failure: LocalizedError {
        let detail: String
        var errorDescription: String? { detail }
    }

    private static func check(_ condition: Bool, _ detail: String) throws {
        if !condition { throw Failure(detail: detail) }
    }

    static func run() throws {
        let hex = String(repeating: "c3", count: 32)
        func manifest(_ version: String, _ name: String, _ sha: String = hex) -> Data {
            let macos = #"{"version":"\#(version)","files":{"mirror-macos":{"name":"\#(name)","sha256":"\#(sha)"},"#
            return Data((macos + #""mirror-windows":{"name":"suzu-windows-\#(version)-x64.exe","sha256":"\#(hex)"}}}"#).utf8)
        }
        let release = AppUpdater.mirrorRelease(from: manifest("v2.1.0", "suzu-macos-v2.1.0.pkg", hex.uppercased()))
        try check(release?.version == SemanticVersion(major: 2, minor: 1, patch: 0), "Mirror manifest version")
        try check(release?.assetURL.absoluteString == "https://download.suzu-ime.com/suzu-macos-v2.1.0.pkg", "Mirror asset URL")
        try check(release?.assetSHA256 == hex, "Mirror sha256 lowercased")
        try check(release?.htmlURL.absoluteString == "https://github.com/1zumiii/suzu-ime/releases/tag/Suzu-ime-v2.1.0",
                  "Mirror release page stays on GitHub")
        try check(AppUpdater.mirrorRelease(from: manifest("v2.1.0", "suzu-macos-v2.0.0.pkg")) == nil, "Reject mismatched file name")
        try check(AppUpdater.mirrorRelease(from: manifest("v2.1.0", "../evil.pkg")) == nil, "Reject path in file name")
        try check(AppUpdater.mirrorRelease(from: manifest("v2.1.0", "suzu-macos-v2.1.0.pkg", "abc")) == nil, "Reject bad sha256")
        try check(AppUpdater.mirrorRelease(from: Data("{}".utf8)) == nil, "Reject empty manifest")
        try check(ReleaseMirror.isCancellation(URLError(.cancelled)) && !ReleaseMirror.isCancellation(URLError(.timedOut)),
                  "Cancellation does not switch to the mirror")

        let blob = ReleaseMirror.blobURL(sha256: hex)
        try check(ReleaseMirror.alternates(blob).map(\.absoluteString) == [
            "https://download.suzu-ime.com/blob/\(hex)", "https://mirror.suzu-ime.com/blob/\(hex)",
        ], "Mirror lines: Cloudflare then EdgeOne")
        let github = URL(string: "https://github.com/1zumiii/suzu-ime/releases")!
        try check(ReleaseMirror.alternates(github) == [github], "Non-mirror URLs have no alternates")

        let noted = Data(#"{"version":"v2.1.0","title":"Suzu 2.1","notes":"新功能\n- 镜像","files":{"mirror-macos":{"name":"suzu-macos-v2.1.0.pkg","sha256":"\#(hex)"}}}"#.utf8)
        let withNotes = AppUpdater.mirrorRelease(from: noted)
        try check(withNotes?.notes == "新功能\n- 镜像" && withNotes?.title == "Suzu 2.1", "Mirror manifest carries notes")
        try check(release?.notes == "" && release?.title == "Suzu-ime-v2.1.0", "Old manifest without notes")

        try hedgedChecks()
        try networkRouteChecks()
    }

    /// 应用级线路路由：自动探测结果切换、手动指定优先及兜底、镜像节点排序
    private static func networkRouteChecks() throws {
        defer { NetworkRoutes.shared.resetForTesting() }

        // 自动模式：GitHub 不通时切到可用镜像（Cloudflare 优先；Cloudflare 不通切 EdgeOne）
        var snap = NetworkRouteSnapshot()
        snap.statuses[.github] = .unreachable
        snap.statuses[.cloudflare] = .reachable(latencyMs: 90)
        snap.statuses[.edgeone] = .reachable(latencyMs: 110)
        try check(snap.orderedResourceEndpoints() == [.cloudflare, .edgeone, .github],
                  "Auto route: GitHub down switches to Cloudflare then EdgeOne")
        try check(snap.prefersMirrorForResources, "Auto route: prefers mirror when GitHub is down")

        snap.statuses[.cloudflare] = .unreachable
        try check(snap.orderedResourceEndpoints() == [.edgeone, .cloudflare, .github],
                  "Auto route: Cloudflare down switches to EdgeOne")

        // 自动模式：GitHub 正常时保持 GitHub 优先
        snap.statuses[.github] = .reachable(latencyMs: 120)
        snap.statuses[.cloudflare] = .reachable(latencyMs: 60)
        try check(snap.orderedResourceEndpoints() == [.github, .cloudflare, .edgeone],
                  "Auto route: GitHub reachable keeps GitHub first")
        try check(!snap.prefersMirrorForResources, "Auto route: GitHub first does not prefer mirror")

        // 自动模式：Hugging Face 不通时切 HF-Mirror；两者都不通时切可用 Suzu 镜像
        snap.statuses[.huggingface] = .unreachable
        snap.statuses[.hfMirror] = .reachable(latencyMs: 85)
        try check(snap.orderedModelEndpoints().first == .hfMirror,
                  "Auto model route: HF down switches to HF-Mirror")
        snap.statuses[.hfMirror] = .unreachable
        try check(snap.orderedModelEndpoints().prefix(2) == [.cloudflare, .edgeone],
                  "Auto model route: HF & HF-Mirror down switch to Suzu mirrors")

        // 手动指定：优先所选线路，仍保留其他线路作兜底；ReleaseMirror.alternates 同步生效
        NetworkRoutes.shared.applyForTesting(
            config: NetworkRouteConfig(resourceRoute: .edgeone, modelRoute: .cloudflare),
            statuses: [.github: .reachable(latencyMs: 50), .huggingface: .reachable(latencyMs: 50)]
        )
        let blob = ReleaseMirror.blobURL(sha256: String(repeating: "a1", count: 32))
        try check(ReleaseMirror.alternates(blob).first?.host == "mirror.suzu-ime.com",
                  "Manual EdgeOne route puts EdgeOne first in ReleaseMirror.alternates")
        let modelURLs = NetworkRoutes.shared.orderedModelURLs(
            repo: "IzumiThe3rd/Suzu-UER6-PG200", revision: String(repeating: "0", count: 40),
            remotePath: "suzu.gguf", sha256: String(repeating: "b2", count: 32)
        )
        try check(modelURLs.first?.host == "download.suzu-ime.com" && modelURLs.count == 4,
                  "Manual Cloudflare model route puts Cloudflare first with fallbacks")

        // 打开设置 1 小时节流 + 新版本号热修不受旧版 3 天冷却限制
        let t0 = Date(timeIntervalSince1970: 1_700_000_000)
        var st = UpdateState()
        st.lastCheckedAt = t0
        st.lastNotifiedVersion = "0.3.0"
        st.lastNotifiedAt = t0
        try check(!AppUpdater.shouldAutoCheck(state: st, now: t0.addingTimeInterval(30 * 60), interval: AppUpdater.settingsLaunchCheckInterval),
                  "Skip launch check within 1 hour")
        try check(AppUpdater.shouldAutoCheck(state: st, now: t0.addingTimeInterval(3601), interval: AppUpdater.settingsLaunchCheckInterval),
                  "Due launch check after 1 hour")
        let page = URL(string: "https://github.com/1zumiii/suzu-ime/releases/tag/Suzu-ime-v0.3.1")!
        let hotfix = GitHubReleaseInfo(tagName: "Suzu-ime-v0.3.1", version: SemanticVersion(major: 0, minor: 3, patch: 1),
                                       title: "v0.3.1", notes: "", htmlURL: page, assetName: "suzu-macos-v0.3.1.pkg",
                                       assetURL: page, assetSize: 100, assetSHA256: nil, publishedAt: nil)
        try check(AppUpdater.shouldNotify(release: hotfix, current: SemanticVersion(major: 0, minor: 2, patch: 1),
                                          state: st, now: t0.addingTimeInterval(3600)),
                  "Newer hotfix version bypasses previous version cooldown")
    }

    /// 延迟竞速：GitHub 正常时不发镜像，卡住时隔一会儿用镜像，立刻失败时马上换，全失败报第一路的错误
    private static func hedgedChecks() throws {
        final class Box: @unchecked Sendable {
            var started: [String] = []
            let lock = NSLock()
            func add(_ s: String) { lock.lock(); started.append(s); lock.unlock() }
        }
        struct Down: Error, Equatable { let name: String }
        func run(_ body: @escaping @Sendable () async throws -> String) -> Result<String, Error> {
            let done = DispatchSemaphore(value: 0)
            nonisolated(unsafe) var result: Result<String, Error> = .failure(Down(name: "none"))
            Task.detached {
                do { result = .success(try await body()) } catch { result = .failure(error) }
                done.signal()
            }
            done.wait()
            return result
        }
        let delay: UInt64 = 300_000_000
        var box = Box()
        @Sendable func ok(_ b: Box, _ n: String) -> @Sendable () async throws -> String { { b.add(n); return n } }
        @Sendable func hang(_ b: Box, _ n: String) -> @Sendable () async throws -> String { { b.add(n); try await Task.sleep(nanoseconds: 5_000_000_000); return n } }
        @Sendable func fail(_ b: Box, _ n: String) -> @Sendable () async throws -> String { { b.add(n); throw Down(name: n) } }

        let b1 = box
        try check((try? run { try await ReleaseMirror.hedged([ok(b1, "github"), ok(b1, "cf")], delay: delay) }.get()) == "github"
                  && b1.started == ["github"], "Hedged: GitHub answers, mirrors untouched")
        box = Box()
        let b2 = box
        var start = Date()
        try check((try? run { try await ReleaseMirror.hedged([hang(b2, "github"), ok(b2, "cf"), ok(b2, "eo")], delay: delay) }.get()) == "cf"
                  && Date().timeIntervalSince(start) >= 0.25 && Date().timeIntervalSince(start) < 2, "Hedged: GitHub hangs, mirror after delay")
        box = Box()
        let b3 = box
        start = Date()
        try check((try? run { try await ReleaseMirror.hedged([fail(b3, "github"), ok(b3, "cf")], delay: delay) }.get()) == "cf"
                  && Date().timeIntervalSince(start) < 0.2, "Hedged: GitHub fails fast, mirror at once")
        box = Box()
        let b4 = box
        if case .failure(let e) = run({ try await ReleaseMirror.hedged([fail(b4, "github"), fail(b4, "cf"), fail(b4, "eo")], delay: delay) }) {
            try check((e as? Down)?.name == "github" && b4.started.count == 3, "Hedged: all fail, GitHub error reported")
        } else {
            try check(false, "Hedged: all fail should throw")
        }
    }
}
