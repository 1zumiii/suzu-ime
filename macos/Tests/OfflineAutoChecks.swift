import Foundation

/// 自动同步的测试（ime-303）：何时该做，以及后台任务与用户操作怎么互相让路
extension OfflineChecks {
    static func autoRules() throws {
        let start = Date(timeIntervalSince1970: 2_000_000_000)
        func at(_ minutes: Double) -> Date { start.addingTimeInterval(minutes * 60) }
        func m(_ minutes: Double, away: Bool = false, dirty: Bool = false, composing: Bool = false, back: Double? = nil, recovered: Bool = false,
               jitter: TimeInterval = 0) -> OfflineAuto.Moment {
            .init(now: at(minutes), away: away, dirty: dirty, composing: composing, back: back.map(at), recovered: recovered, jitter: jitter)
        }
        var s = OfflineAuto()
        s.last = start
        // 离开
        try check(!s.due(m(5, away: true, dirty: true)) && s.due(m(10, away: true, dirty: true)), "离开时不满 10 分钟，到点再补")
        try check(!s.due(m(600, away: true)), "没有新内容时，离开后不联网")
        // 回来
        try check(!s.due(m(20, back: 19.9)) && s.due(m(20, back: 19.7)), "回来后等网络接通再检查")
        try check(!s.due(m(5, back: 4)), "刚检查过就不再检查")
        try check(!s.due(m(20, composing: true, back: 19)), "正在输入时不开始")
        // 一直在用
        try check(!s.due(m(59, dirty: true)) && s.due(m(60)) && !s.due(m(65, jitter: 600)) && s.due(m(70, jitter: 600)), "一直在用时每小时一次，各台错开")
        try check(s.due(m(-5)), "系统时间往回调过时不会一直等")
        try check(OfflineAuto().due(m(0)), "从没同步过")
        // 当天上传太多
        s.day = OfflineAuto.day(of: start)
        s.uploads = OfflineAuto.busyDay
        try check(!s.due(m(30, away: true, dirty: true)) && s.due(m(60, away: true, dirty: true)), "当天上传太多后每小时一次")
        s.day = "2000-1-1"
        try check(s.due(m(30, away: true, dirty: true)), "到第二天恢复")
        // 失败后
        s.failure = "network"
        s.notBefore = at(90)
        try check(!s.due(m(70)) && s.due(m(70, recovered: true)) && s.due(m(90)), "断网后等网络恢复或到时间")
        s.failure = "busy"
        try check(!s.due(m(70, recovered: true)), "被限流时，网络恢复也要等")
        s.notBefore = nil
        s.needsUser = true
        try check(!s.due(m(600)), "等用户处理时不再自动同步")
        s.needsUser = false
        s.on = false
        try check(!s.due(m(600)), "关掉后不再自动同步")
    }

    static func autoSync(in root: URL) throws {
        let shared = try fixture(in: root), a = try Device(root.appendingPathComponent("a"), shared: shared)
        let dav = DavFolder(account: "alice", password: "pw"), server = TestServer(dav.answer)
        func auto() -> OfflineAuto { OfflineAuto.load(from: a.dir) }
        try check(a.actions.background() == .skipped && server.requests.isEmpty, "没有开启时什么都不做")
        let draft = OfflineDraft(service: "webdav", address: "http://127.0.0.1:\(server.port)/dav/", account: "alice", password: "pw", allowsHTTP: true)
        try check(a.actions.set(up: draft, .create(evenIfFound: false)) == .done(note: nil), "新建")

        try a.type("xing", "星")
        try check(a.actions.background() == .done && dav.names.count == 1 && auto().uploads == 1 && auto().last != nil, "后台上传")
        try check(a.actions.background() == .done && auto().uploads == 1, "没有新内容时不算上传")
        a.actions.change { $0.on = false }
        server.forget()
        try check(a.actions.background() == .skipped && server.requests.isEmpty, "关掉后不联网")
        a.actions.change { $0.on = true }

        // 拿着锁时后台不开始；用户的操作会让后台停下
        do {
            let lock = OfflineLock(a.dir)
            try check(lock != nil && a.actions.background() == .skipped && server.requests.isEmpty, "已有任务时后台直接退出")
            withExtendedLifetime(lock) {}
        }
        let entered = DispatchSemaphore(value: 0), ended = DispatchSemaphore(value: 0)
        server.respond { r in
            entered.signal()
            return .init(stall: true)
        }
        nonisolated(unsafe) var result: OfflineActions.Background?
        let actions = a.actions
        Thread.detachNewThread { result = actions.background(); ended.signal() }
        entered.wait()
        server.respond(dav.answer)
        let began = Date(), done = a.actions.perform(.sync)
        ended.wait()
        try check(done?.ok == true && result == .skipped && Date().timeIntervalSince(began) < 5, "手动同步时后台让路")
        try check(auto().failure.isEmpty && !auto().needsUser && !OfflineLock.isAsked(a.dir), "让路不算失败，也不影响之后")
        try check(a.actions.background() == .done, "之后照常自动同步")

        // 到时间还没做完
        server.respond { _ in .init(stall: true) }
        try check(a.actions.background(limit: 0.3) == .failed && auto().failure == "network" && auto().notBefore != nil, "超时按断网处理")

        // 被限流：手动也要等
        server.respond { _ in .status(429, ["Retry-After": "120"]) }
        try check(a.actions.background() == .failed && auto().failure == "busy", "被限流")
        server.forget()
        let refused = a.actions.perform(.sync)
        try check(refused?.failure == "busy" && (100...120).contains(refused?.retry_after ?? 0) && server.requests.isEmpty, "限流期间手动同步不发请求")
        a.actions.change { $0.notBefore = nil }

        // 密码不对：停下等用户，改好后恢复
        server.respond { _ in .status(401, ["WWW-Authenticate": "Basic realm=\"test\""]) }
        try check(a.actions.background() == .needsUser && auto().needsUser, "密码不对时停下")
        server.forget()
        try check(a.actions.background() == .skipped && server.requests.isEmpty, "停下后不再尝试登录")
        server.respond(dav.answer)
        try check(a.actions.set(up: draft, .edit) == .done(note: nil) && !auto().needsUser && a.actions.background() == .done, "改好设置后恢复")
    }
}
