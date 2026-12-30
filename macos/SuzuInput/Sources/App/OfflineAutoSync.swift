import AppKit
import Network
import os
import UserNotifications

/// 决定什么时候自动同步（ime-303）。规则在 OfflineAuto.due，这里只收集情况。
/// 输入法进程不联网也不读密码：到时候在后台启动设置程序做一次，做完它就退出
@MainActor
final class OfflineAutoSync {
    static let shared = OfflineAutoSync()

    private let logger = Logger(subsystem: Bundle.main.bundleIdentifier ?? "Suzu", category: "sync")
    private var userDataDir: URL?
    private var timer: Timer?
    private var network: NWPathMonitor?
    private var online = true
    private var locked = false
    private var wasAway = false
    private var back: Date?
    private var recovered = false
    private var pause = Date.distantPast
    private var jitter = TimeInterval.random(in: 0...600)
    private var running: Process?
    private var edits = 1                    // 有过几次新内容。刚启动时不知道，当作有
    private var synced = 0                   // 同步到了第几次

    func start(userDataDir: URL) {
        guard self.userDataDir == nil else { return }
        self.userDataDir = userDataDir
        back = Date()
        let distributed = DistributedNotificationCenter.default()
        for (name, value) in [("com.apple.screenIsLocked", true), ("com.apple.screenIsUnlocked", false)] {
            Subscriptions.add(distributed, forName: Notification.Name(name), object: nil, queue: .main) { [weak self] _ in
                Task { @MainActor in
                    self?.locked = value
                    self?.check()
                }
            }
        }
        Subscriptions.add(NSWorkspace.shared.notificationCenter, forName: NSWorkspace.didWakeNotification, object: nil, queue: .main) { [weak self] _ in
            Task { @MainActor in self?.returned() }
        }
        let network = NWPathMonitor()
        network.pathUpdateHandler = { [weak self] path in
            let online = path.status == .satisfied
            Task { @MainActor in self?.networkChanged(online) }
        }
        network.start(queue: .global(qos: .utility))
        self.network = network
        let timer = Timer(timeInterval: 60, repeats: true) { [weak self] _ in Task { @MainActor in self?.check() } }
        timer.tolerance = 20
        RunLoop.main.add(timer, forMode: .common)
        self.timer = timer
        returned()
    }

    /// 正在做的那次不打断，它自己会做完
    func stop() {
        timer?.invalidate()
        timer = nil
        network?.cancel()
        network = nil
        userDataDir = nil
    }

    /// 上屏、改词库或蓝牙同步后调用
    func edited() { edits += 1 }

    private func networkChanged(_ now: Bool) {
        defer { online = now }
        guard now, !online else { return }
        recovered = true
        returned()
    }

    private func returned() {
        back = Date()
        DispatchQueue.main.asyncAfter(deadline: .now() + OfflineAuto.settle + 1) { [weak self] in self?.check() }
    }

    private func check() {
        guard let dir = userDataDir, running == nil,
              FileManager.default.fileExists(atPath: dir.appendingPathComponent("suzu_sync/offline_remote.json").path) else { return }
        let now = Date()
        let idle = CGEventSource.secondsSinceLastEventType(.combinedSessionState, eventType: CGEventType(rawValue: ~0)!)
        let away = locked || idle >= OfflineAuto.gap
        if wasAway, !away { returned() }
        wasAway = away
        let moment = OfflineAuto.Moment(now: now, away: away, dirty: edits != synced, composing: SuzuApp.active?.isComposing ?? false,
                                        back: back, recovered: recovered, jitter: jitter)
        if let at = back, !moment.composing, now.timeIntervalSince(at) >= OfflineAuto.settle { back = nil }
        guard online, now >= pause, OfflineAuto.load(from: dir).due(moment) else { return }
        launch(dir)
    }

    private func launch(_ dir: URL) {
        let p = Process(), started = edits
        p.executableURL = Bundle.main.bundleURL.appendingPathComponent("Contents/Helpers/SuzuSettings.app/Contents/MacOS/SuzuSettings")
        p.arguments = ["--sync-offline", dir.path]
        p.standardInput = FileHandle.nullDevice
        p.standardOutput = FileHandle.nullDevice
        p.standardError = FileHandle.nullDevice
        p.qualityOfService = .utility
        p.terminationHandler = { [weak self] p in
            let status = p.terminationReason == .exit ? p.terminationStatus : -1
            Task { @MainActor in self?.finished(status, started) }
        }
        do {
            try p.run()
            running = p
        } catch {
            pause = Date(timeIntervalSinceNow: OfflineAuto.hour)
            logger.error("auto sync did not start: \(error.localizedDescription, privacy: .public)")
        }
    }

    private func finished(_ status: Int32, _ started: Int) {
        running = nil
        recovered = false
        jitter = .random(in: 0...600)
        logger.info("auto sync finished \(status)")
        if status == 0 { synced = started } else { pause = Date(timeIntervalSinceNow: 300) }
        if status == 3 { tell() }
    }

    /// 停下来等用户处理时提示一次。没有通知权限就不打扰，同步页上看得到
    private func tell() {
        Task {
            let center = UNUserNotificationCenter.current()
            guard await center.notificationSettings().authorizationStatus == .authorized else { return }
            let content = UNMutableNotificationContent()
            content.title = String(localized: "WebDAV 同步已暂停")
            content.body = String(localized: "点击打开设置，在同步页查看原因。")
            try? await center.add(UNNotificationRequest(identifier: "suzu.sync.stopped", content: content, trigger: nil))
        }
    }
}
