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

guard CoreBridge.handshake().status == SUZU_OK else {
    fatalError("Suzu Input Core 的 ABI 版本与前端不一致")
}

let support = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0]
    .appendingPathComponent("Suzu", isDirectory: true)
do {
    try FileManager.default.createDirectory(at: support, withIntermediateDirectories: true)
} catch {
    Logger(subsystem: Bundle.main.bundleIdentifier ?? "Suzu", category: "startup")
        .error("Could not create the Suzu user directory: \(error.localizedDescription)")
    exit(EXIT_FAILURE)
}


// C 事件回调由 input-core 的后台 EventQueue 线程触发，必须显式 nonisolated，
// 否则 Swift 6 会按 main.swift 顶层上下文推断为 @MainActor 并在后台线程触发 SIGTRAP。
nonisolated private func coreEventTrampoline(
    _: UnsafeMutableRawPointer?,
    _ event: SuzuEventType,
    _: OpaquePointer?,
    _ detail: UnsafePointer<CChar>?
) {
    let detailStr = detail.map { String(cString: $0) }
    DispatchQueue.main.async {
        MainActor.assumeIsolated {
            SuzuApp.handleCoreEvent(event, detail: detailStr)
        }
    }
}

SuzuApp.userDataURL = support
let shared = Bundle.main.bundleURL.appendingPathComponent("Contents/SharedSupport", isDirectory: true)
guard let core = CoreHandle(sharedDataDir: shared.path, userDataDir: support.path, eventCallback: coreEventTrampoline) else {
    Logger(subsystem: Bundle.main.bundleIdentifier ?? "Suzu", category: "startup").error("Could not initialize Suzu Input Core")
    exit(EXIT_FAILURE)
}
SuzuApp.core = core

// Process termination can arrive while IMK is awaiting a host reply on the main thread.
let termination = core.handleSIGTERM()

let connectionName = Bundle.main.infoDictionary?["InputMethodConnectionName"] as? String ?? "izumiii.suzu.inputmethod.Suzu_Connection"
guard let server = IMKServer(name: connectionName, bundleIdentifier: Bundle.main.bundleIdentifier) else {
    fatalError("无法创建 IMKServer")
}
SuzuApp.observeHostChanges()
SuzuApp.aiStateChanged()
AccessibilityStatusReporter.shared.start(userDataDir: support)
GlyphScanner.startIfNeeded(userDataDir: support)
UpdateNotifier.shared.start(userDataDir: support)
withExtendedLifetime((server, termination)) {
    NSApplication.shared.run()
}
