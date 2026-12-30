import Foundation

/// 离线同步在输入法进程里的一侧（ime-303）：把设置程序经控制通道发来的 offline.* 转给核心。
/// 这里只合并词库，不联网，联网的部分都在设置程序里。
///
/// 核心做一步可能要几秒。offline.advance 立即返回，设置程序再用 offline.step 来等结果。
final class OfflineHost: @unchecked Sendable {
    /// 每次最多等多久。设置程序没等到会接着再来等
    static let longestWait = 4.0

    private let changed = NSCondition()
    private var run: UInt64 = 0
    private var step: String?             // 最近一步的结果，取走后清掉
    private var progress = ""
    private var interrupted = false

    /// 核心的工作线程上的事件。不是离线同步的返回 false
    func onEvent(_ event: String, _ detail: String) -> Bool {
        guard event.hasPrefix("offline_") else { return false }
        changed.lock()
        defer { changed.unlock() }
        switch event {
        case "offline_step":
            let o = (try? JSONSerialization.jsonObject(with: Data(detail.utf8))) as? [String: Any]
            guard (o?["run"] as? NSNumber)?.uint64Value == run else { return true }   // 旧任务的结果
            step = detail
            changed.broadcast()
        case "offline_progress":
            progress = detail
        default:
            break
        }
        return true
    }

    /// 换核心或退出：正在等的立刻返回，任务由设置程序重新开始
    func interrupt() {
        changed.lock()
        interrupted = true
        changed.broadcast()
        changed.unlock()
    }

    func handle(_ req: UserDictControlIPC.Request, _ service: SyncHandle) -> UserDictControlIPC.Response {
        if req.action == "offline.step" { return wait(req.run ?? 0) }
        return service.use { call(req, $0.core.library.api, $0.raw) } ?? Self.reply(SUZU_E_NOT_READY)
    }

    private func call(_ req: UserDictControlIPC.Request, _ api: UnsafePointer<SuzuCoreApi>, _ h: OpaquePointer) -> UserDictControlIPC.Response {
        let f = api.pointee
        func text(_ body: (UnsafeMutablePointer<UnsafeMutablePointer<CChar>?>) -> SuzuStatus?) -> UserDictControlIPC.Response {
            var out: UnsafeMutablePointer<CChar>?
            let status = body(&out) ?? SUZU_E_NOT_IMPLEMENTED
            defer { if let out { f.suzu_string_free(out) } }
            return Self.reply(status, out.map { String(cString: $0) })
        }
        switch req.action {
        case "offline.state":
            return text { f.suzu_sync_offline_status_json?(h, $0) }
        case "offline.create":
            return Self.reply(f.suzu_sync_offline_create?(h))
        case "offline.join":
            return Self.reply(f.suzu_sync_offline_join?(h, req.text ?? ""))
        case "offline.leave":
            return Self.reply(f.suzu_sync_offline_leave?(h))
        case "offline.code":
            let r = text { f.suzu_sync_offline_code?(h, $0) }
            return r.status == 0 ? Self.reply(SUZU_OK, Self.json(["code": r.json])) : r
        case "offline.set":
            return Self.reply(f.suzu_sync_offline_set?(h, req.body ?? "{}"))
        case "offline.invite":
            let o = (try? JSONSerialization.jsonObject(with: Data((req.body ?? "").utf8))) as? [String: String] ?? [:]
            let r = text { f.suzu_sync_offline_invite?(h, o["service"] ?? "", o["address"] ?? "", o["account"] ?? "", $0) }
            return r.status == 0 ? Self.reply(SUZU_OK, Self.json(["text": r.json])) : r
        case "offline.begin":
            let r = text { f.suzu_sync_offline_begin?(h, req.body ?? "{}", $0) }
            guard r.status == 0 else { return r }
            let plan = (try? JSONSerialization.jsonObject(with: Data(r.json.utf8))) as? [String: Any]
            changed.lock()
            run = (plan?["run"] as? NSNumber)?.uint64Value ?? 0
            step = nil
            progress = ""
            interrupted = false
            changed.unlock()
            return r
        case "offline.advance":
            // 先清掉上一步的结果再发起：很快做完时，事件可能在调用返回前就到了
            changed.lock()
            step = nil
            changed.unlock()
            return Self.reply(f.suzu_sync_offline_advance?(h, req.run ?? 0, req.body ?? "{}"))
        case "offline.end":
            return Self.reply(f.suzu_sync_offline_end?(h, req.run ?? 0, req.text ?? ""))
        default:
            return Self.reply(SUZU_E_NOT_FOUND)
        }
    }

    /// 等一步做完。还没做完时返回 {"pending":true}，附上进度。任务已经不在时返回 NOT_FOUND
    private func wait(_ id: UInt64) -> UserDictControlIPC.Response {
        changed.lock()
        defer { changed.unlock() }
        let deadline = Date(timeIntervalSinceNow: Self.longestWait)
        while id == run, !interrupted {
            if let step {
                self.step = nil
                return Self.reply(SUZU_OK, step)
            }
            if !changed.wait(until: deadline) {
                return Self.reply(SUZU_OK, progress.isEmpty ? "{\"pending\":true}" : "{\"pending\":true," + progress.dropFirst())
            }
        }
        return Self.reply(SUZU_E_NOT_FOUND)
    }

    private static func reply(_ status: SuzuStatus?, _ json: String? = nil) -> UserDictControlIPC.Response {
        .init(status: Int32((status ?? SUZU_E_NOT_IMPLEMENTED).rawValue), json: json ?? "{}")
    }

    private static func json(_ o: [String: String]) -> String {
        (try? JSONEncoder().encode(o)).map { String(decoding: $0, as: UTF8.self) } ?? "{}"
    }
}
