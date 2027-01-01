import AppKit
import os

/// 前端动态库的入口。外壳（macos/Shell）打开本库后只调用这张函数表，约定见 SuzuFrontendAPI.h。
/// 新增常驻的定时器、线程或监听时，要在 [Frontend.stop] 里停掉，通知订阅走 [Subscriptions]：旧前端换下后仍留在进程里。
@_cdecl("suzu_frontend_api")
public func suzuFrontendAPI() -> UnsafeRawPointer { UnsafeRawPointer(Frontend.api) }

@MainActor
enum Frontend {
    private(set) static var host: UnsafeMutablePointer<SuzuShellHost>?
    private static let logger = Logger(subsystem: Bundle.main.bundleIdentifier ?? "Suzu", category: "startup")
    /// 用过的核心库。换回本前端时直接用，不依赖磁盘上的文件
    private static var library: CoreLibrary?

    nonisolated(unsafe) fileprivate static let api: UnsafePointer<SuzuFrontendAPI> = {
        let table = UnsafeMutablePointer<SuzuFrontendAPI>.allocate(capacity: 1)
        table.initialize(to: SuzuFrontendAPI(
            struct_size: UInt32(MemoryLayout<SuzuFrontendAPI>.size),
            abi_version: UInt32(SUZU_SHELL_ABI),
            identity: UnsafePointer(strdup(frontendIdentity)!),
            start: { host, rollback in
                nonisolated(unsafe) let host = host
                return MainActor.assumeIsolated { Frontend.start(host, rollback: rollback) }
            },
            stop: { done in
                nonisolated(unsafe) let done = done
                MainActor.assumeIsolated { Frontend.stop(done) }
            },
            make_controller: { mark in
                nonisolated(unsafe) let mark = mark
                return MainActor.assumeIsolated { SuzuInputController(markStyle: mark) }
            },
            update_requested: { MainActor.assumeIsolated { CoreSwap.handleRequest() } },
            planned_exit: { CoreHandle.markPlannedExit() },
            run_command: { Frontend.runCommand() }))
        return UnsafePointer(table)
    }()

    /// 命令行参数。不注册输入法，做完就退出
    private nonisolated static func runCommand() -> Int32 {
        let arguments = CommandLine.arguments
        func post(_ name: Notification.Name) {
            DistributedNotificationCenter.default().postNotificationName(name, object: nil, userInfo: nil, deliverImmediately: true)
        }
        // 自检：只确认 Swift → C ABI → 输入引擎这条链路能通
        if arguments.contains("--handshake") { return CoreBridge.runHandshakeCheck() ? 0 : 1 }
        if arguments.contains("--reload") { post(SuzuNotifications.deploy); return 0 }
        if arguments.contains("--sync") { post(SuzuNotifications.sync); return 0 }
        return -1
    }

    private static func start(_ host: UnsafeMutablePointer<SuzuShellHost>, rollback: Bool) -> Bool {
        self.host = host
        let support = AppearanceSettings.defaultUserDataDir
        do {
            try FileManager.default.createDirectory(at: support, withIntermediateDirectories: true)
        } catch {
            logger.error("Could not create the Suzu user directory: \(error.localizedDescription)")
            return false
        }
        SuzuApp.userDataURL = support

        var info: CoreRuntime.BundleInfo?
        if rollback {
            guard let library, CoreSwap.install(library: library, runtime: SuzuApp.runtime,
                                                version: AppUpdater.currentVersion.description) else { return false }
        } else {
            // 从没用过 Suzu 的新用户：留标记，设置程序打开时装上默认外观。要在核心启动前判断，核心会写 installation.yaml
            DefaultTheme.markIfNewUser(support)
            info = CoreRuntime.bundleInfo(at: Bundle.main.bundleURL)
            // 以编译进来的标识为准：启动途中应用包可能已被换成新版
            info?.frontendHash = frontendIdentity
            info?.shellHash = String(cString: host.pointee.shell_hash)
            guard startCore(info) else { return false }
        }

        SuzuApp.observeHostChanges()
        MenuBarIcon.shared.start {
            SuzuApp.active?.menu() ?? settingsMenu()
        }
        EnglishIdleTimer.shared.start {
            SuzuApp.active?.revertEnglishFromIdle()
        }
        AccessibilityStatusReporter.shared.start(userDataDir: support)
        GlyphScanner.startIfNeeded(userDataDir: support)
        UpdateNotifier.shared.start(userDataDir: support)
        OfflineAutoSync.shared.start(userDataDir: support)
        VoiceInput.shared.start(userDataDir: support)
        UserDictControlServer.shared.start(userDataDir: support, handler: answer)
        CoreSwap.start(info: info, rollback: rollback)
        RunningBundle.cleanup(in: support)
        return true
    }

