import AppKit

/// 用户填的服务设置，还没有保存
struct OfflineDraft: Equatable, Sendable {
    var service = ""
    var server = ""                          // 不含端口
    var port = ""
    var account = ""
    var password = ""                        // 只改别的时可以留空，沿用已存的
    var allowsHTTP = false

    init(service: String = "", address: String = "", account: String = "", password: String = "", allowsHTTP: Bool = false) {
        (self.service, self.account, self.password, self.allowsHTTP) = (service, account, password, allowsHTTP)
        self.address = address
    }

    var address: String {
        get { RemoteAddress.join(server, port: port) }
        set { (server, port) = RemoteAddress.split(newValue) }
    }

    var remote: RemoteService {
        RemoteService(service: service, address: RemoteAddress.normalize(address)?.absoluteString ?? address, account: account.trimmingCharacters(in: .whitespaces),
                      allowsHTTP: allowsHTTP && usesHTTP)
    }

    var usesHTTP: Bool { RemoteAddress.normalize(address)?.scheme == "http" }
    /// 只有内网才显示 http 开关。没写协议时也显示，可能只有 http 能连上
    var offersHTTP: Bool { (usesHTTP || !address.contains("://")) && RemoteAddress.mayUseHTTP(host: RemoteAddress.normalize(address)?.host() ?? "") }

    /// 联网之前就看得出的问题。beforeFinding：地址还没找过，先不管用的是 http 还是 https
    func problem(hasPassword: Bool, beforeFinding: Bool = false) -> String? {
        switch RemoteAddress.check(server, port: port) {
        case .empty: return String(localized: "请填写地址")
        case .server: return String(localized: "地址的格式不对")
        case .port: return String(localized: "端口要在 1 到 65535 之间")
        case nil: break
        }
        if account.trimmingCharacters(in: .whitespaces).isEmpty { return String(localized: "请填写账号") }
        if password.isEmpty && !hasPassword { return String(localized: "请填写密码") }
        if usesHTTP && !offersHTTP { return String(localized: "只能使用 https 地址") }
        if usesHTTP && !allowsHTTP && !beforeFinding { return String(localized: "请先允许不加密的连接") }
        return nil
    }
}

/// 离线同步的动作（ime-303）：把核心、网络、密码和本机设置合在一起。都会阻塞，在后台线程调用
struct OfflineActions: Sendable {
    let userDataDir: URL
    var secrets: any SecretStore = KeychainSecrets()
    var options = RemoteHTTP.Options()

    var core: OfflineCore { OfflineCore(userDataDir: userDataDir) }

    enum Setup: Equatable, Sendable {
        case create(evenIfFound: Bool)       // 第一台设备。目录里已有别的同步时先问
        case join(code: String)
        case edit                            // 只改服务设置
    }

    enum Result: Equatable, Sendable {
        case done(note: String?)
        case found                           // 目录里已经有 Suzu 同步
        case failed(String)
    }

    func hasPassword(for draft: OfflineDraft, saved: RemoteService?) -> Bool { saved?.secretKey == draft.remote.secretKey }

    /// 地址没写全时先找到完整的，不带账号。主机还是用户写的那个，所以找到后可以接着登录
    func locate(_ draft: OfflineDraft, options: RemoteHTTP.Options = .init(idleTimeout: 8)) -> (draft: OfflineDraft, problem: String?) {
        var draft = draft
        switch RemoteFinder.find(draft.address, options: options) {
        case .failed(let why): return (draft, OfflineText.reason(why))
        case .address(let url): draft.address = url.absoluteString
        }
        return (draft, draft.usesHTTP && !draft.allowsHTTP ? String(localized: "这个地址只能用不加密的连接，请先允许") : nil)
    }

