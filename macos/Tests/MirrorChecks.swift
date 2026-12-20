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
    }
}
