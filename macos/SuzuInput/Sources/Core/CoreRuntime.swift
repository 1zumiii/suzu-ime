import Darwin
import Foundation

/// 运行中的核心与方案数据所在的版本目录：`~/Library/Application Support/Suzu/runtime/<令牌>/`。
///
/// 输入法进程不直接用应用包里的文件，而是用 APFS 克隆出来的副本（瞬间完成，不额外占空间）。
/// 安装器之后改应用包时不碰正在运行的代码和数据；换核心失败时，旧版本目录还在，可以回滚。
/// 令牌写在 Info.plist 的 SuzuCoreToken 里。核心只依赖系统库，两个版本在同一进程里互不影响。
struct CoreRuntime: Sendable, Equatable {
    let token: String
    let directory: URL

    var coreURL: URL { directory.appendingPathComponent("Frameworks/libsuzu_input_core.dylib") }
    var sharedDataURL: URL { directory.appendingPathComponent("SharedSupport", isDirectory: true) }

    static let completeMarker = ".complete"

    /// 应用包的版本信息，每次都从磁盘读（Bundle.main.infoDictionary 是启动时的缓存）。
    struct BundleInfo: Equatable, Sendable {
        let version: String
        let token: String
        let frontendABI: Int
        /// 前端的标识（SuzuFrontendHash）。读不到时为 nil，按未知处理
        var frontendHash: String? = nil
        /// 外壳的标识（SuzuShellHash）。没有外壳的旧版为 nil
        var shellHash: String? = nil

        /// 核心与前端都相同才算同一版
        var buildKey: String { "\(token)/\(frontendHash ?? "")" }
    }

    static func bundleInfo(at bundleURL: URL) -> BundleInfo? {
        let plist = bundleURL.appendingPathComponent("Contents/Info.plist")
        guard let data = try? Data(contentsOf: plist),
              let dict = try? PropertyListSerialization.propertyList(from: data, format: nil) as? [String: Any]
        else { return nil }
        return bundleInfo(from: dict)
    }

    static func bundleInfo(from dict: [String: Any]) -> BundleInfo? {
        guard let token = dict["SuzuCoreToken"] as? String, isValidToken(token),
              let version = dict["CFBundleShortVersionString"] as? String else { return nil }
        let abi = (dict["SuzuFrontendABI"] as? Int) ?? Int(dict["SuzuFrontendABI"] as? String ?? "") ?? 0
        func hash(_ key: String) -> String? { (dict[key] as? String).flatMap { isValidToken($0) ? $0 : nil } }
        return BundleInfo(version: version, token: token, frontendABI: abi,
                          frontendHash: hash("SuzuFrontendHash"), shellHash: hash("SuzuShellHash"))
    }

    static func isValidToken(_ token: String) -> Bool {
        !token.isEmpty && token.count <= 64 && !token.hasPrefix(".")
            && token.allSatisfy { $0.isASCII && ($0.isLetter || $0.isNumber || "._-".contains($0)) }
    }

    /// 从应用包准备令牌对应的版本目录。已有完整目录时直接用；否则克隆到临时目录，写好完成标记后一次改名。
    static func prepare(bundleURL: URL, token: String, root: URL) throws -> CoreRuntime {
        let fm = FileManager.default
        let dest = root.appendingPathComponent(token, isDirectory: true)
        let runtime = CoreRuntime(token: token, directory: dest)
        if fm.fileExists(atPath: dest.appendingPathComponent(completeMarker).path) { return runtime }

        try fm.createDirectory(at: root, withIntermediateDirectories: true)
        let staging = root.appendingPathComponent(".\(token).\(getpid()).tmp", isDirectory: true)
        try? fm.removeItem(at: staging)
        try fm.createDirectory(at: staging, withIntermediateDirectories: true)
        do {
            let contents = bundleURL.appendingPathComponent("Contents", isDirectory: true)
            let core = "Frameworks/libsuzu_input_core.dylib"
            try fm.createDirectory(at: staging.appendingPathComponent("Frameworks"), withIntermediateDirectories: true)
            try clone(contents.appendingPathComponent(core), to: staging.appendingPathComponent(core))
            let shared = contents.appendingPathComponent("SharedSupport")
            if fm.fileExists(atPath: shared.path) {
                try clone(shared, to: staging.appendingPathComponent("SharedSupport"))
            }
            try Data().write(to: staging.appendingPathComponent(completeMarker))
            try? fm.removeItem(at: dest)
            try fm.moveItem(at: staging, to: dest)
        } catch {
            try? fm.removeItem(at: staging)
            throw error
        }
        return runtime
    }

    /// APFS 上克隆（不占额外空间），其他文件系统上退回普通复制。
    private static func clone(_ source: URL, to dest: URL) throws {
        let flags = copyfile_flags_t(COPYFILE_ALL | COPYFILE_RECURSIVE | COPYFILE_CLONE)
        guard copyfile(source.path, dest.path, nil, flags) == 0 else {
            throw POSIXError(POSIXErrorCode(rawValue: errno) ?? .EIO)
        }
    }

    enum SwapDecision: Equatable {
        /// 装的就是正在运行的版本，什么都不做
        case current
        /// 不能在进程内换，改为有序重启
        case restart(String)
        /// 读不到某一方的构建身份，不自动替换
        case unknown(String)
        /// 前端没变，由前端自己换核心
        case swap(BundleInfo)
        /// 前端变了，由外壳换上新前端，核心随之换新
        case replaceFrontend(BundleInfo)
    }

    /// 升级请求到来时，判断能否在进程内换核心。只看版本信息。
    static func swapDecision(running: BundleInfo?, installed: BundleInfo?, swapCount: Int, swapLimit: Int,
                             pending: Bool, failedBuilds: Set<String>) -> SwapDecision {
        guard let running, let installed else { return .restart("missing version info") }
        guard let runningFrontend = running.frontendHash, let installedFrontend = installed.frontendHash else {
            return .unknown("frontend hash unavailable")
        }
        if installed.shellHash != running.shellHash { return .restart("shell changed") }
        if installed.buildKey == running.buildKey { return .current }
        if pending { return .restart("a swap is already pending") }
        if swapCount >= swapLimit { return .restart("swap limit reached") }
        if failedBuilds.contains(installed.buildKey) { return .restart("this version failed to load before") }
        if installedFrontend != runningFrontend { return .replaceFrontend(installed) }
        if installed.frontendABI != running.frontendABI { return .restart("frontend ABI changed") }
        return .swap(installed)
    }

    /// 删掉 keep 以外的版本目录和残留的临时目录。
    static func cleanup(root: URL, keep: Set<String>) {
        let fm = FileManager.default
        guard let names = try? fm.contentsOfDirectory(atPath: root.path) else { return }
        for name in names where !keep.contains(name) {
            try? fm.removeItem(at: root.appendingPathComponent(name))
        }
    }
}
