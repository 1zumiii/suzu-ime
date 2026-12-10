import Foundation

/// 输入期间向系统声明用户发起、延迟敏感的活动，避免推理线程被降级到能效核。
/// 最后一次按键后空闲一段时间就结束活动，输入法常驻时不一直占着高优先级。
@MainActor
enum InputActivity {
    private static let idleSeconds: TimeInterval = 15
    private static var token: NSObjectProtocol?
    private static var endTimer: Timer?

    /// 每个按键调用一次：没有活动就开始，有活动就把结束时间往后推
    static func touch() {
        if token == nil {
            token = ProcessInfo.processInfo.beginActivity(
                options: [.userInitiated, .latencyCritical],
                reason: "Suzu input"
            )
        }
        endTimer?.invalidate()
        endTimer = Timer.scheduledTimer(withTimeInterval: idleSeconds, repeats: false) { _ in
            MainActor.assumeIsolated { end() }
        }
    }

    static func end() {
        endTimer?.invalidate()
        endTimer = nil
        if let token { ProcessInfo.processInfo.endActivity(token) }
        token = nil
    }
}
