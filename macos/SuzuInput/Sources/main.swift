import AppKit
import InputMethodKit

// 自检：不注册输入法，只确认 Swift → C ABI → librime 这条链路能通
if CommandLine.arguments.contains("--handshake") {
    exit(CoreBridge.runHandshakeCheck() ? 0 : 1)
}

guard CoreBridge.handshake().status == SUZU_OK else {
    fatalError("Suzu Input Core 的 ABI 版本与前端不一致")
}

// 用户目录、共享数据目录与部署流程由 T4、T2 定稿，这里先用占位路径
let support = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0]
    .appendingPathComponent("Suzu", isDirectory: true)
try? FileManager.default.createDirectory(at: support, withIntermediateDirectories: true)
SuzuApp.core = CoreHandle(
    sharedDataDir: Bundle.main.resourceURL?.appendingPathComponent("SharedSupport").path ?? support.path,
    userDataDir: support.path)

let connectionName = Bundle.main.infoDictionary?["InputMethodConnectionName"] as? String ?? "izumiii.suzu.inputmethod.Suzu_Connection"
guard let server = IMKServer(name: connectionName, bundleIdentifier: Bundle.main.bundleIdentifier) else {
    fatalError("无法创建 IMKServer")
}
withExtendedLifetime(server) {
    NSApplication.shared.run()
}
