import AppKit

/// 离线同步的测试（ime-303）。用法：<程序> rules|http|devices <临时文件夹>。只连 127.0.0.1，不碰登录钥匙串和真实用户目录
@main
struct OfflineChecks {
    static func main() {
        setvbuf(stdout, nil, _IOLBF, 0)
        let args = CommandLine.arguments
        guard args.count >= 3 else { fatalError("rules|http|devices <临时文件夹>") }
        if args[1] == "device" { exit(OfflineDevice(user: URL(fileURLWithPath: args[2]), shared: args[3]).run()) }
        let root = URL(fileURLWithPath: args[2]).appendingPathComponent("\(getpid())")   // 控制通道的路径有长度限制
        do {
            defer { try? FileManager.default.removeItem(at: root) }
            switch args[1] {
            case "rules": try addresses(); try redirects(); try services(in: root); try invites(); try texts(); try waiting(); try clipboard(); try autoRules()
            case "http": try http(); try finder(); try certificates(in: root)
            case "auto": try autoSync(in: root)
            default: try devices(in: root)
            }
            print("离线同步 \(args[1])：\(checks) 项通过")
        } catch {
            fputs("离线同步 \(args[1]) 没有通过：\((error as? Failure)?.detail ?? "\(error)")\n", stderr)
            exit(1)
        }
    }

    struct Failure: Error { let detail: String }

    nonisolated(unsafe) private static var checks = 0

    static func check(_ ok: Bool, _ what: String) throws {
        checks += 1
        if !ok { throw Failure(detail: what) }
    }

    /// 代替钥匙串
    final class MemorySecrets: SecretStore, @unchecked Sendable {
        private let lock = NSLock()
        private var values: [String: String] = [:]
        var refuses = false
        var keys: [String] { lock.withLock { values.keys.sorted() } }
        func read(_ key: String) -> String? { lock.withLock { values[key] } }
        func write(_ key: String, _ value: String) -> Bool {
            lock.withLock {
                if !refuses { values[key] = value }
                return !refuses
            }
        }
        func remove(_ key: String) { lock.withLock { values[key] = nil } }
    }

    // MARK: - 不联网的规则

    private static func services(in root: URL) throws {
        try check(RemoteAdapter.all.map(\.id) == ["webdav"], "只有通用的 WebDAV")
        try check(RemoteService.load(from: root) == nil, "没有设置时读不到")
        let one = RemoteService(service: "webdav", address: "https://dav.example.com/dav/", account: "alice")
        try one.save(to: root)
        try check(RemoteService.load(from: root) == one, "设置原样读回")
        let file = RemoteService.file(in: root)
        let mode = try FileManager.default.attributesOfItem(atPath: file.path)[.posixPermissions] as? Int
        try check(mode == 0o600 && file.path.contains("/suzu_sync/"), "设置文件只有本人能读")
        var other = one
        other.address = "https://dav.example.com/files/"
        try check(other.secretKey == one.secretKey && other.identity != one.identity, "同一来源换目录：密码照用，下载记录作废")
        other.address = "https://dav.example.com:8443/dav/"
        try check(other.secretKey != one.secretKey, "换来源要重新填密码")
        other = one
        other.account = "bob"
        try check(other.secretKey != one.secretKey && other.identity != one.identity, "换账号要重新填密码")

        var d = OfflineDraft(service: "webdav", address: " dav.example.com/dav ", account: " alice ", password: "x", allowsHTTP: true)
        try check(d.problem(hasPassword: false) == nil && d.remote == one, "补全后的设置，https 不记 http 开关")
        d.password = ""
        try check(d.problem(hasPassword: false) != nil && d.problem(hasPassword: true) == nil, "没填密码")
        d.address = "http://192.168.1.2/dav"
        try check(d.offersHTTP && d.problem(hasPassword: true) == nil && d.remote.allowsHTTP, "允许后可以用内网 http")
        d.allowsHTTP = false
        try check(d.problem(hasPassword: true) != nil && d.problem(hasPassword: true, beforeFinding: true) == nil, "没允许时不能保存")
        d.address = "http://dav.example.com/dav"
        d.allowsHTTP = true
        try check(!d.offersHTTP && d.problem(hasPassword: true) != nil, "公网域名不给 http 开关，也不能保存")
        d.address = "127.0.0.1:18080"
        try check(d.offersHTTP && !d.usesHTTP, "内网地址没写协议时也给 http 开关")
        d.address = "dav.example.com"
        try check(!d.offersHTTP, "公网域名没写协议时不给")
    }

