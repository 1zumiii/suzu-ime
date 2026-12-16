import AppKit
import Foundation
import dnssd
import os

private let syncLog = Logger(subsystem: "izumiii.suzu.inputmethod", category: "sync")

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
/// - 用到同步功能才启动：已配对过设备，或设置 App 打开了同步页。没用过的用户不监听、不广播，也不会弹本地网络权限。
/// - 启动后用 Bonjour 广播 `_suzu-sync._tcp`（TXT 带设备 id 和平台），已配对的设备随时可以发起同步。
/// - 查找附近设备由同步页发起（sync.discover），每次查 30 秒就停；查到的地址留着，供“立即同步”用。
/// - “发现附近的设备”开关默认关（打开后用户目录里有 suzu_sync/nearby_on），关着时既不广播也不查找；
///   已配对的设备用核心记下的上次连通地址同步。
/// - 换核心（CoreSwap）前先 [stop]，装好新核心后再 [attach]。
final class DeviceSync: @unchecked Sendable {
    static let shared = DeviceSync()
    static let serviceType = "_suzu-sync._tcp"

    struct Nearby {
        let id: String
        let name: String
        let platform: String
        let host: String
        let port: Int32
    }

    private let lock = NSLock()
    private let queue = DispatchQueue(label: "izumiii.suzu.sync.dnssd")
    private var core: CoreHandle?
    private var syncRef: OpaquePointer?
    private var myId = ""
    private var myName = ""
    private var port: Int32 = 0

    private var registerRef: DNSServiceRef?
    private var browseRef: DNSServiceRef?
    private var browseTimer: DispatchSourceTimer?
    private var searching = false                         // 受 lock 保护，给状态用
    private var userDataDir: URL?
    private var pendingCore: CoreHandle?                  // 已装好、还没启动服务的核心
    private var wanted = false                            // 本进程里启动过：换核心后接着启动
    private var nearby: [String: Nearby] = [:]           // 按 Bonjour 服务名
    private var resolving: [String: ResolveBox] = [:]

    private var prompt: [String: Any]?
    private var busy: [String: String] = [:]
    private var pairing = false
    private var noticeSeq = 0
    private var notices: [[String: Any]] = []             // 最近的结果提示，设置页按 seq 去重

    private var api: UnsafePointer<SuzuCoreApi>? { core?.library.api }

    private var nearbyOnURL: URL? { userDataDir?.appendingPathComponent("suzu_sync/nearby_on") }
    private var nearbyOn: Bool { nearbyOnURL.map { FileManager.default.fileExists(atPath: $0.path) } ?? false }

    /// 开：广播本机并查找 30 秒；关：停止广播和查找
    private func setNearby(_ on: Bool) {
        guard let url = nearbyOnURL else { return }
        if on {
            try? FileManager.default.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
            FileManager.default.createFile(atPath: url.path, contents: Data())
            queue.async { [self] in register() }
            discover()
        } else {
            try? FileManager.default.removeItem(at: url)
            queue.async { [self] in
                stopBrowse()
                if let r = registerRef { DNSServiceRefDeallocate(r) }
                registerRef = nil
            }
        }
    }

    // MARK: - 生命周期

    /// 核心装好后调用：用过同步功能（已配对过设备，或本进程里启动过）才启动服务，否则等同步页来要
    func attach(core: CoreHandle, userDataDir: URL) {
        lock.lock()
        pendingCore = core
        self.userDataDir = userDataDir
        let start = wanted || Self.hasPeers(userDataDir)
        lock.unlock()
        if start { self.start(core: core) }
    }

    private static func hasPeers(_ dir: URL) -> Bool {
        guard let t = try? String(contentsOf: dir.appendingPathComponent("suzu_sync/peers.tsv"), encoding: .utf8) else { return false }
        // 解除配对的设备仍留一行（公钥列为空，保留历史同步状态），不算已配对
        return t.split(separator: "\n").contains { line in
            let cols = line.split(separator: "\t", omittingEmptySubsequences: false)
            return !line.hasPrefix("#") && cols.count > 3 && !cols[3].isEmpty
        }
    }