    /// 登录并试一遍读写，什么也不保存。返回问题，没有问题时为 nil
    func test(_ draft: OfflineDraft, handle: (OfflineRunner) -> Void = { _ in }) -> String? {
        let next = draft.remote
        if let problem = draft.problem(hasPassword: hasPassword(for: draft, saved: RemoteService.load(from: userDataDir))) { return problem }
        guard let root = next.root else { return String(localized: "地址的格式不对") }
        guard let password = draft.password.isEmpty ? secrets.read(next.secretKey) : draft.password else { return String(localized: "请填写密码") }
        let runner = OfflineRunner(service: next, root: root, password: password, core: core, options: options)
        handle(runner)
        let p = runner.probe()
        return p.error.isEmpty && !runner.isCancelled ? nil : OfflineText.probe(p)
    }

    /// 检查通过后才保存。用 handle 交出正在做的检查，供界面取消
    func set(up draft: OfflineDraft, _ kind: Setup, handle: (OfflineRunner) -> Void = { _ in }) -> Result {
        let saved = RemoteService.load(from: userDataDir), next = draft.remote
        let known = hasPassword(for: draft, saved: saved)
        if let problem = draft.problem(hasPassword: known) { return .failed(problem) }
        guard let root = next.root else { return .failed(String(localized: "地址的格式不对")) }
        guard let password = draft.password.isEmpty ? secrets.read(next.secretKey) : draft.password else { return .failed(String(localized: "请填写密码")) }
        guard let lock = OfflineLock.forUser(userDataDir) else { return .failed(OfflineText.core(OfflineCore.Failure(status: .busy))) }
        defer { withExtendedLifetime(lock) {} }

        let runner = OfflineRunner(service: next, root: root, password: password, core: core, options: options)
        handle(runner)
        let p = runner.probe()
        guard p.error.isEmpty, !runner.isCancelled else { return .failed(OfflineText.probe(p)) }
        if kind == .create(evenIfFound: false), p.spaces > 0 { return .found }

        if !draft.password.isEmpty, !secrets.write(next.secretKey, password) { return .failed(String(localized: "密码没能存入钥匙串")) }
        do {
            switch kind {
            case .create: try core.create()
            case .join(let code): try core.join(code)
            case .edit: break
            }
        } catch let e as OfflineCore.Failure where e.status == .already {
            // 已经在同步了，只更新服务设置
        } catch {
            if !known { secrets.remove(next.secretKey) }
            return .failed(OfflineText.core(error))
        }
        do { try next.save(to: userDataDir) } catch { return .failed(String(localized: "设置没有保存")) }
        if let saved, saved.secretKey != next.secretKey { secrets.remove(saved.secretKey) }
        change { ($0.failure, $0.failures, $0.notBefore, $0.needsUser) = ("", 0, nil, false) }
        return .done(note: p.left_over ? String(localized: "服务器上留下了一个检查用的小文件，可以删除") : nil)
    }

    /// 没有服务设置或密码时返回 nil
    func runner() -> (OfflineRunner, server: String)? {
        guard let s = RemoteService.load(from: userDataDir), let root = s.root, let password = secrets.read(s.secretKey) else { return nil }
        return (OfflineRunner(service: s, root: root, password: password, core: core, options: options), s.identity)
    }

    /// 改核心里的记录时，后台任务要先停下
    func exclusively(_ body: () throws -> Void) throws {
        guard let lock = OfflineLock.forUser(userDataDir) else { throw OfflineCore.Failure(status: .busy) }
        try withExtendedLifetime(lock) { try body() }
    }

    func leave() throws {
        try exclusively { try core.leave() }
        if let s = RemoteService.load(from: userDataDir) { secrets.remove(s.secretKey) }
        RemoteService.remove(from: userDataDir)
    }
}

/// WebDAV 同步在同步页上的状态。离开页面后同步继续做，所以每个用户目录共用一个
@MainActor
final class OfflineStore: ObservableObject {
    private static var stores: [String: OfflineStore] = [:]

    static func shared(_ userDataDir: URL) -> OfflineStore {
        if let s = stores[userDataDir.path] { return s }
        let s = OfflineStore(OfflineActions(userDataDir: userDataDir))
        stores[userDataDir.path] = s
        return s
    }