    private static func invites() throws {
        for bad in ["", "hello", "K7M2Q-9XPTD-4HWRA-B6N3E"] { try check(OfflineInvite.parse(bad) == nil, "认不出的加入信息：\(bad)") }
        let offer = OfflineOffer(service: "webdav", address: "http://192.168.1.20:5244/dav/", account: "alice", password: "p\"w\\d 密", code: "K7M2Q-9XPTD-4HWRA-B6N3E-Y8CFJ", allows_http: true)
        try check(OfflineOffer.parse(offer.text) == offer, "经蓝牙传的设置原样读回")
        // 其他平台写出的，多出来的项不影响
        try check(OfflineOffer.parse(#"{"v":1,"service":"webdav","address":"https://dav.example.com/","account":"a","password":"b","code":"c","allows_http":false}"#)?.address == "https://dav.example.com/", "字段名各平台相同")
        try check(offer.draft.problem(hasPassword: false) == nil && offer.draft.port == "5244" && offer.draft.remote.address == offer.address, "收到后不用再填")
        for bad in ["", "{}", offer.text.replacingOccurrences(of: "\"code\"", with: "\"x\"")] { try check(OfflineOffer.parse(bad) == nil, "内容不全时不收") }
        for (address, own) in [("http://127.0.0.1:18080/", true), ("http://localhost/", true), ("http://[::1]/", true), ("http://192.168.1.20/", false), ("https://dav.example.com/", false)] {
            try check(RemoteAddress.isLoopback(URL(string: address)!) == own, "只有本机能用的地址：\(address)")
        }
        // 只给同步码、抄错一个字符：由 suzu_offline_sync_core_test 和下面的两台设备覆盖
    }

    private static func texts() throws {
        func state(_ o: [String: Any]) -> OfflineState { OfflineState(o.merging(["joined": true]) { $1 }) }
        let now = Date(timeIntervalSince1970: 2_000_000), minute = 1_999_970_000.0
        try check(!OfflineState(["joined": false]).joined, "未开启")
        let ok = state(["state": "ok", "last_check_ms": minute, "userdb": true, "cold": false])
        try check(OfflineText.title(ok) == "同步正常" && OfflineText.detail(ok, now: now) == "上次检查：刚刚" && ok.on == [.userdb], "同步正常，附最近检查时间")
        for (code, words) in [("auth", "密码"), ("network", "连不上"), ("full", "空间已满"), ("busy", "次数"), ("untrusted", "证书"), ("bad_address", "不是 WebDAV")] {
            let s = state(["state": "waiting", "error": code])
            try check(OfflineText.title(s) == "等待上传" && OfflineText.detail(s).contains(words), "等待上传时说明原因：\(code)")
        }
        try check(OfflineText.detail(state(["state": "waiting", "error": "写不进同步目录"])) == "写不进同步目录", "核心给的原因照原样显示")
        for code in ["auth", "forbidden", "unsupported", "not_found", "bad_address", "untrusted", "network", "full", "busy", "cancelled", "interrupted", "other"] {
            try check(OfflineText.reason(code) != code, "\(code) 有对应的说明")
        }
        func device(_ slot: String, _ trouble: String, old: Bool = false, unmerged: [String] = []) -> [String: Any] {
            ["slot": slot, "name": "公司电脑", "trouble": trouble, "old": old, "unmerged": unmerged]
        }
        let partial = state(["state": "partial", "devices": [device("a", "damaged", old: true), device("b", "newer")]])
        try check(OfflineText.title(partial) == "部分完成" && OfflineText.detail(partial).contains("公司电脑") && OfflineText.detail(partial).contains("更新") && partial.current.count == 1,
                  "部分完成时说明是哪台、怎么办，不算换码前的")
        try check(OfflineText.detail(state(["state": "moved", "moved_by": "手机"])).contains("手机"), "说明在哪台设备上换的码")
        let lost = state(["devices": [device("a", "", unmerged: ["cold", "recent"]), device("b", "newer", unmerged: ["cold"])]]).devices
        try check(OfflineText.loss([lost[0]]) == "“公司电脑”：小黑屋、最近用词" && OfflineText.loss([lost[1]]).contains("全部内容"), "清理会失去什么")
    }

    /// 等一步做完：旧任务的结果不要，换核心时立刻返回
    private static func waiting() throws {
        let host = OfflineHost(), service = SyncHandle()
        try check(host.handle(.init(action: "offline.state"), service).status == 3, "核心没装好时返回未就绪")
        try check(!host.onEvent("synced", "{}") && host.onEvent("offline_step", "{\"run\":7}"), "只认离线同步的事件")
        try check(host.handle(.init(action: "offline.step", run: 7), service).status == 4, "不是当前任务")
        let start = Date()
        DispatchQueue.global().asyncAfter(deadline: .now() + 0.2) { host.interrupt() }
        try check(host.handle(.init(action: "offline.step", run: 0), service).status == 4 && Date().timeIntervalSince(start) < 2, "中断时正在等的立刻返回")
    }

    @MainActor
    private static func clipboard() throws {
        let board = NSPasteboard(name: .init("izumiii.suzu.test.\(getpid())"))
        defer { board.releaseGlobally() }
        Clipboard.copySecret("秘密", to: board)
        try check(board.string(forType: .string) == "秘密" && board.types?.contains(.init("org.nspasteboard.ConcealedType")) == true, "复制时标记为敏感内容")
    }

    // MARK: - 两台设备

    /// 子进程里的一台设备
    final class Device {
        let dir: URL
        let actions: OfflineActions
        let secrets = MemorySecrets()
        private let process = Process()
        private let input = Pipe(), output = Pipe()
        private var pending = Data()

        init(_ dir: URL, shared: URL) throws {
            self.dir = dir
            try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
            var options = RemoteHTTP.Options()
            options.idleTimeout = 5
            actions = OfflineActions(userDataDir: dir, secrets: secrets, options: options)
            process.executableURL = Bundle.main.executableURL
            process.arguments = ["device", dir.path, shared.path]
            process.standardInput = input
            process.standardOutput = output
            process.standardError = FileHandle(forWritingAtPath: "/dev/null")
            try process.run()
            try check(line() == "ready", "\(dir.lastPathComponent) 没有启动")
        }

        deinit {
            try? input.fileHandleForWriting.close()
            process.waitUntilExit()
        }

        func ask(_ command: String) -> String {
            input.fileHandleForWriting.write(Data((command + "\n").utf8))
            return line()
        }

        private func line() -> String {
            while true {
                if let cut = pending.firstIndex(of: 0x0A) {
                    defer { pending = Data(pending[pending.index(after: cut)...]) }
                    return String(decoding: pending[..<cut], as: UTF8.self)
                }
                let more = output.fileHandleForReading.availableData
                if more.isEmpty { return "" }
                pending += more
            }
        }

        func type(_ pinyin: String, _ word: String) throws {
            for _ in 0..<4 { try check(ask("type \(pinyin) \(word)") == "ok", "打不出 \(word)") }
        }

        func run(_ task: OfflineTask, force: Bool = false) throws -> OfflineOutcome {
            guard let (runner, server) = actions.runner() else { throw Failure(detail: "没有服务设置") }
            return runner.run(task, server: server, force: force)
        }

        func sync() throws { let r = try run(.sync); try check(r.ok, "\(dir.lastPathComponent) 同步失败：\(r)") }
        var state: OfflineState { get throws { try actions.core.state() } }
    }

    private static func devices(in root: URL) throws {
        let shared = try fixture(in: root), a = try Device(root.appendingPathComponent("a"), shared: shared), b = try Device(root.appendingPathComponent("b"), shared: shared)
        let dav = DavFolder(account: "alice", password: "pw"), server = TestServer(dav.answer)
        func puts() -> Int { server.requests.filter { $0.method == "PUT" }.count }
        var draft = OfflineDraft(service: "webdav", address: "http://127.0.0.1:\(server.port)/dav/", account: "alice", password: "wrong", allowsHTTP: true)

        // 密码不对：只登录一次，什么都不保存
        try check(a.actions.set(up: draft, .create(evenIfFound: false)) == .failed("账号或密码不对") && server.requests.count == 1, "密码不对")
        try check(try !a.state.joined && a.secrets.keys.isEmpty && RemoteService.load(from: a.dir) == nil, "没通过检查时什么都不保存")

        server.forget()
        // 没写全的地址：补全后还要允许 http；测试连接什么都不保存
        draft.password = "pw"
        var short = draft
        short.address = "127.0.0.1:\(server.port)"
        short.allowsHTTP = false
        try check(a.actions.locate(short, options: .init(idleTimeout: 1)).problem != nil, "没允许时不用 http 登录")
        short.allowsHTTP = true
        let located = a.actions.locate(short, options: .init(idleTimeout: 1))
        try check(located.problem == nil && located.draft.address == "http://\(short.address)/" && located.draft.remote.allowsHTTP, "补全地址")
        try check(!server.requests.isEmpty && server.requests.allSatisfy { $0.headers["authorization"] == nil }, "找地址时不带账号")
        server.forget()
        try check(a.actions.test(draft) == nil && dav.names.isEmpty, "测试连接")
        try check(a.actions.test({ var d = draft; d.password = "wrong"; return d }()) == "账号或密码不对", "测试连接时密码不对")
        try check(try !a.state.joined && a.secrets.keys.isEmpty && RemoteService.load(from: a.dir) == nil, "测试连接什么都不保存")

        // 第一台新建
        a.secrets.refuses = true
        try check(a.actions.set(up: draft, .create(evenIfFound: false)) == .failed("密码没能存入钥匙串") && (try !a.state.joined), "钥匙串存不进去时不开启")
        a.secrets.refuses = false
        try check(a.actions.set(up: draft, .create(evenIfFound: false)) == .done(note: nil), "新建")
        try check(dav.names.isEmpty, "检查用的小文件删掉了")
        try a.type("xing", "星")
        try a.sync()
        try check(dav.names.count == 1 && (try a.state.phase) == .ok, "上传本机的内容")
        let saved = try String(contentsOf: RemoteService.file(in: a.dir), encoding: .utf8)
        try check(!saved.contains("pw") && a.secrets.keys.count == 1, "密码只在钥匙串里")

        // 第二台：先发现已有同步，再用加入信息加入
        try check(b.actions.set(up: draft, .create(evenIfFound: false)) == .found && (try !b.state.joined), "目录里已有同步时先问")
        let text = try a.actions.core.invite(RemoteService.load(from: a.dir)!)
        guard let invite = OfflineInvite.parse("请加入：\n" + text) else { throw Failure(detail: "认不出加入信息") }
        let code = try a.actions.core.code()
        try check(invite == OfflineInvite(service: "webdav", address: draft.address, account: "alice", code: code) && !text.contains("pw"), "加入信息")
        try check(OfflineInvite.parse(code.lowercased())?.code == code, "只粘贴同步码也认")
        let typo = (code.first == "A" ? "B" : "A") + code.dropFirst()
        try check(OfflineInvite.parse(typo) == nil && b.actions.set(up: draft, .join(code: typo)) == .failed("同步码不对或已经更换，请核对后再试"), "同步码抄错")
        try check(b.secrets.keys.isEmpty && RemoteService.load(from: b.dir) == nil, "加入失败时不留下密码和设置")
        try check(b.actions.set(up: draft, .join(code: invite.code)) == .done(note: nil), "加入")
        try check(b.ask("first xing") == "行" && b.ask("first he") == "和", "同步前按词库的顺序")
        try b.type("he", "河")
        try b.sync()
        try check(b.ask("first xing") == "星", "收到第一台的词频")
        try a.sync()
        try check(a.ask("first he") == "河", "收到第二台的词频")
        try check(try a.state.current.count == 2 && dav.names.count == 2, "设备列表里有两台")
        let before = puts()
        for d in [a, b, a, b] { try d.sync() }
        try check(puts() == before, "没有新内容时不再上传")
        try check(dav.contents.allSatisfy { $0.range(of: Data("星".utf8)) == nil } && dav.names.allSatisfy { !$0.contains(code) }, "服务器上没有明文")

        // 关掉一类
        try a.actions.core.set(.recent, false)
        try a.sync()
        try check(try !a.state.on.contains(.recent) && puts() == before + 1, "关掉一类后立即重写")

        // 换核心：同步做到一半时换，之后接着能用
        let slow = DispatchSemaphore(value: 0), entered = DispatchSemaphore(value: 0)
        server.respond { r in
            if r.method == "PROPFIND" { entered.signal(); slow.wait() }
            return dav.answer(r)
        }
        try a.type("he", "和")
        nonisolated(unsafe) var cut: OfflineOutcome?
        let finished = DispatchSemaphore(value: 0)
        nonisolated(unsafe) let device = a
        Thread.detachNewThread { cut = try? device.run(.sync); finished.signal() }
        entered.wait()
        try check(a.ask("swap") == "ok", "换核心时旧核心的引用全部放下")
        slow.signal()
        finished.wait()
        server.respond(dav.answer)
        try check(cut?.ok == false, "换核心前的任务不算完成：\(String(describing: cut))")
        try check(try a.state.joined && a.actions.core.code() == code, "换核心后状态还在")
        try a.sync()
        try check(try a.state.phase == .ok, "换核心后能接着同步")
        // 一边不停地读状态一边换：调用还没返回时不能销毁服务
        let core = a.actions.core, stop = DispatchSemaphore(value: 0), readers = DispatchGroup()
        for _ in 0..<4 {
            readers.enter()
            Thread.detachNewThread {
                while stop.wait(timeout: .now()) == .timedOut { _ = try? core.state() }
                readers.leave()
            }
        }
        for _ in 0..<5 { try check(a.ask("swap") == "ok", "读状态的同时换核心") }
        for _ in 0..<4 { stop.signal() }
        readers.wait()
        try check(try a.state.joined, "换了几次后仍在同步里")
        try check(a.ask("overlap") == "ok" && (try a.state.joined), "等正在用的调用返回后才销毁")

        // 断网
        server.respond { _ in .init(hangUp: true) }
        try b.type("xing", "行")
        try check(b.run(.sync).failure == "network" && (try OfflineText.detail(b.state)).contains("连不上"), "断网时说明原因")
        server.respond(dav.answer)
        try b.sync()

        // 换码：另一台停下并提示，重新加入时不用再填密码
        try check(a.run(.rotate).ok && (try a.actions.core.code()) != code, "更换同步码")
        try check(b.run(.sync).moved && (try b.state.phase) == .moved && (try b.state.movedBy) == "a", "另一台停下，说明是谁换的")
        guard let again = OfflineInvite.parse(try a.actions.core.invite(RemoteService.load(from: a.dir)!)) else { throw Failure(detail: "认不出新的加入信息") }
        draft.password = ""
        try check(b.actions.set(up: draft, .join(code: again.code)) == .done(note: nil), "重新加入，密码沿用")
        try b.sync()
        try a.sync()
        try check(try a.state.current.count == 2 && a.state.oldSpaces == 1, "换码后又是两台")

        // 清理旧文件，只留换码标记
        let mid = dav.names.count
        try check(a.run(.cleanOld, force: true).ok && (try a.state.oldSpaces) == 0, "清理旧文件")
        try check(mid == 5 && dav.names.count == 3 && dav.names.filter { $0.hasSuffix(".moved") }.count == 1, "旧文件删掉，标记保留：\(mid) → \(dav.names)")

        // 清理旧设备。那台关着的类别没合并过，要先问
        guard let old = try a.state.current.first(where: { !$0.isSelf }) else { throw Failure(detail: "没有另一台设备") }
        let asked = try a.run(.remove(slot: old.slot))
        if !asked.ok { try check(asked.blocked == old.slot && dav.names.count == 3, "没合并的内容先问，不删：\(asked)") }
        try check(try a.run(.remove(slot: old.slot), force: true).ok && dav.names.count == 2 && a.state.current.count == 1, "清理旧设备")

        // 停用
        try b.actions.leave()
        try check(try !b.state.joined && b.secrets.keys.isEmpty && RemoteService.load(from: b.dir) == nil && b.ask("first he") != "", "停用后本机的密码和设置都删掉，词库照用")
        try check(server.requests.allSatisfy { $0.target.hasPrefix("/dav/Suzu/") }, "只访问同步目录")
    }

    static func fixture(in root: URL) throws -> URL {
        let shared = root.appendingPathComponent("shared")
        try FileManager.default.createDirectory(at: shared, withIntermediateDirectories: true)
        for (name, text) in [
            "default.yaml": "config_version: '1.0'\nschema_list:\n  - schema: rime_ice\nmenu: {page_size: 5}\n",
            "rime_ice.schema.yaml": """
                schema: {schema_id: rime_ice, name: 测试, version: '1.0'}
                switches:
                  - {name: ascii_mode, reset: 0}
                menu: {page_size: 5}
                engine:
                  processors: [speller, selector, navigator, express_editor]
                  segmentors: [abc_segmentor]
                  translators: [script_translator]
                speller: {alphabet: zyxwvutsrqponmlkjihgfedcba}
                translator: {dictionary: rime_ice, enable_user_dict: true}

                """,
            "rime_ice.dict.yaml": "---\nname: rime_ice\nversion: '1.0'\nsort: by_weight\n...\n行\txing\t300\n星\txing\t100\n和\the\t300\n河\the\t100\n",
        ] { try text.write(to: shared.appendingPathComponent(name), atomically: true, encoding: .utf8) }
        return shared
    }
}
