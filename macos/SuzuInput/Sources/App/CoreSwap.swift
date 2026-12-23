import AppKit
import os

/// 升级时在进程内换上新版，IMK 进程不退出，宿主（包括微信、Codex、Antigravity）的输入连接不断。
///
/// 只在收到升级请求时运行，不进按键路径。流程：
/// 1. 安装包的 postinstall 读 `suzu_runtime.txt`，确认正在运行的进程支持换新，给它发 SIGUSR1。
/// 2. 本进程从磁盘读新应用包的 Info.plist，判断怎么换（见 CoreRuntime.swapDecision），结果写进 `suzu_swap_reply.txt`：
///    - 前端变了：外壳先打开新前端、核对接口，再停掉本前端、启动新的。新前端启动不了就换回本前端。
///    - 只有核心或方案数据变了：本前端自己换核心。新核心建不起来就用旧版本目录重建旧核心。
///    - 外壳变了、到了次数上限等：上屏当前组字，回答 restart，postinstall 随后有序结束进程。
///    - 读不到构建身份：回答 unknown，不动进程。
/// 3. 真正换之前先等当前没有组字（最多 8 秒，之后上屏当前组字），释放所有会话，等旧核心的最后一个引用放下、彻底收尾。
///
/// 旧的前端和核心都卸不掉，每换一次留下一份代码映射。换到上限后，下次升级改为结束进程，由系统重新拉起。
@MainActor
enum CoreSwap {
    static let swapLimit: Int32 = 8
    static let stateFileName = "suzu_runtime.txt"
    static let replyFileName = "suzu_swap_reply.txt"

    private static let logger = Logger(subsystem: Bundle.main.bundleIdentifier ?? "Suzu", category: "core-swap")
    private static var pending = false
    private static var failedBuilds: Set<String> = []
    private static var replacingWith: String?   // 正在换上的新版，换回来时据此记下它启动失败
    private static let controllers = NSHashTable<SuzuInputController>.weakObjects()

    /// 正在运行的构建身份。从启动时磁盘上的应用包读，之后应用包被换掉也不变
    private static var running: CoreRuntime.BundleInfo?

    static var runtimeRoot: URL? { SuzuApp.userDataURL?.appendingPathComponent("runtime", isDirectory: true) }

    /// 拿到会话的输入控制器登记在这里，换新时逐个释放会话。
    static func register(_ controller: SuzuInputController) {
        controllers.add(controller)
    }

    /// 前端启动后调用，写状态文件供安装程序读。换回本前端（rollback）时沿用原来的身份，磁盘上已是新版。
    static func start(info: CoreRuntime.BundleInfo?, rollback: Bool) {
        if rollback {
            if let replacingWith { failedBuilds.insert(replacingWith) }
        } else {
            running = info
        }
        replacingWith = nil
        pending = false
        writeState()
    }

    private static func writeState() {
        guard let dir = SuzuApp.userDataURL else { return }
        let swappable = SuzuApp.runtime != nil && running != nil
        let text = "pid=\(getpid())\nswap=\(swappable ? 1 : 0)\ntoken=\(SuzuApp.runtime?.token ?? "")\nfrontend=\(frontendIdentity)\n"
        try? text.write(to: dir.appendingPathComponent(stateFileName), atomically: true, encoding: .utf8)
    }

    private static func reply(_ answer: String) {
        guard let dir = SuzuApp.userDataURL else { return }
        try? "\(getpid()) \(answer)\n".write(to: dir.appendingPathComponent(replyFileName), atomically: true, encoding: .utf8)
    }

    static func handleRequest() {
        guard let host = Frontend.host else { return }
        let current = SuzuApp.runtime == nil ? nil : running
        switch CoreRuntime.swapDecision(running: current, installed: CoreRuntime.bundleInfo(at: Bundle.main.bundleURL),
                                        swapCount: Int(host.pointee.swap_count), swapLimit: Int(swapLimit),
                                        pending: pending, failedBuilds: failedBuilds) {
        case .current:
            reply("current")
        case .restart(let why):
            restart(why)
        case .unknown(let why):
            logger.error("Build identity unknown, not replacing: \(why, privacy: .public)")
            reply("unknown")
        case .swap(let info):
            do {
                let (next, library) = try prepareCore(info)
                accept(info)
                Task { await perform(to: next, library: library, info: info) }
            } catch {
                refuse(info, error)
            }
        case .replaceFrontend(let info):
            do {
                _ = try prepareCore(info)
                try prepareFrontend(info, host: host)
                accept(info)
                Task {
                    await waitForIdle()
                    replacingWith = info.buildKey
                    host.pointee.replace()
                }
            } catch {
                refuse(info, error)
            }
        }
    }

    private static func accept(_ info: CoreRuntime.BundleInfo) {
        pending = true
        reply("accepted")
        logger.info("Swap accepted: \(running?.buildKey ?? "-", privacy: .public) -> \(info.buildKey, privacy: .public)")
    }

