import Foundation
import MachO

/// 进程内换新：版本信息与判断、版本目录克隆、两个令牌的核心先后在同一进程里运行。
extension FrontendChecks {
    static func coreSwap(shared: URL, in root: URL) throws {
        let fm = FileManager.default
        let app = URL(fileURLWithPath: CommandLine.arguments[0]).deletingLastPathComponent()
            .appendingPathComponent("Suzu.app")
        guard let info = CoreRuntime.bundleInfo(at: app) else { throw Failure(detail: "Read SuzuCoreToken from Suzu.app") }
        try check(info.frontendABI >= 1 && CoreRuntime.isValidToken(info.token), "Bundle carries a token and frontend ABI")
        try check(info.token.hasPrefix("c") && info.token != info.version.replacingOccurrences(of: ".", with: "_"),
                  "Core token is a content digest, not the release version")
        guard let frontend = info.frontendHash, let shell = info.shellHash else { throw Failure(detail: "Bundle carries frontend and shell hashes") }
        try check(Set(try fm.contentsOfDirectory(atPath: app.appendingPathComponent("Contents/Frameworks").path))
                  == ["libsuzu_input_core.dylib", "SuzuFrontend_\(frontend).dylib"],
                  "The input core and one frontend are the only bundled libraries")

        try swapDecisions(info, frontend: frontend, shell: shell)

        // 版本目录：克隆、重复准备、清理
        let runtimeRoot = root.appendingPathComponent("runtime", isDirectory: true)
        let a = try CoreRuntime.prepare(bundleURL: app, token: info.token, root: runtimeRoot)
        try check(fm.fileExists(atPath: a.coreURL.path)
                  && fm.fileExists(atPath: a.directory.appendingPathComponent(CoreRuntime.completeMarker).path),
                  "Clone the bundle into a complete runtime directory")
        try check(try CoreRuntime.prepare(bundleURL: app, token: info.token, root: runtimeRoot) == a,
                  "Reuse a complete runtime directory")

        // 版本 B：同一个库放在另一个版本目录里
        let bToken = info.token + "_swaptest"
        let b = CoreRuntime(token: bToken, directory: runtimeRoot.appendingPathComponent(bToken, isDirectory: true))
        try fm.createDirectory(at: b.coreURL.deletingLastPathComponent(), withIntermediateDirectories: true)
        try fm.copyItem(at: a.coreURL, to: b.coreURL)

        // 在 A 上打字，再放下全部引用：旧核心随最后一个引用销毁，用户词库的锁随之释放
        let user = root.appendingPathComponent("swap-user", isDirectory: true)
        func type(_ lib: CoreLibrary) throws -> String? {
            guard let core = CoreHandle(library: lib, sharedDataDir: shared.path, userDataDir: user.path),
                  let session = core.makeSession() else { throw Failure(detail: "Create core from \(lib.url.path)") }
            let deadline = ProcessInfo.processInfo.systemUptime + 5
            while core.isDeploying && ProcessInfo.processInfo.systemUptime < deadline { Thread.sleep(forTimeInterval: 0.01) }
            _ = session.activate(appID: "com.apple.TextEdit", secureInput: false)
            for code in "nihao".utf8 { _ = session.processKey(keycode: Int32(code), modifiers: 0) }
            return session.command(SUZU_CMD_SELECT, 0)?.commitText
        }
        weak var released: CoreHandle?
        try autoreleasepool {
            let libA = try CoreLibrary.load(at: a.coreURL)
            guard let core = CoreHandle(library: libA, sharedDataDir: shared.path, userDataDir: user.path) else {
                throw Failure(detail: "Create core A")
            }
            released = core
            _ = core.makeSession()?.activate(appID: "com.apple.TextEdit", secureInput: false)
        }
        try check(released == nil, "Old core is destroyed once its sessions and snapshots are gone")
        try check(try type(try CoreLibrary.load(at: a.coreURL)) == "你好", "Core A types and commits")

        let libB = try CoreLibrary.load(at: b.coreURL)
        try check(libB.handshake().status == SUZU_OK, "Core B passes the handshake")
        var loadedFromB = false
        for i in 0..<_dyld_image_count() {
            let name = String(cString: _dyld_get_image_name(i))
            if name.hasSuffix("/\(bToken)/Frameworks/libsuzu_input_core.dylib") { loadedFromB = true }
        }
        try check(loadedFromB, "Core B is loaded from its own directory instead of reusing A's")
        try check(try type(libB) == "你好", "Core B opens the same user data after A released it")

        CoreRuntime.cleanup(root: runtimeRoot, keep: [bToken])
        try check(!fm.fileExists(atPath: a.directory.path) && fm.fileExists(atPath: b.directory.path),
                  "Cleanup keeps only the running version")
    }

    /// 该换什么、该不该重启：只看版本信息
    private static func swapDecisions(_ info: CoreRuntime.BundleInfo, frontend: String, shell: String) throws {
        func build(core: String = info.token, frontend: String? = frontend, shell: String? = shell, abi: Int = info.frontendABI) -> CoreRuntime.BundleInfo {
            CoreRuntime.BundleInfo(version: info.version, token: core, frontendABI: abi, frontendHash: frontend, shellHash: shell)
        }
        func decide(_ installed: CoreRuntime.BundleInfo, count: Int = 0, pending: Bool = false,
                    failed: Set<String> = []) -> CoreRuntime.SwapDecision {
            CoreRuntime.swapDecision(running: info, installed: installed, swapCount: count, swapLimit: 8,
                                     pending: pending, failedBuilds: failed)
        }
        func restarts(_ decision: CoreRuntime.SwapDecision) -> Bool { if case .restart = decision { true } else { false } }
        let newCore = build(core: info.token + "_n"), newFrontend = build(frontend: "other"), both = build(core: info.token + "_n", frontend: "other")
        try check(decide(info) == .current, "The same build needs nothing")
        try check(decide(newCore) == .swap(newCore), "A new core with the same frontend swaps the core")
        try check(decide(newFrontend) == .replaceFrontend(newFrontend) && decide(both) == .replaceFrontend(both),
                  "A new frontend is replaced in the process, with or without a new core")
        let bothWithABI = build(core: info.token + "_n", frontend: "other", abi: info.frontendABI + 1)
        try check(decide(bothWithABI) == .replaceFrontend(bothWithABI), "A frontend brings its own core, so its ABI may change")
        try check(restarts(decide(build(core: info.token + "_n", abi: info.frontendABI + 1))), "A core for another frontend ABI restarts")
        try check(restarts(decide(build(shell: "other"))) && restarts(decide(build(frontend: "other", shell: nil))),
                  "A changed shell, or a release without one, restarts")
        if case .unknown = decide(build(core: info.token + "_n", frontend: nil)) {} else {
            throw Failure(detail: "Missing frontend hash is unknown")
        }
        for next in [newCore, newFrontend] {
            try check(restarts(decide(next, count: 8)) && restarts(decide(next, pending: true))
                      && restarts(decide(next, failed: [next.buildKey])), "Swap limit, pending swap and failed build restart")
        }
        try check(decide(newFrontend, failed: [newCore.buildKey]) == .replaceFrontend(newFrontend), "Another build's failure does not count")
        if case .restart = CoreRuntime.swapDecision(running: nil, installed: newCore, swapCount: 0, swapLimit: 8,
                                                    pending: false, failedBuilds: []) {} else {
            throw Failure(detail: "Running from the bundle restarts")
        }
    }
}
