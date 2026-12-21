import AppKit
import InputMethodKit
import os

// 自检：不注册输入法，只确认 Swift → C ABI → librime 这条链路能通
if CommandLine.arguments.contains("--handshake") {
    exit(CoreBridge.runHandshakeCheck() ? 0 : 1)
}
if CommandLine.arguments.contains("--reload") {
    DistributedNotificationCenter.default().postNotificationName(
        SuzuNotifications.deploy, object: nil, userInfo: nil, deliverImmediately: true
    )
    exit(0)
}
if CommandLine.arguments.contains("--sync") {
    DistributedNotificationCenter.default().postNotificationName(
        SuzuNotifications.sync, object: nil, userInfo: nil, deliverImmediately: true
    )
    exit(0)
}

let startupLog = Logger(subsystem: Bundle.main.bundleIdentifier ?? "Suzu", category: "startup")
let support = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0]
    .appendingPathComponent("Suzu", isDirectory: true)
do {
    try FileManager.default.createDirectory(at: support, withIntermediateDirectories: true)
} catch {
    startupLog.error("Could not create the Suzu user directory: \(error.localizedDescription)")
    exit(EXIT_FAILURE)
}
SuzuApp.userDataURL = support
// 从没用过 Suzu 的新用户：留标记，设置程序打开时装上默认外观。要在核心启动前判断，核心会写 installation.yaml
DefaultTheme.markIfNewUser(support)

// 核心与方案数据从版本目录运行（见 CoreRuntime），升级时可在进程内换核心。准备失败时直接用应用包里的文件，
// 这时不能换核心，升级照旧结束进程。
let runtimeRoot = support.appendingPathComponent("runtime", isDirectory: true)
var startupLibrary: CoreLibrary?
var sharedDataDir = Bundle.main.bundleURL.appendingPathComponent("Contents/SharedSupport", isDirectory: true)
if let info = CoreRuntime.bundleInfo(from: Bundle.main.infoDictionary ?? [:]) {
    do {
        let runtime = try CoreRuntime.prepare(bundleURL: Bundle.main.bundleURL, token: info.token, root: runtimeRoot)
        startupLibrary = try CoreLibrary.load(at: runtime.coreURL)
        sharedDataDir = runtime.sharedDataURL
        SuzuApp.runtime = runtime
        CoreRuntime.cleanup(root: runtimeRoot, keep: [runtime.token])
    } catch {
        startupLog.error("Runtime directory unavailable, using the app bundle: \(error.localizedDescription, privacy: .public)")
    }
}
guard let library = startupLibrary ?? (try? CoreLibrary.bundled()) else {
    startupLog.error("Could not load Suzu Input Core")
    exit(EXIT_FAILURE)
}
guard library.handshake().status == SUZU_OK else {
    fatalError("Suzu Input Core 的 ABI 版本与前端不一致")
}
// 不能用顶层的 let 持有核心：顶层变量是全局的，会让第一个核心一直活着，换核心时等不到它销毁。
// 核心只由 SuzuApp.core 持有。
@MainActor
func startCore() -> (any DispatchSourceSignal)? {
    guard let core = SuzuApp.makeCore(library: library, sharedDataDir: sharedDataDir) else { return nil }
    SuzuApp.core = core
    SuzuApp.resetSchemaCache()
    DeviceSync.shared.attach(core: core, userDataDir: support)
    // Process termination can arrive while IMK is awaiting a host reply on the main thread.
    return core.handleSIGTERM()
}
guard let termination = startCore() else {
    startupLog.error("Could not initialize Suzu Input Core")
    exit(EXIT_FAILURE)
}

let connectionName = Bundle.main.infoDictionary?["InputMethodConnectionName"] as? String ?? "izumiii.suzu.inputmethod.Suzu_Connection"
guard let server = IMKServer(name: connectionName, bundleIdentifier: Bundle.main.bundleIdentifier) else {
    fatalError("无法创建 IMKServer")
}
SuzuApp.observeHostChanges()
SuzuApp.aiStateChanged()
AccessibilityStatusReporter.shared.start(userDataDir: support)
GlyphScanner.startIfNeeded(userDataDir: support)
UpdateNotifier.shared.start(userDataDir: support)
CoreSwap.start()
UserDictControlServer.shared.start(userDataDir: support) { req in
    let core: CoreHandle? = DispatchQueue.main.sync { SuzuApp.core }
    guard let core else {
        return UserDictControlIPC.Response(status: Int32(SUZU_E_NOT_READY.rawValue),
                                           json: "{\"error\":\"输入核心尚未就绪\"}")
    }
    if req.action.hasPrefix("sync.") { return DeviceSync.shared.handle(req) }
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
    default:
        return UserDictControlIPC.Response(status: Int32(SUZU_E_NOT_FOUND.rawValue),
                                           json: "{\"error\":\"未知的控制动作\"}")
    }
}
withExtendedLifetime((server, termination)) {
    NSApplication.shared.run()
}
