import Foundation

/// 核心一侧的离线同步（ime-303），经控制通道在输入法进程里执行。都会阻塞，在后台线程调用
struct OfflineCore: Sendable {
    /// SuzuStatus 的取值，见 suzu_core.h
    enum Status: Int32 {
        case ok = 0, already = 1, busy = 3, notFound = 4, io = 5, invalid = 6, unsupported = 7
    }

    struct Failure: Error, Equatable {
        let status: Status?                  // nil：没连上输入法
    }

    let userDataDir: URL

    @discardableResult
    func call(_ req: UserDictControlIPC.Request) throws -> [String: Any] {
        guard case .success(let r) = UserDictControlIPC.send(request: req, userDataDir: userDataDir) else { throw Failure(status: nil) }
        guard r.status == 0 else { throw Failure(status: Status(rawValue: r.status) ?? .unsupported) }
        return (try? JSONSerialization.jsonObject(with: Data(r.json.utf8))) as? [String: Any] ?? [:]
    }

    func state() throws -> OfflineState { OfflineState(try call(.init(action: "offline.state"))) }
    func create() throws { try call(.init(action: "offline.create")) }
    func join(_ code: String) throws { try call(.init(action: "offline.join", text: code)) }
    func leave() throws { try call(.init(action: "offline.leave")) }
    func code() throws -> String { try call(.init(action: "offline.code"))["code"] as? String ?? "" }
    func set(_ part: OfflinePart, _ on: Bool) throws { try call(.init(action: "offline.set", body: "{\"\(part.rawValue)\":\(on)}")) }

    func invite(_ v: RemoteService) throws -> String {
        let body = try JSONEncoder().encode(["service": v.service, "address": v.address, "account": v.account])
        return try call(.init(action: "offline.invite", body: String(decoding: body, as: UTF8.self)))["text"] as? String ?? ""
    }
}

/// 粘贴来的内容：整段加入信息，或只有同步码
struct OfflineInvite: Equatable, Sendable {
    var service = "", address = "", account = ""
    let code: String

    /// 抄错或没复制完整时返回 nil
    static func parse(_ text: String) -> OfflineInvite? {
        var out: UnsafeMutablePointer<CChar>?
        guard suzu_sync_offline_parse_invite(text, &out) == SUZU_OK, let out else { return nil }
        defer { suzu_string_free(out) }
        guard let o = (try? JSONSerialization.jsonObject(with: Data(String(cString: out).utf8))) as? [String: String], let code = o["code"] else { return nil }
        return OfflineInvite(service: o["service"] ?? "", address: o["address"] ?? "", account: o["account"] ?? "", code: code)
    }
}

/// 一次任务，对应 folder_protocol.h 的 Task
enum OfflineTask: Equatable, Sendable {
    case sync, rotate, cleanOld, remove(slot: String)

    func json(force: Bool) -> String {
        let name = switch self {
        case .sync: "sync"
        case .rotate: "rotate"
        case .cleanOld: "clean_old"
        case .remove: "remove_device"
        }
        var o: [String: Any] = ["task": name, "force": force]
        if case .remove(let slot) = self { o["slot"] = slot }
        return (try? JSONSerialization.data(withJSONObject: o)).map { String(decoding: $0, as: UTF8.self) } ?? "{}"
    }
}

/// 一次任务的结果
struct OfflineOutcome: Decodable, Equatable, Sendable {
    var ok = false, busy = false, moved = false
    var failure = ""                         // 远端错误的代号
    var retry_after = 0
    var error = ""                           // 核心给的原因
    var blocked = ""                         // 内容还没合并的设备，换行分隔
}

/// 保存前检查的结果
struct OfflineProbe: Decodable, Equatable, Sendable {
    var error = "", detail = "", step = "list"
    var left_over = false
    var spaces = 0
}

/// 把共享的搬运代码、网络和核心接到一起。都会阻塞，在后台线程调用
final class OfflineRunner: @unchecked Sendable {
    private let adapter: String
    private let http: RemoteHTTP
    private let core: OfflineCore

