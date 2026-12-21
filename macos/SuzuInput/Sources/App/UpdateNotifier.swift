import Foundation
import os
import UserNotifications

// MARK: - 后台低频更新检查与温和通知

@MainActor
final class UpdateNotifier {
    static let shared = UpdateNotifier()

    private let logger = Logger(subsystem: Bundle.main.bundleIdentifier ?? "Suzu", category: "updater")
    private var started = false
    private var timer: Timer?
    private var userDataDir: URL?

    private(set) var availableRelease: GitHubReleaseInfo?

    func start(userDataDir: URL) {
        guard !started else { return }
        started = true
        self.userDataDir = userDataDir
        NetworkRoutes.shared.bind(userDataDir: userDataDir)
        refreshCachedBadge()

        // 监听设置应用更新状态变化（例如用户点了跳过、开关或手动检查）
        DistributedNotificationCenter.default().addObserver(
            forName: AppUpdater.stateChangedNotification, object: nil, queue: .main
        ) { [weak self] _ in
            Task { @MainActor in self?.refreshCachedBadge() }
        }

        // 启动后延迟 30 秒再做第一次节流检查，不拖慢冷启动
        DispatchQueue.main.asyncAfter(deadline: .now() + 30) { [weak self] in
            self?.checkIfDue()
        }
        // 进程长驻时每 6 小时轮询一次是否到达每日检查窗口
        timer = Timer.scheduledTimer(withTimeInterval: 6 * 3600, repeats: true) { [weak self] _ in
            Task { @MainActor in self?.checkIfDue() }
        }
    }

    func refreshCachedBadge() {
        guard let dir = userDataDir else { return }
        let state = UpdateState.load(from: dir)
        availableRelease = AppUpdater.hasAvailableUpdate(state: state)
    }

    private func checkIfDue() {
        guard let dir = userDataDir else { return }
        let state = UpdateState.load(from: dir)
        let now = Date()
        guard AppUpdater.shouldAutoCheck(state: state, now: now) else { return }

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
                content.body = String(localized: "打开「Suzu 设置 → 关于」即可下载安装。")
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
