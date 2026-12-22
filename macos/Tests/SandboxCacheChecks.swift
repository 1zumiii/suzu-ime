import Foundation

/// 安装时清理沙盒应用过期的输入源缓存（suzu-ime#13）
enum SandboxCacheChecks {
    private struct Failure: LocalizedError {
        let detail: String
        var errorDescription: String? { detail }
    }

    private static func check(_ condition: Bool, _ detail: String) throws {
        if !condition { throw Failure(detail: detail) }
    }

    static func run(in root: URL) throws {
        let fm = FileManager.default
        let list = "com.apple.IntlDataCache.le.kbdx", header = "com.apple.IntlDataCache.le"
        let app = "/Users/test/Library/Input Methods/Suzu.app"
        func write(_ folder: String, _ paths: [String]) throws {
            let dir = folder.isEmpty ? root : root.appendingPathComponent(folder)
            try fm.createDirectory(at: dir, withIntermediateDirectories: true)
            try (Data([0xff, 0x00]) + Data(paths.map { $0 + "\0" }.joined().utf8)).write(to: dir.appendingPathComponent(list))
            try Data([1]).write(to: dir.appendingPathComponent(header))
        }
        func exists(_ path: String) -> Bool { fm.fileExists(atPath: root.appendingPathComponent(path).path) }

        try write("", ["/Library/Input Methods/Squirrel.app"])                     // 系统自己的缓存会自动刷新，不动
        try write("app.stale", ["/Library/Input Methods/Squirrel.app"])
        try write("app.fresh", ["/Library/Input Methods/Squirrel.app", app])
        try write("app.padded", ["/Library/Input Methods/Squirrel.app", "\"-" + app])  // 路径前的填充字节可能是可见字符
        try write("app.moved", ["/Library/Input Methods/Suzu.app"])                // 记的是另一处的 Suzu
        try write("app.backup", [app + ".old"])                                   // 路径只是开头相同
        try Data([2]).write(to: root.appendingPathComponent("app.stale/other"))    // 应用自己的文件不能动
        try fm.createDirectory(at: root.appendingPathComponent("app.none"), withIntermediateDirectories: true)

        let first = SandboxInputSourceCache.removeStale(in: root, appPath: app)
        try check(first.removed == ["app.backup", "app.moved", "app.stale"] && first.failed == 0, "Remove caches without Suzu: \(first)")
        try check(!exists("app.stale/\(list)") && !exists("app.stale/\(header)") && exists("app.stale/other"), "Only remove the cache files")
        try check(exists("app.fresh/\(list)") && exists("app.fresh/\(header)") && exists(list) && exists(header), "Keep fresh and system caches")
        try check(SandboxInputSourceCache.removeStale(in: root, appPath: app).removed.isEmpty, "Second run does nothing")
        try write("app.system", ["r/Library/Input Methods/Suzu.app"])
        let system = SandboxInputSourceCache.removeStale(in: root, appPath: "/Library/Input Methods/Suzu.app", home: "/Users/test")
        try check(system.removed == ["app.fresh", "app.padded"], "User path ends with the system path: \(system)")
        try check(SandboxInputSourceCache.removeStale(in: root.appendingPathComponent("missing"), appPath: app).removed.isEmpty, "Missing cache folder")
        try check(SandboxInputSourceCache.root.map { fm.fileExists(atPath: $0.path) } == true, "User cache folder")
    }
}