    /// 没有正在用的输入框时，菜单栏图标点开只有设置
    private static func settingsMenu() -> NSMenu {
        let menu = NSMenu()
        let entry = NSMenuItem(title: "Suzu 设置…", action: #selector(SettingsOpener.open), keyEquivalent: "")
        entry.target = SettingsOpener.shared
        menu.addItem(entry)
        return menu
    }

    @MainActor private final class SettingsOpener: NSObject {
        static let shared = SettingsOpener()
        @objc func open() { SuzuApp.openSettingsApp() }
    }

    /// 核心与方案数据从版本目录运行（见 CoreRuntime），升级时可在进程内换新。准备失败时直接用应用包里的文件，
    /// 这时不能换新，升级照旧结束进程。
    private static func startCore(_ info: CoreRuntime.BundleInfo?) -> Bool {
        var runtime: CoreRuntime?
        var opened: CoreLibrary?
        if let info, let root = CoreSwap.runtimeRoot {
            do {
                let prepared = try CoreRuntime.prepare(bundleURL: Bundle.main.bundleURL, token: info.token, root: root)
                opened = try CoreLibrary.load(at: prepared.coreURL)
                runtime = prepared
            } catch {
                logger.error("Runtime directory unavailable, using the app bundle: \(error.localizedDescription, privacy: .public)")
            }
        }
        guard let library = opened ?? (try? CoreLibrary.bundled()), library.handshake().status == SUZU_OK else {
            logger.error("Could not load Suzu Input Core")
            return false
        }
        let version = info?.version ?? AppUpdater.currentVersion.description
        guard CoreSwap.install(library: library, runtime: runtime, version: version) else {
            logger.error("Could not initialize Suzu Input Core")
            return false
        }
        self.library = library
        // 核心建好后才删旧版本目录：新前端启动失败时，旧前端还要用它的
        if let runtime, let root = CoreSwap.runtimeRoot { CoreRuntime.cleanup(root: root, keep: [runtime.token]) }
        return true
    }

    /// 停掉本前端：不再响应任何事件，放下窗口、线程、监听和核心。之后可能再次 start（换回来，或以后又装回同一版）
    private static func stop(_ done: @escaping (Int32) -> Void) {
        library = SuzuApp.core?.library
        Subscriptions.removeAll()
        MenuBarIcon.shared.stop()
        EnglishIdleTimer.shared.stop()
        AccessibilityStatusReporter.shared.stop()
        UpdateNotifier.shared.stop()
        OfflineAutoSync.shared.stop()
        VoiceInput.shared.stop()
        UserDictControlServer.shared.stop()
        Task {
            let released = await CoreSwap.releaseCurrentCore()
            InputActivity.end()
            SuzuApp.closePanel()
            AXWorker.stopShared()
            done(released ? 1 : 0)
        }
    }

    /// 设置 App 经控制通道发来的请求，在后台线程处理
    private nonisolated static func answer(_ req: UserDictControlIPC.Request) -> UserDictControlIPC.Response {
        // 等一步做完可能要几秒，这期间不能拿着核心，否则换不了新版
        if req.action.hasPrefix("offline.") { return DeviceSync.shared.handleOffline(req) }
        let core: CoreHandle? = DispatchQueue.main.sync { SuzuApp.core }
        guard let core else {
            return UserDictControlIPC.Response(status: Int32(SUZU_E_NOT_READY.rawValue),
                                               json: "{\"error\":\"输入核心尚未就绪\"}")
        }
        if req.action.hasPrefix("sync.") { return DeviceSync.shared.handle(req) }
        if !req.action.hasSuffix(".list") { DispatchQueue.main.async { OfflineAutoSync.shared.edited() } }
        switch req.action {
        case "user_dict.deleted.list":
            let (st, json) = core.deletedWordsListJSON(
                query: req.query ?? "",
                offset: req.offset ?? 0,
                limit: req.limit ?? 100
            )
            return UserDictControlIPC.Response(status: Int32(st.rawValue), json: json)
        case "user_dict.deleted.restore":
            let dict = req.dict ?? ""
            let rawCode = (req.raw_code?.isEmpty == false) ? (req.raw_code ?? "") : ""
            let text = req.text ?? ""
            let (st, json) = core.restoreDeletedWordJSON(dict: dict, rawCode: rawCode, text: text)
            return UserDictControlIPC.Response(status: Int32(st.rawValue), json: json)
        case "user_dict.phrases.list", "user_dict.phrases.remove", "user_dict.phrases.remove_matching", "user_dict.phrases.clear":
            let query = CoreHandle.PhraseQuery(text: req.query ?? "", dayFrom: req.day_from ?? 0, dayTo: req.day_to ?? 0, sort: req.sort ?? 0)
            let st: SuzuStatus
            var json = "{}"
            switch req.action {
            case "user_dict.phrases.list": (st, json) = core.phrasesJSON(query, offset: req.offset ?? 0, limit: req.limit ?? 100)
            case "user_dict.phrases.remove": st = core.removePhrases(req.items ?? "")
            case "user_dict.phrases.remove_matching": st = core.removePhrases(req.items ?? "", matching: query)
            default: st = core.clearPhrases()
            }
            return UserDictControlIPC.Response(status: Int32(st.rawValue), json: json)
        default:
            return UserDictControlIPC.Response(status: Int32(SUZU_E_NOT_FOUND.rawValue),
                                               json: "{\"error\":\"未知的控制动作\"}")
        }
    }
}
