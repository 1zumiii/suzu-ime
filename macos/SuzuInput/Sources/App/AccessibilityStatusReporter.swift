import ApplicationServices
import Foundation

enum SuzuNotifications {
    static let deploy = Notification.Name("izumiii.suzu.inputmethod.Suzu.deploy")
    static let sync = Notification.Name("izumiii.suzu.inputmethod.Suzu.sync")
    static let settingsChanged = Notification.Name("izumiii.suzu.inputmethod.Suzu.settingsChanged")
    static let requestAccessibility = Notification.Name("izumiii.suzu.inputmethod.Suzu.requestAccessibility")
}

/// 辅助功能授权属于输入法进程，设置 App 查不到。这里定时把状态写进用户目录，供引导页和诊断页读取。
@MainActor
final class AccessibilityStatusReporter {
    static let shared = AccessibilityStatusReporter()
    static let fileName = "suzu_ax_status.txt"

    private var timer: Timer?
    private var last: Bool?
    private var url: URL?

    func start(userDataDir: URL) {
        url = userDataDir.appendingPathComponent(Self.fileName)
        report()
        timer = Timer.scheduledTimer(withTimeInterval: 2, repeats: true) { _ in
            MainActor.assumeIsolated { AccessibilityStatusReporter.shared.report() }
        }
        // 授权条目要由输入法进程自己申请，系统才会按当前签名登记；手动添加的旧条目签名对不上时开关无效。
        Subscriptions.add(DistributedNotificationCenter.default(),
            forName: SuzuNotifications.requestAccessibility, object: nil, queue: .main
        ) { _ in
            MainActor.assumeIsolated { AccessibilityStatusReporter.shared.requestAccess() }
        }
    }

    func stop() {
        timer?.invalidate()
        timer = nil
    }

    func requestAccess() {
        // kAXTrustedCheckOptionPrompt 的值；直接引用这个全局变量过不了 Swift 6 的并发检查。
        let options = ["AXTrustedCheckOptionPrompt": true] as CFDictionary
        _ = AXIsProcessTrustedWithOptions(options)
        report()
    }

    private func report() {
        let trusted = AXIsProcessTrusted()
        guard trusted != last, let url else { return }
        last = trusted
        try? (trusted ? "1\n" : "0\n").write(to: url, atomically: true, encoding: .utf8)
    }
}