    @Published private(set) var state: OfflineState?      // nil：还没读到
    @Published private(set) var service: RemoteService?
    @Published private(set) var working: OfflineTask?
    @Published private(set) var needsPassword = false
    @Published private(set) var auto = true
    /// 这些设备的内容还没有合并，等用户决定要不要继续
    @Published var blocked: Blocked?
    /// 另一台设备经蓝牙发来的设置，等用户确认
    @Published var offer: Received?

    struct Received: Equatable {
        let from: String
        let offer: OfflineOffer
    }

    /// 可以把设置发给别的设备
    var canOffer: Bool { state.map { $0.joined && $0.phase != .moved } == true && service != nil && !needsPassword }

    struct Blocked: Equatable {
        let task: OfflineTask
        let devices: [OfflineState.Device]
    }

    let actions: OfflineActions
    private var runner: OfflineRunner?
    private var timer: Timer?

    init(_ actions: OfflineActions) {
        self.actions = actions
        service = RemoteService.load(from: actions.userDataDir)
        auto = OfflineAuto.load(from: actions.userDataDir).on
    }

    /// 只供界面预览
    init(preview state: OfflineState, service: RemoteService?, working: OfflineTask? = nil) {
        actions = OfflineActions(userDataDir: FileManager.default.temporaryDirectory)
        self.state = state
        self.service = service
        self.working = working
        previews = true
    }

    private var previews = false

    func appear() {
        guard !previews else { return }
        refresh()
        timer?.invalidate()
        timer = Timer.scheduledTimer(withTimeInterval: 5, repeats: true) { [weak self] _ in Task { @MainActor in self?.refresh() } }
    }

    func disappear() {
        timer?.invalidate()
        timer = nil
    }

    func refresh() {
        guard !previews else { return }
        let core = actions.core
        Task.detached(priority: .userInitiated) {
            let s = try? core.state()
            await MainActor.run {
                if let s, s != self.state { self.state = s }
            }
        }
        service = RemoteService.load(from: actions.userDataDir)
        auto = OfflineAuto.load(from: actions.userDataDir).on
    }

    func setAuto(_ on: Bool) {
        auto = on
        actions.change { $0.on = on }
    }

    // MARK: - 同步

    func run(_ task: OfflineTask, force: Bool = false) {
        guard working == nil else { return }
        working = task
        let actions = actions
        Task.detached(priority: .userInitiated) {
            let outcome = actions.perform(task, force: force) { r in Task { @MainActor in self.runner = r } }
            let state = try? actions.core.state()
            await MainActor.run { self.finish(task, outcome, state) }
        }
    }

    func cancel() { runner?.cancel() }

    private func finish(_ task: OfflineTask, _ outcome: OfflineOutcome?, _ next: OfflineState?) {
        working = nil
        runner = nil
        needsPassword = outcome == nil
        if let next { state = next }
        guard let r = outcome else { return }
        let slots = Set(r.blocked.split(separator: "\n").map(String.init))
        if !slots.isEmpty {
            blocked = Blocked(task: task, devices: (state?.devices ?? []).filter { slots.contains($0.slot) })
        } else if r.ok {
            AppToast.shared.show(Self.done(task), .success)
        } else if r.busy {
            AppToast.shared.show(next == nil ? OfflineText.core(OfflineCore.Failure(status: nil)) : OfflineText.core(OfflineCore.Failure(status: .busy)), .error)
        } else if r.failure == "busy", r.retry_after > 0 {
            AppToast.shared.show(String(localized: "服务器限制了访问次数，请 \((r.retry_after + 59) / 60) 分钟后再试"), .error)
        } else if r.failure != "cancelled", !r.moved {
            AppToast.shared.show(OfflineText.reason(r.failure.isEmpty ? r.error : r.failure), .error)
        }
    }

