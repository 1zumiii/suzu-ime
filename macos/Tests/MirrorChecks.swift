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