    private func start(core: CoreHandle) {
        lock.lock()
        defer { lock.unlock() }
        guard syncRef == nil else { return }
        let api = core.library.api
        guard let create = api.pointee.suzu_sync_create, let start = api.pointee.suzu_sync_start else {
            syncLog.info("core has no device sync")
            return
        }
        let name = Host.current().localizedName ?? "Mac"
        var out: OpaquePointer?
        let ctx = Unmanaged.passUnretained(self).toOpaque()
        let st = name.withCString { n in
            "macos".withCString { p in
                create(core.raw, n, p, { user, event, detail in
                    guard let user, let event, let detail else { return }
                    Unmanaged<DeviceSync>.fromOpaque(user).takeUnretainedValue()
                        .onEvent(String(cString: event), String(cString: detail))
                }, ctx, &out)
            }
        }
        guard st == SUZU_OK, let out else {
            syncLog.error("sync create failed \(st.rawValue)")
            return
        }
        var p: Int32 = 0
        guard start(out, SUZU_SYNC_PORT, &p) == SUZU_OK, p > 0 else {
            api.pointee.suzu_sync_destroy?(out)
            syncLog.error("sync listen failed")
            return
        }
        self.core = core
        wanted = true
        syncRef = out
        port = p
        myName = name
        myId = (Self.object(Self.takeString(api, { api.pointee.suzu_sync_identity_json?(out, $0) ?? SUZU_E_NOT_IMPLEMENTED }))?["id"] as? String) ?? ""
        if nearbyOn { queue.async { [self] in register() } }
        syncLog.info("sync listening on \(p)")
    }

    /// 停掉服务并放下核心引用。销毁要等进行中的会话结束，放到后台做，完成后才放下旧核心。
    func stop(completion: @escaping @Sendable () -> Void = {}) {
        lock.lock()
        let h = syncRef
        let c = core
        syncRef = nil
        core = nil
        pendingCore = nil
        nearby.removeAll()
        prompt = nil
        busy = [:]
        pairing = false
        lock.unlock()
        queue.async { [self] in
            stopBrowse()
            if let r = registerRef { DNSServiceRefDeallocate(r) }
            registerRef = nil
        }
        guard let h, let c else { completion(); return }
        DispatchQueue.global(qos: .utility).async {
            c.library.api.pointee.suzu_sync_destroy?(h)
            withExtendedLifetime(c) {}
            completion()
        }
    }

    // MARK: - Bonjour（都在 queue 上）

    private func register() {
        guard registerRef == nil, port > 0, !myId.isEmpty else { return }
        var txt = TXTRecordRef()
        TXTRecordCreate(&txt, 0, nil)
        defer { TXTRecordDeallocate(&txt) }
        _ = TXTRecordSetValue(&txt, "id", UInt8(myId.utf8.count), myId)
        _ = TXTRecordSetValue(&txt, "platform", 5, "macos")
        var ref: DNSServiceRef?
        let err = DNSServiceRegister(&ref, 0, 0, myName, Self.serviceType, nil, nil, UInt16(port).bigEndian,
                                     TXTRecordGetLength(&txt), TXTRecordGetBytesPtr(&txt),
                                     { _, _, err, _, _, _, _ in
                                         if err != kDNSServiceErr_NoError { syncLog.error("bonjour register \(err)") }
                                     }, nil)
        guard err == kDNSServiceErr_NoError, let ref else {
            syncLog.error("bonjour register failed \(err)")
            return
        }
        DNSServiceSetDispatchQueue(ref, queue)
        registerRef = ref
    }