    private static func done(_ task: OfflineTask) -> String {
        switch task {
        case .sync: String(localized: "同步完成")
        case .rotate: String(localized: "同步码已更换，请让其他设备重新加入")
        case .cleanOld: String(localized: "旧文件已清理")
        case .remove: String(localized: "旧设备已清理")
        }
    }

    // MARK: - 经蓝牙传设置

    /// 准备好要发的内容。没有时已经提示过原因
    func makeOffer() async -> OfflineOffer? {
        let actions = actions
        switch await Task.detached(priority: .userInitiated, operation: { actions.offer() }).value {
        case .ready(let v): return v
        case .failed(let why):
            AppToast.shared.show(why, .error)
            return nil
        }
    }

    func receive(_ text: String, from name: String) {
        guard let v = OfflineOffer.parse(text) else { return AppToast.shared.show(String(localized: "“\(name)”发来的设置读不了，请把两台设备都更新到最新版本"), .error) }
        let actions = actions
        Task {
            if await Task.detached(priority: .userInitiated, operation: { actions.conflicts(with: v) }).value {
                AppToast.shared.show(String(localized: "“\(name)”发来了 WebDAV 设置，但本机正在用另一个 WebDAV 同步，请先停用"), .error)
            } else {
                offer = Received(from: name, offer: v)
            }
        }
    }

    // MARK: - 设置

    func test(_ draft: OfflineDraft) async -> String? {
        let actions = actions
        let problem = await Task.detached(priority: .userInitiated) {
            actions.test(draft) { r in Task { @MainActor in self.runner = r } }
        }.value
        runner = nil
        return problem
    }

    /// 检查并保存，成功后接着同步一次
    func set(up draft: OfflineDraft, _ kind: OfflineActions.Setup) async -> OfflineActions.Result {
        let actions = actions
        let result = await Task.detached(priority: .userInitiated) {
            actions.set(up: draft, kind) { r in Task { @MainActor in self.runner = r } }
        }.value
        runner = nil
        if case .done(let note) = result {
            service = RemoteService.load(from: actions.userDataDir)
            needsPassword = false
            if let note { AppToast.shared.show(note) }
            run(.sync)
        }
        return result
    }

    func set(_ part: OfflinePart, _ on: Bool) {
        if on { state?.on.insert(part) } else { state?.on.remove(part) }
        act({ a in try a.exclusively { try a.core.set(part, on) } }) { self.run(.sync) }   // 关掉的一类马上从服务器上拿掉
    }

    func leave() { act({ try $0.leave() }) { self.service = nil } }

    /// 读同步码或加入信息，只在用户点了查看或复制时调用
    func secret(_ read: @escaping @Sendable (OfflineActions) throws -> String) async -> String? {
        let actions = actions
        let r = await Task.detached(priority: .userInitiated) { Swift.Result { try read(actions) } }.value
        switch r {
        case .success(let s) where !s.isEmpty: return s
        case .success: AppToast.shared.show(String(localized: "没有完成，请稍后再试"), .error)
        case .failure(let e): AppToast.shared.show(OfflineText.core(e), .error)
        }
        return nil
    }

    private func act(_ body: @escaping @Sendable (OfflineActions) throws -> Void, then: @escaping @MainActor () -> Void) {
        let actions = actions
        Task.detached(priority: .userInitiated) {
            let r = Swift.Result { try body(actions) }
            let state = try? actions.core.state()
            await MainActor.run {
                if let state { self.state = state }
                switch r {
                case .success: then()
                case .failure(let e): AppToast.shared.show(OfflineText.core(e), .error)
                }
            }
        }
    }
}

@MainActor
enum Clipboard {
    /// 标记为敏感内容，剪贴板历史工具据此不记录
    static func copySecret(_ text: String, to board: NSPasteboard = .general) {
        board.clearContents()
        board.setString(text, forType: .string)
        board.setString("", forType: NSPasteboard.PasteboardType("org.nspasteboard.ConcealedType"))
    }
}
