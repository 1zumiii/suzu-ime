// Suzu Input Core 的 Swift 薄封装。只做 C 句柄与 Swift 类型之间的转换，不含输入逻辑。
// 核心通过 CoreLibrary 的函数表调用（dlopen 打开），不在链接时绑定，升级时可在进程内换成新版本。
import Foundation

/// 打开的一份核心动态库。不卸载：旧版本换下后只留映射。
final class CoreLibrary: @unchecked Sendable {
    let url: URL
    let api: UnsafePointer<SuzuCoreApi>

    struct LoadError: LocalizedError {
        let detail: String
        var errorDescription: String? { detail }
    }

    private init(url: URL, api: UnsafePointer<SuzuCoreApi>) {
        self.url = url
        self.api = api
    }

    static func load(at url: URL) throws -> CoreLibrary {
        var buffer = [CChar](repeating: 0, count: 512)
        guard let api = suzu_core_api_load(url.path, &buffer, UInt(buffer.count)) else {
            throw LoadError(detail: String(cString: buffer))
        }
        return CoreLibrary(url: url, api: api)
    }

    /// 应用包里自带的核心：输入法进程是 Contents/Frameworks，测试程序是同目录下 Suzu.app 里的那份。
    static var bundledURL: URL {
        let inBundle = Bundle.main.bundleURL.appendingPathComponent("Contents/Frameworks/libsuzu_input_core.dylib")
        if FileManager.default.fileExists(atPath: inBundle.path) { return inBundle }
        return URL(fileURLWithPath: CommandLine.arguments[0]).deletingLastPathComponent()
            .appendingPathComponent("Suzu.app/Contents/Frameworks/libsuzu_input_core.dylib")
    }

    nonisolated(unsafe) private static var bundledCache: CoreLibrary?
    private static let bundledLock = NSLock()

    static func bundled() throws -> CoreLibrary {
        try bundledLock.withLock {
            if let bundledCache { return bundledCache }
            let lib = try load(at: bundledURL)
            bundledCache = lib
            return lib
        }
    }

    /// 握手：确认核心的 ABI 主版本与前端一致。
    func handshake() -> (status: SuzuStatus, info: SuzuBuildInfo) {
        var info = SuzuBuildInfo()
        info.struct_size = UInt32(MemoryLayout<SuzuBuildInfo>.size)
        let status = api.pointee.suzu_core_handshake(UInt32(SUZU_CORE_ABI_VERSION), &info)
        return (status, info)
    }
}

enum CoreBridge {
    /// `Suzu --handshake`：不注册输入法，只走一遍握手、创建核心与会话、按键和释放快照。
    static func runHandshakeCheck() -> Bool {
        let lib: CoreLibrary
        do { lib = try CoreLibrary.bundled() } catch {
            print("加载核心失败：\(error.localizedDescription)")
            return false
        }
        let (status, info) = lib.handshake()
        guard status == SUZU_OK else {
            print("握手失败：status \(status.rawValue)")
            return false
        }
        print("Suzu Input Core \(String(cString: info.core_version)) (\(String(cString: info.git_commit)))，"
            + "ABI \(info.abi_version)，ai \(info.has_ai)")

        let dir = FileManager.default.temporaryDirectory.path
        guard let core = CoreHandle(library: lib, sharedDataDir: dir, userDataDir: dir) else {
            print("创建核心失败")
            return false
        }
        guard let session = core.makeSession() else {
            print("创建会话失败")
            return false
        }
        guard let snap = session.activate(appID: "com.apple.TextEdit", secureInput: false),
              let key = session.processKey(keycode: 0x61, modifiers: 0) else {
            print("会话调用失败")
            return false
        }
        print("快照：serial \(snap.serial) → \(key.serial)，按键已处理 \(key.handled)，候选 \(key.candidateCount)")
        return info.has_ai && snap.serial == 1 && key.serial == 2 && !key.handled
    }
}

/// 核心实例。suzu_core.h 约定 SuzuCore 的函数可在任意线程调用，所以可以跨线程传递。
/// 会话和快照都持有它，最后一个引用放下时才销毁核心；换核心时据此等旧核心彻底收尾。
final class CoreHandle: @unchecked Sendable {
    let raw: OpaquePointer
    let library: CoreLibrary
    fileprivate var api: UnsafePointer<SuzuCoreApi> { library.api }