    init(service: RemoteService, root: URL, password: String, core: OfflineCore, options: RemoteHTTP.Options = .init()) {
        adapter = service.service
        http = RemoteHTTP(root: root, account: service.account, password: password, allowsHTTP: service.allowsHTTP, options: options)
        self.core = core
    }

    func cancel() { http.cancel() }
    var isCancelled: Bool { http.isCancelled }

    func probe() -> OfflineProbe {
        let name = "suzu-check-\(UUID().uuidString.lowercased()).tmp"
        return withExtendedLifetime(self) { Self.take(suzu_remote_probe(adapter, remoteHTTP, name)) } ?? OfflineProbe(error: "other")
    }

    func run(_ task: OfflineTask, server: String, force: Bool = false) -> OfflineOutcome {
        withExtendedLifetime(self) { Self.take(suzu_remote_run(adapter, remoteHTTP, remoteCore, task.json(force: force), server)) } ?? OfflineOutcome(failure: "other")
    }

    private static func take<T: Decodable>(_ s: UnsafeMutablePointer<CChar>) -> T? {
        defer { suzu_remote_free(s) }
        return try? JSONDecoder().decode(T.self, from: Data(String(cString: s).utf8))
    }

    private static func me(_ context: UnsafeMutableRawPointer?) -> OfflineRunner { Unmanaged<OfflineRunner>.fromOpaque(context!).takeUnretainedValue() }

    // MARK: - 网络

    private var remoteHTTP: SuzuRemoteHttp {
        SuzuRemoteHttp(context: Unmanaged.passUnretained(self).toOpaque(), http: { context, request, response in
            let q = request.pointee
            var r = RemoteHTTP.Request(method: String(cString: q.method), directory: q.directory)
            for i in 0..<q.path_count { if let s = q.path?[i] { r.path.append(String(cString: s)) } }
            for i in 0..<q.header_count { if let k = q.headers?[2 * i], let v = q.headers?[2 * i + 1] { r.headers.append((String(cString: k), String(cString: v))) } }
            if let body = q.body, q.body_size > 0 { r.body = Data(bytes: body, count: q.body_size) }
            let v = OfflineRunner.me(context).http.send(r)
            v.body.withUnsafeBytes { suzu_remote_response_set(response, Int32(v.status), v.error, $0.baseAddress, $0.count) }
            for (name, value) in v.headers { suzu_remote_response_header(response, name, value) }
        }, cancelled: { OfflineRunner.me($0).http.isCancelled })
    }

    // MARK: - 核心

    private var remoteCore: SuzuRemoteCore {
        SuzuRemoteCore(context: Unmanaged.passUnretained(self).toOpaque(), begin: { context, task, plan in
            let me = OfflineRunner.me(context)
            guard case .success(let r) = me.ask(.init(action: "offline.begin", body: String(cString: task))), r.status == 0 else { return false }
            suzu_remote_reply(plan, r.json)
            return true
        }, advance: { context, run, report, step in
            suzu_remote_reply(step, OfflineRunner.me(context).advance(run, String(cString: report)))
        }, end: { context, run, error in
            _ = OfflineRunner.me(context).ask(.init(action: "offline.end", text: String(cString: error), run: run))
        })
    }

    private func ask(_ req: UserDictControlIPC.Request) -> Result<UserDictControlIPC.Response, UserDictControlIPC.ClientError> {
        UserDictControlIPC.send(request: req, userDataDir: core.userDataDir)
    }

    /// 发起一步并等它做完。输入法换了新版或退出时给出 interrupted，任务要从头再来
    private func advance(_ run: UInt64, _ report: String) -> String {
        let lost = "{\"error\":\"interrupted\"}"
        guard case .success(let started) = ask(.init(action: "offline.advance", run: run, body: report)) else { return lost }
        if started.status == OfflineCore.Status.busy.rawValue { return "{\"busy\":true}" }
        guard started.status == 0 else { return lost }
        while true {
            guard case .success(let r) = ask(.init(action: "offline.step", run: run)), r.status == 0 else { return lost }
            let o = (try? JSONSerialization.jsonObject(with: Data(r.json.utf8))) as? [String: Any]
            guard o?["pending"] != nil else { return r.json }
        }
    }
}
