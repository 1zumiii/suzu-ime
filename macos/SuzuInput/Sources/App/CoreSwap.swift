import AppKit
import os

/// 升级时在进程内换上新版核心，IMK 进程不退出，宿主（包括 Codex、Antigravity）的输入连接不断。
///
/// 只在收到升级请求时运行，不进按键路径。流程：
/// 1. 安装包的 postinstall 读 `suzu_runtime.txt`，确认正在运行的进程支持换核心，给它发 SIGUSR1。
/// 2. 本进程从磁盘读新应用包的 Info.plist，判断能不能换：前端 ABI 一致、令牌不同、没到次数上限、
///    新版本目录克隆成功、新核心能打开且握手通过。结果写进 `suzu_swap_reply.txt`。
///    回答 restart 时（前端有改动等），postinstall 有序结束进程；回答 unknown 或没有回答时不动进程，只报告。
/// 3. 等当前没有组字（最多 8 秒，之后上屏当前组字），释放所有会话，等旧核心的最后一个引用放下、彻底收尾，
///    再从新版本目录建核心。新核心建不起来就用旧版本目录重建旧核心；都失败时按计划退出，由系统重新拉起。
///
/// 旧核心的动态库卸不掉，librime 的日志文件句柄也不随 finalize 关闭，每换一次留下一份。
/// 换到上限后，下次升级改为结束进程，由系统重新拉起。
@MainActor
enum CoreSwap {
    static let swapLimit = 8
    static let stateFileName = "suzu_runtime.txt"
    static let replyFileName = "suzu_swap_reply.txt"

    private static let logger = Logger(subsystem: Bundle.main.bundleIdentifier ?? "Suzu", category: "core-swap")
    private static var swapCount = 0
    private static var pending = false
    private static var failedTokens: Set<String> = []
    private static var signalSource: (any DispatchSourceSignal)?
    private static let controllers = NSHashTable<SuzuInputController>.weakObjects()

    /// 本进程启动时读到的构建身份。start() 里取，之后应用包被换掉也不变
    private static var launchInfo: CoreRuntime.BundleInfo?
    private static var frontendABI: Int? { launchInfo?.frontendABI }

    static var runtimeRoot: URL? { SuzuApp.userDataURL?.appendingPathComponent("runtime", isDirectory: true) }

    /// 拿到会话的输入控制器登记在这里，换核心时逐个释放会话。只在 start() 里调用。
    static func register(_ controller: SuzuInputController) {
        controllers.add(controller)
    }

    /// 启动时调用：写状态文件，安装 SIGUSR1 处理。
    static func start() {
        launchInfo = CoreRuntime.bundleInfo(from: Bundle.main.infoDictionary ?? [:])
        writeState()
        signal(SIGUSR1, SIG_IGN)
        let source = DispatchSource.makeSignalSource(signal: SIGUSR1, queue: .main)
        source.setEventHandler { MainActor.assumeIsolated { handleRequest() } }
        source.activate()
        signalSource = source
    }

    private static func writeState() {
        guard let dir = SuzuApp.userDataURL else { return }
        let swappable = SuzuApp.runtime != nil && frontendABI != nil
        let text = "pid=\(getpid())\nswap=\(swappable ? 1 : 0)\ntoken=\(SuzuApp.runtime?.token ?? "")\n"
        try? text.write(to: dir.appendingPathComponent(stateFileName), atomically: true, encoding: .utf8)
    }

    private static func reply(_ answer: String) {
        guard let dir = SuzuApp.userDataURL else { return }
        try? "\(getpid()) \(answer)\n".write(to: dir.appendingPathComponent(replyFileName), atomically: true, encoding: .utf8)
    }

    private static func handleRequest() {
        let running = SuzuApp.runtime.flatMap { rt in
            launchInfo.map { CoreRuntime.BundleInfo(version: SuzuApp.runningVersion, token: rt.token,
                                                    frontendABI: $0.frontendABI, frontendHash: $0.frontendHash) }
        }
        let installed = CoreRuntime.bundleInfo(at: Bundle.main.bundleURL)
        switch CoreRuntime.swapDecision(running: running, installed: installed, swapCount: swapCount,
                                        swapLimit: swapLimit, pending: pending, failedTokens: failedTokens) {
        case .current:
            reply("current")
        case .restart(let why):
            logger.info("Core swap declined, restart instead: \(why, privacy: .public)")
            reply("restart")
        case .unknown(let why):
            logger.error("Build identity unknown, not replacing: \(why, privacy: .public)")
            reply("unknown")
        case .swap(let info):
            guard let root = runtimeRoot else { reply("restart"); return }
            do {
                let next = try CoreRuntime.prepare(bundleURL: Bundle.main.bundleURL, token: info.token, root: root)
                let lib = try CoreLibrary.load(at: next.coreURL)
                guard lib.handshake().status == SUZU_OK else { throw CoreLibrary.LoadError(detail: "handshake failed") }
                pending = true
                reply("accepted")
                logger.info("Core swap accepted: \(SuzuApp.runningVersion, privacy: .public) -> \(info.version, privacy: .public)")
                Task { @MainActor in await perform(to: next, library: lib, version: info.version) }
            } catch {
                failedTokens.insert(info.token)
                logger.error("Core swap preparation failed: \(error.localizedDescription, privacy: .public)")
                reply("restart")
            }
        }
    }

    private static func perform(to next: CoreRuntime, library: CoreLibrary, version: String) async {
        defer { pending = false }
        // 等当前没有组字，最多 8 秒
        var waited = 0
        while SuzuApp.active?.isComposing == true && waited < 32 {
            try? await Task.sleep(for: .milliseconds(250))
            waited += 1
        }
        guard let oldRuntime = SuzuApp.runtime, let oldLibrary = SuzuApp.core?.library else { return }
        let oldVersion = SuzuApp.runningVersion

        guard await releaseCurrentCore() else {
            logger.error("Old core is still referenced; exiting so the system relaunches Suzu")
            kill(getpid(), SIGTERM)
            return
        }

        if install(library: library, runtime: next, version: version) {
            swapCount += 1
            CoreRuntime.cleanup(root: runtimeRoot ?? next.directory.deletingLastPathComponent(), keep: [next.token])
            logger.info("Core swapped to \(version, privacy: .public) (\(swapCount) of \(swapLimit))")
        } else {
            failedTokens.insert(next.token)
            logger.error("New core failed to start; rolling back to \(oldVersion, privacy: .public)")
            if !install(library: oldLibrary, runtime: oldRuntime, version: oldVersion) {
                logger.error("Rollback failed; exiting so the system relaunches Suzu")
                kill(getpid(), SIGTERM)
                return
            }
        }
        writeState()
    }

    /// 结束组字、释放所有会话，等旧核心的最后一个引用放下（后台读上文和光标换词也会放下）。
    private static func releaseCurrentCore() async -> Bool {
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

    private static func install(library: CoreLibrary, runtime: CoreRuntime, version: String) -> Bool {
        guard let core = SuzuApp.makeCore(library: library, sharedDataDir: runtime.sharedDataURL) else { return false }
        core.becomeSignalTarget()
        SuzuApp.core = core
        SuzuApp.runtime = runtime
        SuzuApp.runningVersion = version
        AppUpdater.runningVersionOverride = version
        // 菜单的“新版本”提示是按旧版本号算的，换上新版后重算
        UpdateNotifier.shared.refreshCachedBadge()
        SuzuApp.coreChanged()
        if let dir = SuzuApp.userDataURL { DeviceSync.shared.attach(core: core, userDataDir: dir) }
        return true
    }
}