    init?(library: CoreLibrary, sharedDataDir: String, userDataDir: String, eventCallback: SuzuEventCallback? = nil) {
        self.library = library
        var out: OpaquePointer?
        let create = library.api.pointee.suzu_core_create
        let status = sharedDataDir.withCString { shared in
            userDataDir.withCString { user in
                "rime.suzu".withCString { appName in
                    var config = SuzuCoreConfig()
                    config.struct_size = UInt32(MemoryLayout<SuzuCoreConfig>.size)
                    config.shared_data_dir = shared
                    config.user_data_dir = user
                    config.app_name = appName
                    config.event_callback = eventCallback
                    return create(&config, &out)
                }
            }
        }
        guard status == SUZU_OK, let out else { return nil }
        raw = out
    }

    /// 用应用包自带的核心（测试与 --handshake 用）。
    convenience init?(sharedDataDir: String, userDataDir: String, eventCallback: SuzuEventCallback? = nil) {
        guard let lib = try? CoreLibrary.bundled() else { return nil }
        self.init(library: lib, sharedDataDir: sharedDataDir, userDataDir: userDataDir, eventCallback: eventCallback)
    }

    deinit {
        CoreHandle.clearSignalTarget(raw)
        api.pointee.suzu_core_destroy(raw)
    }

    func makeSession() -> SessionHandle? { SessionHandle(core: self) }
    func rebuildIndex() -> Bool {
        api.pointee.suzu_core_rebuild_index?(raw) == SUZU_OK
    }

    var isDeploying: Bool { api.pointee.suzu_core_deploy_state(raw) == SUZU_DEPLOY_RUNNING }

    @discardableResult
    func deploy(fullCheck: Bool = true) -> SuzuStatus {
        api.pointee.suzu_core_deploy(raw, fullCheck)
    }

    @discardableResult
    func syncUserData() -> SuzuStatus {
        api.pointee.suzu_core_sync_user_data(raw)
    }

    func aiStatus() -> SuzuAiStatus? {
        var status = SuzuAiStatus()
        status.struct_size = UInt32(MemoryLayout<SuzuAiStatus>.size)
        return api.pointee.suzu_core_ai_get_status(raw, &status) == SUZU_OK ? status : nil
    }

    @discardableResult
    func setAIEnabled(_ enabled: Bool) -> SuzuStatus {
        api.pointee.suzu_core_ai_set_enabled(raw, enabled)
    }

    func resetAI() { _ = api.pointee.suzu_core_ai_reset_breaker(raw) }

    private func takeString(_ call: (UnsafeMutablePointer<UnsafeMutablePointer<CChar>?>) -> SuzuStatus) -> String? {
        var ptr: UnsafeMutablePointer<CChar>?
        guard call(&ptr) == SUZU_OK, let ptr else { return nil }
        defer { api.pointee.suzu_string_free(ptr) }
        return String(cString: ptr)
    }

    func schemaListJSON() -> String? {
        takeString { api.pointee.suzu_core_schema_list_json(raw, $0) }
    }

    func diagnosticsJSON() -> String? {
        takeString { api.pointee.suzu_core_diagnostics_json(raw, $0) }
    }

    /// 光标换词的一个候选：start、end 是替换范围（相对传入文字的 Unicode 码位数），margin 为 nil 表示打不了分
    struct SwapOption: Sendable {
        let text: String
        let start: Int
        let end: Int
        let margin: Double?
    }

    /// 光标换词（可在任意线程调用，耗时可达数百毫秒）。被新的请求或 cancelCursorSwap 取代时返回 nil
    func cursorSwap(text: String, cursor: Int) -> [SwapOption]? {
        let lines = text.withCString { cText in
            takeString { api.pointee.suzu_core_cursor_swap(raw, cText, Int32(cursor), $0) }
        }
        guard let lines else { return nil }
        return lines.split(separator: "\n").compactMap { line in
            let f = line.split(separator: "\t", maxSplits: 3, omittingEmptySubsequences: false)
            guard f.count == 4, let s = Int(f[0]), let e = Int(f[1]), !f[3].isEmpty else { return nil }
            return SwapOption(text: String(f[3]), start: s, end: e, margin: Double(f[2]))
        }
    }

