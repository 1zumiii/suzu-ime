import AppKit
import Foundation

extension SuzuApp {
    // 菜单手动同步，完成或失败由核心事件通知。
    static func requestSync() {
        guard let core else { return }
        switch core.syncUserData() {
        case SUZU_OK:
            active?.showNotice("正在同步用户数据…", duration: 1.5)
        case SUZU_E_NOT_READY:
            active?.showNotice("正在部署或同步，请稍后再试", duration: 1.5)
        default:
            active?.showNotice("同步失败", duration: 1.8)
        }
    }
}

/// 设备同步（ime-201）：输入法进程持有 Rime，同步服务跑在这里；设置 App 经控制通道读状态、发操作。
///
/// - 设备之间经蓝牙直连（[SyncBluetooth]），不需要共同的网络，也不监听端口。
/// - 设置 App 打开同步页才启动：页面每秒来读一次状态，停止来读或明说离开后就断开。
/// - “发现附近的设备”开关没动过时，配对过设备就算开着，否则关着，没用过的人不会看到蓝牙权限提示。
/// - 换核心（CoreSwap）前先 [stop]，装好新核心后再 [attach]。
final class DeviceSync: @unchecked Sendable {
    static let shared = DeviceSync()

    struct Nearby {
        let id: String
        let name: String
        let platform: String
    }

    /// 同步页多久没来读状态就当它已关掉。App 在后台时定时器会变慢，留出余量
    private static let pageTimeout = 15.0

    private let lock = NSLock()
    private let bluetooth = SyncBluetooth()
    private let service = SyncHandle()
    private let offline = OfflineHost()
    private var myId = ""
    private var myName = ""

    private var pageTimer: DispatchSourceTimer?
    private var pageSeen = Date.distantPast
    private var userDataDir: URL?
    private var nearby: [String: Nearby] = [:]           // 蓝牙已接上的设备，按设备 id
    private var prompt: [String: Any]?
    private var offer: [String: Any]?                   // 对方发来的 WebDAV 设置，含密码，只留在内存里等设置程序取走
    private var busy: [String: String] = [:]
    private var pairing = false
    private var noticeSeq = 0
    private var notices: [[String: Any]] = []             // 最近的结果提示，设置页按 seq 去重

    private func switchURL(_ on: Bool) -> URL? { userDataDir?.appendingPathComponent(on ? "suzu_sync/nearby_on" : "suzu_sync/nearby_off") }

    private var nearbyOn: Bool {
        guard let dir = userDataDir else { return false }
        func set(_ on: Bool) -> Bool { switchURL(on).map { FileManager.default.fileExists(atPath: $0.path) } ?? false }
        return set(true) || (!set(false) && Self.hasPeers(dir))
    }

    private func setNearby(_ on: Bool) {
        guard let url = switchURL(on), let other = switchURL(!on) else { return }
        try? FileManager.default.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
        FileManager.default.createFile(atPath: url.path, contents: Data())
        try? FileManager.default.removeItem(at: other)
    }

    /// 同步页开着：接通蓝牙，并从现在起重新计时
    private func pageOpen() {
        lock.lock()
        defer { lock.unlock() }
        guard let open = service.current else { return }
        guard nearbyOn else { bluetooth.stop(); return }
        pageSeen = Date()
        bluetooth.start(core: open.core, sync: open.raw)
        guard pageTimer == nil else { return }
        let t = DispatchSource.makeTimerSource(queue: .global(qos: .utility))
        t.schedule(deadline: .now() + 5, repeating: 5)
        t.setEventHandler { [weak self] in self?.checkPage() }
        t.resume()
        pageTimer = t
    }

    private func checkPage() {
        lock.lock()
        let gone = busy.isEmpty && prompt == nil && Date().timeIntervalSince(pageSeen) > Self.pageTimeout
        lock.unlock()
        if gone { pageClosed() }
    }

    private func pageClosed() {
        lock.lock()
        pageTimer?.cancel()
        pageTimer = nil
        offer = nil
        lock.unlock()
        bluetooth.stop()
    }

    // MARK: - 生命周期

    /// 核心装好后调用。服务等设置程序来要时才启动
    func attach(core: CoreHandle, userDataDir: URL) {
        lock.lock()
        service.attach(core)
        self.userDataDir = userDataDir
        lock.unlock()
    }

    private static func hasPeers(_ dir: URL) -> Bool {
        guard let t = try? String(contentsOf: dir.appendingPathComponent("suzu_sync/peers.tsv"), encoding: .utf8) else { return false }
        // 解除配对的设备仍留一行（公钥列为空，保留历史同步状态），不算已配对
        return t.split(separator: "\n").contains { line in
            let cols = line.split(separator: "\t", omittingEmptySubsequences: false)
            return !line.hasPrefix("#") && cols.count > 3 && !cols[3].isEmpty
        }
    }

