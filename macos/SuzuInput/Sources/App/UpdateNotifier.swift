import AppKit
import Foundation
import os
import UserNotifications

// MARK: - 后台低频更新检查与温和通知

@MainActor
final class UpdateNotifier: NSObject, UNUserNotificationCenterDelegate {
    static let shared = UpdateNotifier()

    private let logger = Logger(subsystem: Bundle.main.bundleIdentifier ?? "Suzu", category: "updater")
    private var started = false
    private var timer: Timer?
    private var userDataDir: URL?

    private(set) var availableRelease: GitHubReleaseInfo?

    /// 已经排队的检查看到 userDataDir 为空就跳过
    func stop() {
        timer?.invalidate()
        timer = nil
        userDataDir = nil
        started = false
        let center = UNUserNotificationCenter.current()
        if center.delegate === self { center.delegate = nil }
    }

    func start(userDataDir: URL) {
        guard !started else { return }
        started = true
        self.userDataDir = userDataDir
        NetworkRoutes.shared.bind(userDataDir: userDataDir)
        UNUserNotificationCenter.current().delegate = self
        refreshCachedBadge()

        // 监听设置应用更新状态变化（例如用户点了跳过、开关或手动检查）
        Subscriptions.add(DistributedNotificationCenter.default(),
            forName: AppUpdater.stateChangedNotification, object: nil, queue: .main
        ) { [weak self] _ in
            Task { @MainActor in self?.refreshCachedBadge() }
        }

        // 电脑从睡眠唤醒后延迟 15 秒补查（距上次检查满 2 小时才联网）
        Subscriptions.add(NSWorkspace.shared.notificationCenter,
            forName: NSWorkspace.didWakeNotification, object: nil, queue: .main
        ) { [weak self] _ in
            DispatchQueue.main.asyncAfter(deadline: .now() + 15) { [weak self] in
                self?.checkIfDue(interval: AppUpdater.wakeCheckInterval)
            }
        }

        // 启动后延迟 30 秒再做第一次节流检查，不拖慢冷启动
        DispatchQueue.main.asyncAfter(deadline: .now() + 30) { [weak self] in
            self?.checkIfDue()
        }
        // 进程长驻时每小时轮询一次，由 AppUpdater.shouldAutoCheck 按 6 小时判断到期，避免卡边界隔次跳过
        timer = Timer.scheduledTimer(withTimeInterval: 3600, repeats: true) { [weak self] _ in
            Task { @MainActor in self?.checkIfDue() }
        }
    }

    nonisolated func userNotificationCenter(
        _ center: UNUserNotificationCenter,
        willPresent notification: UNNotification
    ) async -> UNNotificationPresentationOptions {
        [.banner, .list]
    }

    nonisolated func userNotificationCenter(
        _ center: UNUserNotificationCenter,
        didReceive response: UNNotificationResponse
    ) async {
        let id = response.notification.request.identifier
        if id == "suzu.sync.stopped" { return await MainActor.run { SuzuApp.openSettingsApp() } }
        guard id.hasPrefix("suzu.update.") else { return }
        await MainActor.run {
            SuzuApp.openSettingsApp(showUpdate: true)
        }
    }

    func refreshCachedBadge() {
        guard let dir = userDataDir else { return }
        let state = UpdateState.load(from: dir)
        availableRelease = AppUpdater.hasAvailableUpdate(state: state)
    }

    private func checkIfDue(interval: TimeInterval = AppUpdater.checkInterval) {
        guard let dir = userDataDir else { return }
        let state = UpdateState.load(from: dir)
        let now = Date()
        guard AppUpdater.shouldAutoCheck(state: state, now: now, interval: interval) else { return }

        // 重载磁盘上的线路偏好，用户在设置里改完线路后无需重登即可生效
        NetworkRoutes.shared.bind(userDataDir: dir)
        let current = AppUpdater.currentVersion
        Task.detached(priority: .utility) { [weak self] in
            do {
                let latest = try await AppUpdater.fetchLatestRelease(currentVersion: current)
                await MainActor.run {
                    self?.handleResult(latest: latest, userDataDir: dir, current: current)
                }
            } catch {
                // 后台检查静默失败，不打扰用户
                let msg = error.localizedDescription
                await MainActor.run {
                    self?.logger.debug("Background update check skipped: \(msg)")
                }
            }
        }
    }

    private func handleResult(latest: GitHubReleaseInfo?, userDataDir: URL, current: SemanticVersion) {
        let now = Date()
        var state = UpdateState.load(from: userDataDir)
        state.lastCheckedAt = now
        state.cachedLatest = latest

        let shouldSend = latest.map { AppUpdater.shouldNotify(release: $0, current: current, state: state, now: now) } ?? false
        if shouldSend, let rel = latest {
            state.lastNotifiedVersion = rel.version.description
            state.lastNotifiedAt = now
        }
        state.save(to: userDataDir)
        availableRelease = AppUpdater.hasAvailableUpdate(state: state, current: current)
        AppUpdater.postStateChanged()

        if shouldSend, let rel = latest {
            deliverSystemNotification(for: rel)
        }
    }

    private func deliverSystemNotification(for release: GitHubReleaseInfo) {
        let ver = release.version.description
        Task { @MainActor [weak self] in
            let center = UNUserNotificationCenter.current()
            do {
                let granted = try await center.requestAuthorization(options: [.alert])
                guard granted else { return }
                let content = UNMutableNotificationContent()
                content.title = String(localized: "Suzu 有新版本 v\(ver)")
                content.body = String(localized: "点击查看更新说明并下载安装。")
                let req = UNNotificationRequest(
                    identifier: "suzu.update.\(ver)",
                    content: content,
                    trigger: nil
                )
                try await center.add(req)
            } catch {
                self?.logger.debug("Notification delivery failed: \(error.localizedDescription)")
            }
        }
    }
}

extension SuzuApp {
    static func openSettingsApp(showUpdate: Bool = false) {
        let log = Logger(subsystem: Bundle.main.bundleIdentifier ?? "Suzu", category: "settings")
        let helperURL = Bundle.main.bundleURL
            .appendingPathComponent("Contents/Helpers/SuzuSettings.app", isDirectory: true)
        guard FileManager.default.fileExists(atPath: helperURL.path) else {
            log.error("SuzuSettings.app not found at \(helperURL.path)")
            active?.showNotice("未找到 Suzu 设置应用", duration: 1.8)
            return
        }
        let config = NSWorkspace.OpenConfiguration()
        config.activates = true
        if showUpdate {
            config.arguments = ["--show-update"]
        }
        NSWorkspace.shared.openApplication(at: helperURL, configuration: config) { _, error in
            if let error {
                Task { @MainActor in
                    log.error("Failed to open SuzuSettings.app: \(error.localizedDescription)")
                    active?.showNotice("无法打开 Suzu 设置", duration: 1.8)
                }
            } else if showUpdate {
                AppUpdater.postOpenUpdateSheet()
            }
        }
    }
}