    func cancelCursorSwap() { api.pointee.suzu_core_cursor_swap_cancel(raw) }

    func reloadSettings() { _ = api.pointee.suzu_core_reload_settings(raw) }

    /// 查询用户词库里仍保留删除标记（commits < 0）的词条（可在后台线程调用，不阻塞输入）。
    func deletedWordsListJSON(query: String, offset: Int32, limit: Int32) -> (status: SuzuStatus, json: String) {
        guard let fn = api.pointee.suzu_core_deleted_words_list_json else {
            return (SUZU_E_NOT_IMPLEMENTED, "{\"error\":\"输入核心版本太旧，不支持恢复已删除词条\"}")
        }
        var out: UnsafeMutablePointer<CChar>?
        let st = query.withCString { q in
            fn(raw, q, offset, limit, &out)
        }
        defer { if let out { api.pointee.suzu_string_free(out) } }
        let json = out.map { String(cString: $0) } ?? (st == SUZU_E_NOT_READY ? "{\"error\":\"正在部署或同步词库，请稍后重试\"}" : "{}")
        return (st, json)
    }

    /// 精确恢复一条已删除的用户词条。
    func restoreDeletedWordJSON(dict: String, rawCode: String, text: String) -> (status: SuzuStatus, json: String) {
        guard let fn = api.pointee.suzu_core_deleted_word_restore_json else {
            return (SUZU_E_NOT_IMPLEMENTED, "{\"restored\":false,\"readonly\":false,\"error\":\"输入核心版本太旧，不支持恢复已删除词条\"}")
        }
        var out: UnsafeMutablePointer<CChar>?
        let st = dict.withCString { d in
            rawCode.withCString { rc in
                text.withCString { t in
                    fn(raw, d, rc, t, &out)
                }
            }
        }
        defer { if let out { api.pointee.suzu_string_free(out) } }
        let json = out.map { String(cString: $0) } ?? (st == SUZU_E_NOT_READY ? "{\"restored\":false,\"readonly\":false,\"error\":\"正在部署或同步词库，请稍后重试\"}" : "{}")
        return (st, json)
    }

    /// 动态个人词汇的筛选条件；日期形如 20261224，0 为不限
    struct PhraseQuery {
        var text = "", dayFrom: Int32 = 0, dayTo: Int32 = 0, sort: Int32 = 0

        func with<T>(_ body: (UnsafePointer<SuzuPhraseFilter>) -> T) -> T {
            text.withCString { q in
                var f = SuzuPhraseFilter()
                f.struct_size = UInt32(MemoryLayout<SuzuPhraseFilter>.size)
                f.query = q
                f.day_from = dayFrom
                f.day_to = dayTo
                f.sort = sort
                return withUnsafePointer(to: &f, body)
            }
        }
    }

    func phrasesJSON(_ query: PhraseQuery, offset: Int32, limit: Int32) -> (status: SuzuStatus, json: String) {
        guard let fn = api.pointee.suzu_core_phrases_list_json else { return (SUZU_E_NOT_IMPLEMENTED, "{}") }
        var out: UnsafeMutablePointer<CChar>?
        let st = query.with { fn(raw, $0, offset, limit, &out) }
        defer { if let out { api.pointee.suzu_string_free(out) } }
        return (st, out.map { String(cString: $0) } ?? "{}")
    }

    /// items 每行一条“编码<Tab>文字”。给了 matching 就删符合它的全部，items 里的留下
    func removePhrases(_ items: String, matching query: PhraseQuery? = nil) -> SuzuStatus {
        guard let query else { return api.pointee.suzu_core_phrases_remove?(raw, items, nil) ?? SUZU_E_NOT_IMPLEMENTED }
        guard let fn = api.pointee.suzu_core_phrases_remove_matching else { return SUZU_E_NOT_IMPLEMENTED }
        return query.with { fn(raw, $0, items, nil) }
    }

    func clearPhrases() -> SuzuStatus { api.pointee.suzu_core_phrases_clear?(raw) ?? SUZU_E_NOT_IMPLEMENTED }

    /// 方案配置里的字符串项；读不到时返回 nil
    func schemaString(_ key: String) -> String? {
        let text = key.withCString { cKey in
            takeString { api.pointee.suzu_core_config_get_json(raw, "rime_ice.schema", cKey, $0) }
        }
        guard let data = text?.data(using: .utf8) else { return nil }
        return (try? JSONSerialization.jsonObject(with: data, options: .fragmentsAllowed)) as? String
    }

