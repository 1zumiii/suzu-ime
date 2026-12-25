import Foundation

/// 英文模式无活动计时器：开启后，停在英文模式且十分钟内没有按键活动，自动切回中文模式。
@MainActor
final class EnglishIdleTimer {
    static let shared = EnglishIdleTimer()
    static let timeout: TimeInterval = 600

    private var enabled = false
    private var ascii = false
    private var started = false
    private var lastActivity: Date?
    private var task: Task<Void, Never>?
    private var onTimeout: () -> Void = {}

    func start(onTimeout: @escaping () -> Void) {
        guard !started else { return }
        started = true
        self.onTimeout = onTimeout
        enabled = MacInputPrefs.load().englishIdleRevert
        Subscriptions.add(DistributedNotificationCenter.default(),
                          forName: MacInputPrefs.changedNotification,
                          object: nil, queue: .main) { _ in
            Task { @MainActor in EnglishIdleTimer.shared.reloadPrefs() }
        }
        reschedule()
    }

    func stop() {
        started = false
        task?.cancel()
        task = nil
        lastActivity = nil
        onTimeout = {}
    }

    func reloadPrefs() {
        enabled = MacInputPrefs.load().englishIdleRevert
        if enabled && ascii && lastActivity == nil {
            lastActivity = Date()
        }
        reschedule()
    }

    func update(ascii: Bool, now: Date = Date()) {
        let enteredAscii = ascii && !self.ascii
        self.ascii = ascii
        if !ascii {
            lastActivity = nil
            task?.cancel()
            task = nil
            return
        }
        if enteredAscii || lastActivity == nil {
            lastActivity = now
        }
        reschedule()
    }

    /// 记录一次按键活动；如果距离上次活动已满十分钟，返回 true（由调用方先切回中文）
    @discardableResult
    func noteActivity(now: Date = Date()) -> Bool {
        guard ascii else { return false }
        if Self.isExpired(enabled: enabled, ascii: ascii, lastActivity: lastActivity, now: now) {
            return true
        }
        lastActivity = now
        reschedule()
        return false
    }

    static func isExpired(enabled: Bool, ascii: Bool, lastActivity: Date?, now: Date,
                          timeout: TimeInterval = EnglishIdleTimer.timeout) -> Bool {
        guard enabled, ascii, let lastActivity else { return false }
        return now.timeIntervalSince(lastActivity) >= timeout
    }

    private func reschedule() {
        task?.cancel()
        task = nil
        guard started, enabled, ascii, let since = lastActivity else { return }
        let remaining = max(0, Self.timeout - Date().timeIntervalSince(since))
        let stamp = since
        task = Task { @MainActor [weak self] in
            if remaining > 0 {
                try? await Task.sleep(for: .seconds(remaining))
            }
            guard !Task.isCancelled, let self, self.started, self.enabled, self.ascii,
                  self.lastActivity == stamp else { return }
            self.onTimeout()
        }
    }
}
