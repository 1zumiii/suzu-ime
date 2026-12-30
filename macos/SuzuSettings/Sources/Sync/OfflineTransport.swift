import Foundation

/// 同一时间只有一个搬运任务。后开始的任务会让核心作废前一个，所以整个任务期间都要拿着这把锁（ime-303）
final class OfflineLock {
    private let fd: Int32

    private static func path(_ dir: URL, _ ext: String) -> String { dir.appendingPathComponent("suzu_sync/offline_transport.\(ext)").path }

    /// 别的任务拿着时返回 nil。进程退出时系统会放开
    init?(_ userDataDir: URL) {
        try? FileManager.default.createDirectory(at: userDataDir.appendingPathComponent("suzu_sync"), withIntermediateDirectories: true)
        let fd = open(Self.path(userDataDir, "lock"), O_RDWR | O_CREAT | O_CLOEXEC, 0o600)
        guard fd >= 0 else { return nil }
        guard flock(fd, LOCK_EX | LOCK_NB) == 0 else { close(fd); return nil }
        self.fd = fd
    }

    deinit { close(fd) }

    /// 用户的操作优先：请后台任务让路，等它放开
    static func forUser(_ userDataDir: URL, patience: TimeInterval = 5) -> OfflineLock? {
        let deadline = Date(timeIntervalSinceNow: patience)
        defer { stopAsking(userDataDir) }
        while true {
            if let lock = OfflineLock(userDataDir) { return lock }
            guard Date() < deadline else { return nil }
            FileManager.default.createFile(atPath: path(userDataDir, "yield"), contents: nil)
            Thread.sleep(forTimeInterval: 0.1)
        }
    }

    static func isAsked(_ userDataDir: URL) -> Bool { FileManager.default.fileExists(atPath: path(userDataDir, "yield")) }
    static func stopAsking(_ userDataDir: URL) { unlink(path(userDataDir, "yield")) }
}

extension OfflineActions {
    /// 用户发起的任务。没有服务设置或密码时返回 nil
    func perform(_ task: OfflineTask, force: Bool = false, handle: (OfflineRunner) -> Void = { _ in }) -> OfflineOutcome? {
        guard let (runner, server) = runner() else { return nil }
        handle(runner)
        let auto = OfflineAuto.load(from: userDataDir), rest = auto.notBefore?.timeIntervalSinceNow ?? 0
        if auto.failure == "busy", rest > 0 { return OfflineOutcome(failure: "busy", retry_after: Int(rest.rounded(.up))) }
        guard let lock = OfflineLock.forUser(userDataDir) else { return OfflineOutcome(busy: true) }
        return withExtendedLifetime(lock) {
            let r = runner.run(task, server: server, force: force)
            record(r)
            return r
        }
    }

    /// 后台做一次普通同步。只由输入法进程启动，见 OfflineAutoSync
    enum Background: Int32 {
        case done = 0, failed = 1, skipped = 2, needsUser = 3
    }

    func background(limit: TimeInterval = 300) -> Background {
        guard let lock = OfflineLock(userDataDir) else { return .skipped }
        return withExtendedLifetime(lock) {
            OfflineLock.stopAsking(userDataDir)
            let before = OfflineAuto.load(from: userDataDir)
            guard before.on, !before.needsUser, RemoteService.load(from: userDataDir) != nil else { return .skipped }
            guard let (runner, server) = runner() else {
                change { $0.notBefore = Date(timeIntervalSinceNow: OfflineAuto.hour) }   // 钥匙串暂时读不了，或用户删了密码
                return .failed
            }
            let watch = Watch(), deadline = Date(timeIntervalSinceNow: limit), dir = userDataDir
            Thread.detachNewThread {
                while !watch.isOver {
                    if OfflineLock.isAsked(dir) { watch.end(.asked) } else if Date() >= deadline { watch.end(.late) }
                    if watch.isOver { return runner.cancel() }
                    Thread.sleep(forTimeInterval: 0.1)
                }
            }
            let uploaded = uploadTime()
            var r = runner.run(.sync, server: server)
            watch.end(.finished)
            if r.failure == "cancelled" {
                if watch.reason == .asked { return .skipped }
                r.failure = "network"
            }
            guard !r.busy else { return .skipped }
            record(r, uploaded: uploadTime() != uploaded)
            let after = OfflineAuto.load(from: userDataDir)
            return after.needsUser ? .needsUser : after.failure.isEmpty && r.error.isEmpty ? .done : .failed
        }
    }

    private func uploadTime() -> Date? { (try? core.state())?.current.first(where: \.isSelf)?.uploaded }

    func change(_ body: (inout OfflineAuto) -> Void) {
        var s = OfflineAuto.load(from: userDataDir)
        body(&s)
        s.save(to: userDataDir)
    }

    /// uploaded：自动同步这次上传了
    func record(_ r: OfflineOutcome, uploaded: Bool = false, now: Date = Date()) {
        guard !r.busy, r.failure != "cancelled" else { return }
        change { s in
            if uploaded {
                let today = OfflineAuto.day(of: now)
                if s.day != today { (s.day, s.uploads) = (today, 0) }
                s.uploads += 1
            }
            if r.moved {
                (s.failure, s.needsUser) = ("moved", true)
            } else if !r.failure.isEmpty {
                s.failures += 1
                s.failure = r.failure
                let wait = suzu_remote_retry(r.failure, Int32(clamping: r.retry_after), Int32(clamping: s.failures))
                s.needsUser = wait < 0
                s.notBefore = wait < 0 ? nil : now.addingTimeInterval(TimeInterval(wait))
            } else if !r.error.isEmpty {
                s.notBefore = now.addingTimeInterval(300)                  // 本机的原因，例如正在换核心
            } else {
                (s.last, s.failure, s.failures, s.notBefore, s.needsUser) = (now, "", 0, nil, false)
            }
        }
    }

    /// 为什么停下。由看守的线程和做同步的线程共用
    private final class Watch: @unchecked Sendable {
        enum Reason { case finished, asked, late }
        private let lock = NSLock()
        private var value: Reason?
        var reason: Reason? { lock.withLock { value } }
        var isOver: Bool { reason != nil }
        func end(_ r: Reason) { lock.withLock { if value == nil { value = r } } }
    }
}