    /// 方案配置里的布尔项；读不到时返回 nil
    func schemaBool(_ key: String) -> Bool? {
        let text = key.withCString { cKey in
            takeString { api.pointee.suzu_core_config_get_json(raw, "rime_ice.schema", cKey, $0) }
        }
        switch text?.trimmingCharacters(in: .whitespacesAndNewlines) {
        case "true", "1": return true
        case "false", "0": return false
        default: return nil
        }
    }

    // MARK: SIGTERM

    /// SIGTERM 处理函数要标记“计划内退出”的核心。换核心时先清掉再销毁旧核心，建好新核心后再设上。
    private struct SignalTarget {
        var raw: OpaquePointer?
        var api: UnsafePointer<SuzuCoreApi>?
    }
    nonisolated(unsafe) private static var signalTarget = SignalTarget()
    private static let signalLock = NSLock()

    /// 把本核心设为 SIGTERM 时要标记的核心
    func becomeSignalTarget() {
        CoreHandle.signalLock.withLock {
            CoreHandle.signalTarget = SignalTarget(raw: raw, api: api)
        }
    }

    private static func clearSignalTarget(_ raw: OpaquePointer) {
        signalLock.withLock {
            if signalTarget.raw == raw { signalTarget = SignalTarget() }
        }
    }

    /// 进程即将退出（收到 SIGTERM）：标记当前核心是按计划退出，不算崩溃。可在任何线程调用
    static func markPlannedExit() {
        let target = signalLock.withLock { signalTarget }
        if let raw = target.raw, let api = target.api { api.pointee.suzu_core_mark_planned_exit(raw) }
    }
}

/// 会话操作在主线程串行调用，只有 setHostContext 可由后台调用。
/// 后台持有本对象期间，C 会话和核心都保持有效。
final class SessionHandle: @unchecked Sendable {
    private let raw: OpaquePointer
    let core: CoreHandle
    private var api: UnsafePointer<SuzuCoreApi> { core.api }

    fileprivate init?(core: CoreHandle) {
        var out: OpaquePointer?
        guard core.api.pointee.suzu_session_create(core.raw, &out) == SUZU_OK, let out else { return nil }
        raw = out
        self.core = core
    }

    deinit { api.pointee.suzu_session_destroy(raw) }

    func activate(appID: String?, secureInput: Bool) -> Snapshot? {
        var host = SuzuHostInfo()
        host.struct_size = UInt32(MemoryLayout<SuzuHostInfo>.size)
        host.secure_input = secureInput
        return withOptionalCString(appID) { app in
            host.app_id = app
            return take { api.pointee.suzu_session_activate(raw, &host, $0) }
        }
    }

    func deactivate() -> Snapshot? { take { api.pointee.suzu_session_deactivate(raw, $0) } }

    func processKey(keycode: Int32, modifiers: Int32) -> Snapshot? {
        take { api.pointee.suzu_session_process_key(raw, keycode, modifiers, $0) }
    }

    func command(_ command: SuzuCommand, _ argument: Int32 = 0) -> Snapshot? {
        take { api.pointee.suzu_session_command(raw, Int32(command.rawValue), argument, $0) }
    }

    /// 紧接着的那个按键晚到了多少毫秒
    func noteLate(_ ms: Int32) {
        if ms > 0 { _ = command(SUZU_CMD_KEY_LATE, ms) }
    }

    /// 点击候选：带上点击时画面的页令牌，候选已经换过时核心不执行
    func select(_ index: Int32, on page: Snapshot?) -> Snapshot? {
        guard let token = page?.pageToken, token != 0, let call = api.pointee.suzu_session_page_command else {
            return command(SUZU_CMD_SELECT, index)
        }
        return take { call(raw, Int32(SUZU_CMD_SELECT.rawValue), token, index, $0) }
    }

    func snapshot() -> Snapshot? {
        take { api.pointee.suzu_session_snapshot(raw, $0) }
    }

    func getOption(_ name: String) -> Bool? {
        var value = false
        let status = name.withCString { api.pointee.suzu_session_get_option(raw, $0, &value) }
        return status == SUZU_OK ? value : nil
    }