    /// 查找附近设备 30 秒（已在查找时从现在起重新计时）
    private func discover() {
        queue.async { [self] in
            lock.lock()
            let running = syncRef != nil
            lock.unlock()
            guard running, nearbyOn else { return }
            browseTimer?.cancel()
            let t = DispatchSource.makeTimerSource(queue: queue)
            t.schedule(deadline: .now() + 30)
            t.setEventHandler { [weak self] in self?.stopBrowse() }
            t.resume()
            browseTimer = t
            guard browseRef == nil else { return }
            var ref: DNSServiceRef?
            let ctx = Unmanaged.passUnretained(self).toOpaque()
            let err = DNSServiceBrowse(&ref, 0, 0, Self.serviceType, nil, { _, flags, iface, err, name, type, domain, ctx in
                guard err == kDNSServiceErr_NoError, let ctx, let name, let type, let domain else { return }
                let me = Unmanaged<DeviceSync>.fromOpaque(ctx).takeUnretainedValue()
                me.browsed(add: flags & kDNSServiceFlagsAdd != 0, iface: iface, name: String(cString: name),
                           type: String(cString: type), domain: String(cString: domain))
            }, ctx)
            guard err == kDNSServiceErr_NoError, let ref else {
                syncLog.error("bonjour browse failed \(err)")
                return
            }
            DNSServiceSetDispatchQueue(ref, queue)
            browseRef = ref
            lock.lock()
            searching = true
            lock.unlock()
        }
    }

    // 停止查找；查到的地址留着（对方换了地址时，立即同步会连不上，再查一次即可）
    private func stopBrowse() {
        browseTimer?.cancel()
        browseTimer = nil
        if let r = browseRef { DNSServiceRefDeallocate(r) }
        browseRef = nil
        for box in resolving.values { if let r = box.ref { DNSServiceRefDeallocate(r) } }
        resolving.removeAll()
        lock.lock()
        searching = false
        lock.unlock()
    }

    private func browsed(add: Bool, iface: UInt32, name: String, type: String, domain: String) {
        guard add else {
            lock.lock()
            nearby.removeValue(forKey: name)
            lock.unlock()
            return
        }
        guard resolving[name] == nil else { return }
        let box = ResolveBox(owner: self, name: name)
        var ref: DNSServiceRef?
        let err = DNSServiceResolve(&ref, 0, iface, name, type, domain, { _, _, _, err, _, host, port, txtLen, txt, ctx in
            guard let ctx else { return }
            let box = Unmanaged<ResolveBox>.fromOpaque(ctx).takeUnretainedValue()
            guard err == kDNSServiceErr_NoError, let host else { box.owner?.resolved(box.name, nil); return }
            func value(_ key: String) -> String {
                var len: UInt8 = 0
                guard let p = TXTRecordGetValuePtr(txtLen, txt, key, &len), len > 0 else { return "" }
                return String(decoding: UnsafeRawBufferPointer(start: p, count: Int(len)), as: UTF8.self)
            }
            let n = Nearby(id: value("id"), name: box.name, platform: value("platform"),
                           host: String(cString: host), port: Int32(UInt16(bigEndian: port)))
            box.owner?.resolved(box.name, n)
        }, Unmanaged.passUnretained(box).toOpaque())
        guard err == kDNSServiceErr_NoError, let ref else { return }
        box.ref = ref
        resolving[name] = box
        DNSServiceSetDispatchQueue(ref, queue)
    }

    private func resolved(_ name: String, _ n: Nearby?) {
        // 在解析的回调里，等回调返回后再释放
        queue.async { [self] in
            if let box = resolving.removeValue(forKey: name), let r = box.ref { DNSServiceRefDeallocate(r) }
        }
        guard let n, !n.id.isEmpty, n.id != myId else { return }
        lock.lock()
        nearby = nearby.filter { $0.value.id != n.id }
        nearby[name] = n
        lock.unlock()
    }

    // MARK: - 事件（核心的工作线程）