    private static func refuse(_ info: CoreRuntime.BundleInfo, _ error: any Error) {
        failedBuilds.insert(info.buildKey)
        restart("preparation failed: \(error.localizedDescription)")
    }

    /// 回答后安装程序会马上结束进程，所以先等组字结束再回答。安装程序最多等 10 秒，比 waitForIdle 长
    private static func restart(_ why: String) {
        logger.info("Swap declined, restart instead: \(why, privacy: .public)")
        Task {
            await waitForIdle()
            if SuzuApp.active?.isComposing == true { SuzuApp.active?.releaseCore() }
            reply("restart")
        }
    }

    /// 克隆出新版本目录，确认新核心能打开
    private static func prepareCore(_ info: CoreRuntime.BundleInfo) throws -> (CoreRuntime, CoreLibrary) {
        guard let root = runtimeRoot else { throw CoreLibrary.LoadError(detail: "no runtime directory") }
        let next = try CoreRuntime.prepare(bundleURL: Bundle.main.bundleURL, token: info.token, root: root)
        let library = try CoreLibrary.load(at: next.coreURL)
        guard library.handshake().status == SUZU_OK else { throw CoreLibrary.LoadError(detail: "handshake failed") }
        return (next, library)
    }

    private static func prepareFrontend(_ info: CoreRuntime.BundleInfo, host: UnsafeMutablePointer<SuzuShellHost>) throws {
        let path = Bundle.main.bundleURL.appendingPathComponent("Contents/Frameworks/SuzuFrontend_\(info.frontendHash ?? "").dylib").path
        var error = [CChar](repeating: 0, count: 512)
        guard host.pointee.prepare(path, &error, error.count) else {
            throw CoreLibrary.LoadError(detail: error.withUnsafeBufferPointer { String(cString: $0.baseAddress!) })
        }
    }

    /// 等当前没有组字，最多 8 秒
    private static func waitForIdle() async {
        var waited = 0
        while SuzuApp.active?.isComposing == true && waited < 32 {
            try? await Task.sleep(for: .milliseconds(250))
            waited += 1
        }
    }

    private static func perform(to next: CoreRuntime, library: CoreLibrary, info: CoreRuntime.BundleInfo) async {
        defer { pending = false }
        await waitForIdle()
        guard let oldRuntime = SuzuApp.runtime, let oldLibrary = SuzuApp.core?.library, let oldInfo = running else { return }

        guard await releaseCurrentCore() else {
            logger.error("Old core is still referenced; exiting so the system relaunches Suzu")
            kill(getpid(), SIGTERM)
            return
        }

        if install(library: library, runtime: next, version: info.version) {
            running = info
            Frontend.host?.pointee.swap_count += 1
            CoreRuntime.cleanup(root: runtimeRoot ?? next.directory.deletingLastPathComponent(), keep: [next.token])
            logger.info("Core swapped to \(info.version, privacy: .public)")
        } else {
            failedBuilds.insert(info.buildKey)
            logger.error("New core failed to start; rolling back to \(oldInfo.version, privacy: .public)")
            if !install(library: oldLibrary, runtime: oldRuntime, version: oldInfo.version) {
                logger.error("Rollback failed; exiting so the system relaunches Suzu")
                kill(getpid(), SIGTERM)
                return
            }
        }
        writeState()
    }

    /// 结束组字、释放所有会话，等旧核心的最后一个引用放下（后台读上文和光标换词也会放下）。
    static func releaseCurrentCore() async -> Bool {
        for controller in controllers.allObjects { controller.releaseCore() }
        SuzuApp.core?.cancelCursorSwap()
        // 同步服务持有核心引用：先停掉，等进行中的会话结束
        await withCheckedContinuation { (c: CheckedContinuation<Void, Never>) in DeviceSync.shared.stop { c.resume() } }
        weak var old = SuzuApp.core
        SuzuApp.core = nil
        var waited = 0
        while old != nil && waited < 100 {
            try? await Task.sleep(for: .milliseconds(50))
            waited += 1
        }
        return old == nil
    }

    /// 用某个版本目录建核心并接上各处。启动前端和换核心都走这里
    static func install(library: CoreLibrary, runtime: CoreRuntime?, version: String) -> Bool {
        let shared = runtime?.sharedDataURL
            ?? Bundle.main.bundleURL.appendingPathComponent("Contents/SharedSupport", isDirectory: true)
        guard let core = SuzuApp.makeCore(library: library, sharedDataDir: shared) else { return false }
        core.becomeSignalTarget()
        SuzuApp.core = core
        SuzuApp.runtime = runtime
        // Bundle.main.infoDictionary 是进程启动时的缓存，换新后以这里为准
        AppUpdater.runningVersionOverride = version
        // 菜单的“新版本”提示是按旧版本号算的，换上新版后重算
        UpdateNotifier.shared.refreshCachedBadge()
        SuzuApp.coreChanged()
        if let dir = SuzuApp.userDataURL { DeviceSync.shared.attach(core: core, userDataDir: dir) }
        return true
    }
}
