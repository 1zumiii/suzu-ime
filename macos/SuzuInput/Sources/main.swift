import AppKit
import InputMethodKit
import os

// 自检：不注册输入法，只确认 Swift → C ABI → librime 这条链路能通
if CommandLine.arguments.contains("--handshake") {
    exit(CoreBridge.runHandshakeCheck() ? 0 : 1)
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
let shared = Bundle.main.bundleURL.appendingPathComponent("Contents/SharedSupport", isDirectory: true)
guard let core = CoreHandle(sharedDataDir: shared.path, userDataDir: support.path, eventCallback: { _, event, _, _ in
    guard event == SUZU_EVENT_AI_STATE_CHANGED else { return }
    Task { @MainActor in SuzuApp.aiStateChanged() }
}) else {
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
withExtendedLifetime((server, termination)) {
    NSApplication.shared.run()
}
