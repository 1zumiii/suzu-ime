import Foundation

/// 装新版前预建的索引，新版启动时直接用；旧版本的索引在新版启动后清掉
extension FrontendChecks {
    static func indexPrebuild(shared: URL, in root: URL) throws {
        let fm = FileManager.default
        let built = URL(fileURLWithPath: CommandLine.arguments[0]).deletingLastPathComponent().appendingPathComponent("Suzu.app/Contents")
        let app = root.appendingPathComponent("prebuild/Suzu.app", isDirectory: true), contents = app.appendingPathComponent("Contents")
        try fm.createDirectory(at: contents, withIntermediateDirectories: true)
        for name in ["Info.plist", "Frameworks"] {
            try fm.copyItem(at: built.appendingPathComponent(name), to: contents.appendingPathComponent(name))
        }
        try fm.copyItem(at: shared, to: contents.appendingPathComponent("SharedSupport"))
        let user = root.appendingPathComponent("prebuild/user", isDirectory: true)
        let index = user.appendingPathComponent("suzu/index", isDirectory: true)
        func files() throws -> [String: Date] {
            var all: [String: Date] = [:]
            for name in try fm.contentsOfDirectory(atPath: index.path) {
                all[name] = try fm.attributesOfItem(atPath: index.appendingPathComponent(name).path)[.modificationDate] as? Date
            }
            return all
        }
        let failure = IndexPrebuilder.run(bundleURL: app, userDataDir: user)
        try check(failure == nil, "Prebuild the index: \(failure ?? "")")
        let fresh = try files()
        try check(fresh.keys.contains { $0.hasPrefix("words-") }, "The word index is prebuilt")
        try check(!fm.fileExists(atPath: user.appendingPathComponent("runtime").path), "Prebuilding leaves the runtime directory alone")

        let old = ["words-0000000000000000-0000000000000000.bin", "emoji-0000000000000000-0000000000000000.bin"]
        for name in old { try Data("old".utf8).write(to: index.appendingPathComponent(name)) }
        guard let info = CoreRuntime.bundleInfo(at: app) else { return try check(false, "Read the core token") }
        let runtime = try CoreRuntime.prepare(bundleURL: app, token: info.token, root: user.appendingPathComponent("runtime"))
        try autoreleasepool {
            guard let core = CoreHandle(library: try CoreLibrary.load(at: runtime.coreURL), sharedDataDir: runtime.sharedDataURL.path,
                                        userDataDir: user.path) else { return try check(false, "Start the new core") }
            let deadline = ProcessInfo.processInfo.systemUptime + 5
            while try core.isDeploying || files().count > fresh.count, ProcessInfo.processInfo.systemUptime < deadline {
                Thread.sleep(forTimeInterval: 0.01)
            }
        }
        try check(try files() == fresh, "The new version uses the prebuilt index and drops the old ones")
        // 同一版再装一次：沿用版本目录和现成的索引
        try check(IndexPrebuilder.run(bundleURL: app, userDataDir: user) == nil, "Prebuild again")
        try check(try files() == fresh, "Reinstalling the same version keeps the index")
    }
}