    private func start() {
        lock.lock()
        defer { lock.unlock() }
        guard service.current == nil else { return }
        let name = Host.current().localizedName ?? "Mac"
        guard let open = service.open(name: name, user: Unmanaged.passUnretained(self).toOpaque(), callback: { user, event, detail in
            guard let user, let event, let detail else { return }
            Unmanaged<DeviceSync>.fromOpaque(user).takeUnretainedValue()
                .onEvent(String(cString: event), String(cString: detail))
        }) else { return }
        let api = open.core.library.api
        api.pointee.suzu_sync_accept_offers?(open.raw, true)
        myName = name
        myId = (Self.object(Self.takeString(api, { api.pointee.suzu_sync_identity_json?(open.raw, $0) ?? SUZU_E_NOT_IMPLEMENTED }))?["id"] as? String) ?? ""
    }

    /// 停掉服务并放下核心引用。销毁要等进行中的会话结束，放到后台做，完成后才放下旧核心。
    func stop(completion: @escaping @Sendable () -> Void = {}) {
        lock.lock()
        let old = service.detach()
        nearby.removeAll()
        prompt = nil
        offer = nil
        busy = [:]
        pairing = false
        lock.unlock()
        offline.interrupt()
        pageClosed()
        bluetooth.detach()
        service.destroy(old, completion: completion)
    }

    // MARK: - 事件（核心的工作线程）

    private func onEvent(_ event: String, _ detail: String) {
        if offline.onEvent(event, detail) { return }
        let o = Self.object(detail) ?? [:]
        let peer = o["peer"] as? String ?? ""
        lock.lock()
        switch event {
        case "link":
            nearby[peer] = o["up"] as? Bool ?? false
                ? Nearby(id: peer, name: o["name"] as? String ?? "", platform: o["platform"] as? String ?? "") : nil
        case "pair_code":
            prompt = o
        case "paired":
            prompt = nil
            pairing = false
        case "unpaired":
            busy[peer] = nil
        case "pair_failed":
            prompt = nil
            pairing = false
            addNotice(peer: peer, ok: false, text: o["error"] as? String ?? "", pair: true)
        case "offer":
            offer = o
        case "offered":
            busy[peer] = nil
            let ok = o["ok"] as? Bool ?? false
            addNotice(peer: peer, ok: ok, text: o["error"] as? String ?? "", pair: false, offer: true)
        case "sync_progress":
            busy[peer] = o["stage"] as? String ?? ""
        case "synced":
            busy[peer] = nil
            let ok = o["ok"] as? Bool ?? false
            let unpaired = o["unpaired"] as? Bool ?? false
            let text = (ok ? o["note"] : o["error"]) as? String ?? ""
            if ok { DispatchQueue.main.async { OfflineAutoSync.shared.edited() } }
            addNotice(peer: peer, ok: ok || unpaired, text: unpaired && text.isEmpty ? "对方已解除配对" : text, pair: false)
            if ok, let applied = o["config_applied"] as? String, applied != "[]" {
                // 收到对方的配置：重新读设置并部署，让需要部署的项生效
                DispatchQueue.main.async {
                    MainActor.assumeIsolated {
                        SuzuApp.reloadSettings()
                        SuzuApp.requestDeploy()
                    }
                }
            }
        default:
            break
        }
        lock.unlock()
    }

    private func addNotice(peer: String, ok: Bool, text: String, pair: Bool, offer: Bool = false) {
        noticeSeq += 1
        notices.append(["seq": noticeSeq, "peer": peer, "ok": ok, "text": text, "pair": pair, "offer": offer])
        if notices.count > 8 { notices.removeFirst(notices.count - 8) }
    }

    // MARK: - 控制通道（设置 App 发来的请求，在控制通道的队列上）

    func handle(_ req: UserDictControlIPC.Request) -> UserDictControlIPC.Response {
        start()   // 打开同步页：开始用同步功能
        return service.use { handle(req, $0.core.library.api, $0.raw) }
            ?? .init(status: Int32(SUZU_E_NOT_READY.rawValue), json: "{\"error\":\"输入核心不支持设备同步或尚未就绪\"}")
    }

    /// 离线同步与同步页开没开着无关，不接通蓝牙
    func handleOffline(_ req: UserDictControlIPC.Request) -> UserDictControlIPC.Response {
        start()
        return offline.handle(req, service)
    }