    func setOption(_ name: String, value: Bool) -> Snapshot? {
        name.withCString { cName in
            take { api.pointee.suzu_session_set_option(raw, cName, value, $0) }
        }
    }

    func selectSchema(_ schemaID: String) -> Snapshot? {
        schemaID.withCString { cID in
            take { api.pointee.suzu_session_select_schema(raw, cID, $0) }
        }
    }

    func setHostContext(_ text: String?, generation: UInt64) {
        withOptionalCString(text) { content in
            var context = SuzuHostContext()
            context.struct_size = UInt32(MemoryLayout<SuzuHostContext>.size)
            context.text_before_cursor = content
            context.source = Int32((text == nil ? SUZU_CONTEXT_NONE : SUZU_CONTEXT_AX).rawValue)
            context.generation = generation
            _ = api.pointee.suzu_session_set_host_context(raw, &context)
        }
    }

    private func take(_ call: (UnsafeMutablePointer<UnsafePointer<SuzuSnapshot>?>) -> SuzuStatus) -> Snapshot? {
        var ptr: UnsafePointer<SuzuSnapshot>?
        guard call(&ptr) == SUZU_OK, let ptr else { return nil }
        return Snapshot(ptr, core: core)
    }
}

/// 不可变快照。拥有核心分配的内存，释放时归还给分配它的那个核心。
final class Snapshot {
    private let ptr: UnsafePointer<SuzuSnapshot>
    private let core: CoreHandle

    fileprivate init(_ ptr: UnsafePointer<SuzuSnapshot>, core: CoreHandle) {
        self.ptr = ptr
        self.core = core
    }
    deinit { core.api.pointee.suzu_snapshot_release(ptr) }

    var serial: UInt64 { ptr.pointee.serial }
    var handled: Bool { ptr.pointee.handled }
    var changed: UInt32 { ptr.pointee.changed }
    var commitText: String? { ptr.pointee.commit_text.map { String(cString: $0) } }
    var preedit: String { String(cString: ptr.pointee.preedit) }
    var rawInput: String? {
        guard has(\.raw_input) else { return nil }
        return ptr.pointee.raw_input.map { String(cString: $0) }
    }
    var pageToken: UInt64 { has(\.page_token) ? ptr.pointee.page_token : 0 }
    /// 旧版核心的快照可能没有末尾新加的字段
    private func has<T>(_ field: KeyPath<SuzuSnapshot, T>) -> Bool {
        guard let offset = MemoryLayout<SuzuSnapshot>.offset(of: field) else { return false }
        return Int(ptr.pointee.struct_size) >= offset + MemoryLayout<T>.size
    }
    var caret: Int { Int(ptr.pointee.preedit_caret) }
    var selectedStart: Int { Int(ptr.pointee.preedit_sel_start) }
    var selectedEnd: Int { Int(ptr.pointee.preedit_sel_end) }
    var composing: Bool { ptr.pointee.composing }
    var candidateCount: Int { Int(ptr.pointee.candidate_count) }
    var highlighted: Int { Int(ptr.pointee.highlighted) }
    var page: Int { Int(ptr.pointee.page_no) }
    var isLastPage: Bool { ptr.pointee.is_last_page }
    var schemaID: String { ptr.pointee.schema_id.map { String(cString: $0) } ?? "" }
    var schemaName: String { ptr.pointee.schema_name.map { String(cString: $0) } ?? "" }
    var asciiMode: Bool { ptr.pointee.ascii_mode }
    var fullShape: Bool { ptr.pointee.full_shape }
    var simplified: Bool { ptr.pointee.simplified }
    var asciiPunct: Bool { ptr.pointee.ascii_punct }
    var aiState: Int32 { ptr.pointee.ai_state }

    func candidate(at i: Int) -> (text: String, comment: String?, label: String?) {
        precondition(i >= 0 && i < candidateCount)
        let c = ptr.pointee.candidates[i]
        return (String(cString: c.text), c.comment.map { String(cString: $0) }, c.label.map { String(cString: $0) })
    }
}

private func withOptionalCString<R>(_ s: String?, _ body: (UnsafePointer<CChar>?) -> R) -> R {
    guard let s else { return body(nil) }
    return s.withCString { body($0) }
}