    private func onEvent(_ event: String, _ detail: String) {
        let o = Self.object(detail) ?? [:]
        let peer = o["peer"] as? String ?? ""
        lock.lock()
        switch event {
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
        case "sync_progress":
            busy[peer] = o["stage"] as? String ?? ""
        case "synced":
            busy[peer] = nil
            let ok = o["ok"] as? Bool ?? false
            let unpaired = o["unpaired"] as? Bool ?? false
            let text = (ok ? o["note"] : o["error"]) as? String ?? ""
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

    private func addNotice(peer: String, ok: Bool, text: String, pair: Bool) {
        noticeSeq += 1
        notices.append(["seq": noticeSeq, "peer": peer, "ok": ok, "text": text, "pair": pair])
        if notices.count > 8 { notices.removeFirst(notices.count - 8) }
    }

    // MARK: - 控制通道（设置 App 发来的请求，在控制通道的队列上）

    func handle(_ req: UserDictControlIPC.Request) -> UserDictControlIPC.Response {
        lock.lock()
        let pending = syncRef == nil ? pendingCore : nil
        lock.unlock()
        if let pending { start(core: pending) }   // 打开同步页：开始用同步功能
        lock.lock()
        let h = syncRef
        let api = self.api
        lock.unlock()
        guard let h, let api else {
            return .init(status: Int32(SUZU_E_NOT_READY.rawValue), json: "{\"error\":\"输入核心不支持设备同步或尚未就绪\"}")
        }
        let peer = req.peer ?? ""
        func done(_ ok: Bool, _ err: String = "") -> UserDictControlIPC.Response {
            ok ? .init(status: Int32(SUZU_OK.rawValue), json: state(api, h))
               : .init(status: Int32(SUZU_E_INVALID_ARGUMENT.rawValue), json: Self.json(["error": err]))
        }
        switch req.action {
        case "sync.state":
            return done(true)
        case "sync.discover":
            discover()
            return done(true)
        case "sync.nearby":
            setNearby(req.accept ?? true)
            return done(true)
        case "sync.pair":
            lock.lock()
            let n = nearby.values.first { $0.id == peer }
            lock.unlock()
            guard let n else { return done(false, "对方不在附近") }
            let ok = n.host.withCString { api.pointee.suzu_sync_pair?(h, $0, n.port, req.accept ?? false) } == SUZU_OK
            if ok { lock.lock(); pairing = true; lock.unlock() }
            return done(ok, "无法发起配对")
        case "sync.confirm":
            let ok = peer.withCString { api.pointee.suzu_sync_confirm?(h, $0, req.accept ?? false) } == SUZU_OK
            lock.lock(); prompt = nil; lock.unlock()
            _ = ok   // 已经没有等待确认的配对（超时或对方先取消）时也算处理完
            return done(true)
        case "sync.now":
            lock.lock()
            let n = nearby.values.first { $0.id == peer }
            lock.unlock()
            // 刚查到的地址优先，否则用核心记下的上次连通地址（传空串）。
            // 先标“同步中”再发起：连不上时 synced 事件可能在调用返回前就到了，后标会一直转圈
            lock.lock(); busy[peer] = "connect"; lock.unlock()
            let ok = peer.withCString { p in (n?.host ?? "").withCString { api.pointee.suzu_sync_now?(h, p, $0, n?.port ?? 0) } } == SUZU_OK
            if !ok { lock.lock(); busy[peer] = nil; lock.unlock() }
            return done(ok, "不知道对方的地址，请打开“发现附近的设备”查找一次")
        case "sync.set_peer":
            let ok = peer.withCString { p in (req.prefs ?? "{}").withCString { api.pointee.suzu_sync_set_peer?(h, p, $0) } } == SUZU_OK
            return done(ok, "设置没有保存")
        case "sync.forget":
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
            "busy": Array(busy.keys), "progress": busy, "pairing": pairing, "searching": searching, "nearby_on": nearbyOn, "notices": notices,
        ]
        if let prompt { o["prompt"] = prompt }
        return Self.json(o)
    }

    // MARK: - 工具

    private final class ResolveBox {
        weak var owner: DeviceSync?
        let name: String
        var ref: DNSServiceRef?
        init(owner: DeviceSync, name: String) {
            self.owner = owner
            self.name = name
        }
    }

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