    private func handle(_ req: UserDictControlIPC.Request, _ api: UnsafePointer<SuzuCoreApi>, _ h: OpaquePointer) -> UserDictControlIPC.Response {
        if req.action != "sync.leave" { pageOpen() }
        let peer = req.peer ?? ""
        func done(_ ok: Bool, _ err: String = "") -> UserDictControlIPC.Response {
            ok ? .init(status: Int32(SUZU_OK.rawValue), json: state(api, h))
               : .init(status: Int32(SUZU_E_INVALID_ARGUMENT.rawValue), json: Self.json(["error": err]))
        }
        switch req.action {
        case "sync.state":
            return done(true)
        case "sync.leave":
            pageClosed()
            return done(true)
        case "sync.nearby":
            setNearby(req.accept ?? true)
            pageOpen()
            return done(true)
        case "sync.pair":
            // 先标“配对中”再发起，理由同 sync.now
            lock.lock(); pairing = true; lock.unlock()
            let ok = peer.withCString { api.pointee.suzu_sync_pair_linked?(h, $0, req.accept ?? false) } == SUZU_OK
            if !ok { lock.lock(); pairing = false; lock.unlock() }
            return done(ok, "对方不在附近，请确认两台设备都是 3.0 或更高版本，并打开了同步页面")
        case "sync.confirm":
            let ok = peer.withCString { api.pointee.suzu_sync_confirm?(h, $0, req.accept ?? false) } == SUZU_OK
            lock.lock(); prompt = nil; lock.unlock()
            _ = ok   // 已经没有等待确认的配对（超时或对方先取消）时也算处理完
            return done(true)
        case "sync.now":
            // 先标“同步中”再发起：连不上时 synced 事件可能在调用返回前就到了，后标会一直转圈
            lock.lock()
            let near = nearby[peer] != nil
            if near { busy[peer] = "connect" }
            lock.unlock()
            let ok = near && peer.withCString { api.pointee.suzu_sync_now?(h, $0) } == SUZU_OK
            if !ok { lock.lock(); busy[peer] = nil; lock.unlock() }
            return done(ok, "对方不在附近，请确认两台设备都是 3.0 或更高版本，并打开了同步页面")
        case "sync.send_offer":
            lock.lock()
            let near = nearby[peer] != nil && busy[peer] == nil
            if near { busy[peer] = "offer" }
            lock.unlock()
            let ok = near && peer.withCString { p in (req.body ?? "").withCString { api.pointee.suzu_sync_send_offer?(h, p, $0) } } == SUZU_OK
            if near, !ok { lock.lock(); busy[peer] = nil; lock.unlock() }
            return done(ok, "对方不在附近，请确认两台设备都打开了同步页面")
        case "sync.take_offer":
            lock.lock()
            defer { lock.unlock() }
            defer { offer = nil }
            return .init(status: Int32(SUZU_OK.rawValue), json: Self.json(offer ?? [:]))
        case "sync.set_peer":
            let ok = peer.withCString { p in (req.prefs ?? "{}").withCString { api.pointee.suzu_sync_set_peer?(h, p, $0) } } == SUZU_OK
            return done(ok, "设置没有保存")
        case "sync.forget":
            // 解除最后一台后开关的默认值会变成关，蓝牙来不及通知对方就断了，所以先记下它是开着的
            if nearbyOn { setNearby(true) }
            let ok = peer.withCString { api.pointee.suzu_sync_forget?(h, $0) } == SUZU_OK
            return done(ok, "取消配对失败")
        default:
            return .init(status: Int32(SUZU_E_NOT_FOUND.rawValue), json: "{\"error\":\"未知的控制动作\"}")
        }
    }

    private func state(_ api: UnsafePointer<SuzuCoreApi>, _ h: OpaquePointer) -> String {
        let peersRaw = Self.takeString(api) { api.pointee.suzu_sync_peers_json?(h, $0) ?? SUZU_E_NOT_IMPLEMENTED } ?? "[]"
        let peers = (try? JSONSerialization.jsonObject(with: Data(peersRaw.utf8))) as? [[String: Any]] ?? []
        lock.lock()
        defer { lock.unlock() }
        let near = nearby.values.map { ["id": $0.id, "name": $0.name, "platform": $0.platform] }
        var o: [String: Any] = [
            "id": myId, "name": myName, "peers": peers, "nearby": near,
            "busy": Array(busy.keys), "progress": busy, "pairing": pairing,
            "nearby_on": nearbyOn, "radio": bluetooth.radio.rawValue, "notices": notices,
        ]
        if let prompt { o["prompt"] = prompt }
        if offer != nil { o["offer"] = true }
        return Self.json(o)
    }

    // MARK: - 工具

    private static func takeString(_ api: UnsafePointer<SuzuCoreApi>,
                                   _ call: (UnsafeMutablePointer<UnsafeMutablePointer<CChar>?>) -> SuzuStatus) -> String? {
        var out: UnsafeMutablePointer<CChar>?
        guard call(&out) == SUZU_OK, let out else { return nil }
        defer { api.pointee.suzu_string_free(out) }
        return String(cString: out)
    }

    private static func object(_ s: String?) -> [String: Any]? {
        guard let s else { return nil }
        return (try? JSONSerialization.jsonObject(with: Data(s.utf8))) as? [String: Any]
    }

    private static func json(_ o: Any) -> String {
        guard let d = try? JSONSerialization.data(withJSONObject: o) else { return "{}" }
        return String(decoding: d, as: UTF8.self)
    }
}
