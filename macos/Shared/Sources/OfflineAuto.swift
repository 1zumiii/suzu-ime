import Foundation

/// 自动同步的记录（ime-303），存在 suzu_sync 里，不含密码。设置程序写，输入法进程读
struct OfflineAuto: Codable, Equatable, Sendable {
    var on = true
    var last: Date?                          // 上次完整同步
    var failure = ""                         // 上次失败的代号，成功后清空
    var failures = 0                         // 连续失败几次
    var notBefore: Date?                     // 这之前不自动重试
    var needsUser = false                    // 等用户处理，不再自动同步
    var day = ""                             // uploads 是哪一天的
    var uploads = 0                          // 当天自动上传了几次

    static let gap: TimeInterval = 600       // 两次自动同步至少间隔多久
    static let hour: TimeInterval = 3600     // 一直在用时的间隔，也是当天上传太多后的间隔
    static let busyDay = 24                  // 当天自动上传满这么多次后放慢
    static let settle: TimeInterval = 15     // 回到电脑后等网络接通

    static func file(in userDataDir: URL) -> URL { userDataDir.appendingPathComponent("suzu_sync/offline_auto.json") }

    static func load(from userDataDir: URL) -> OfflineAuto {
        (try? Data(contentsOf: file(in: userDataDir))).flatMap { try? JSONDecoder().decode(OfflineAuto.self, from: $0) } ?? OfflineAuto()
    }

    func save(to userDataDir: URL) {
        try? JSONEncoder().encode(self).write(to: Self.file(in: userDataDir), options: .atomic)
    }

    static func day(of date: Date) -> String {
        let c = Calendar.current.dateComponents([.year, .month, .day], from: date)
        return "\(c.year ?? 0)-\(c.month ?? 0)-\(c.day ?? 0)"
    }

    /// 某一刻的情况
    struct Moment {
        var now: Date
        var away: Bool                       // 锁屏，或很久没有操作
        var dirty: Bool                      // 上次同步后有新内容
        var composing = false
        var back: Date?                      // 刚回到电脑或刚恢复网络的时刻
        var recovered = false                // 上次失败后网络恢复过
        var jitter: TimeInterval = 0         // 错开各台设备
    }

    /// 离开时上传，回来时下载，一直在用则每小时一次
    func due(_ m: Moment) -> Bool {
        guard on, !needsUser else { return false }
        if let notBefore, m.now < notBefore, !(m.recovered && failure == "network") { return false }
        let since = last.map { m.now.timeIntervalSince($0) } ?? .infinity
        guard since >= 0 else { return true }                             // 系统时间往回调过
        let gap = day == Self.day(of: m.now) && uploads >= Self.busyDay ? Self.hour : Self.gap
        if m.away { return m.dirty && since >= gap }
        if m.composing { return false }
        if let back = m.back, m.now.timeIntervalSince(back) >= Self.settle, since >= gap { return true }
        return since >= Self.hour + m.jitter
    }
}
