// Suzu Input Core 的 Swift 薄封装。只做 C 句柄与 Swift 类型之间的转换，不含输入逻辑。
import Foundation

enum SuzuNotifications {
    static let deploy = Notification.Name("izumiii.suzu.inputmethod.Suzu.deploy")
    static let sync = Notification.Name("izumiii.suzu.inputmethod.Suzu.sync")
}

enum CoreBridge {
    /// 握手：确认核心的 ABI 主版本与前端一致。
    static func handshake() -> (status: SuzuStatus, info: SuzuBuildInfo) {
        var info = SuzuBuildInfo()
        info.struct_size = UInt32(MemoryLayout<SuzuBuildInfo>.size)
        let status = suzu_core_handshake(UInt32(SUZU_CORE_ABI_VERSION), &info)
        return (status, info)
    }

    /// 首次启动时若 Suzu 用户目录尚无模型文件，尝试只读软链复用 ~/Library/Rime 下的 suzu.gguf / suzu.vocab.txt。
    /// 绝不修改 ~/Library/Rime。
    @discardableResult
    static func ensureModelSymlinksIfAvailable(userDataDir: URL, rimeDir: URL? = nil) -> Bool {
        let fm = FileManager.default
        let sourceDir = rimeDir ?? fm.homeDirectoryForCurrentUser.appendingPathComponent("Library/Rime", isDirectory: true)
        let dstModel = userDataDir.appendingPathComponent("suzu.gguf")
        let dstVocab = userDataDir.appendingPathComponent("suzu.vocab.txt")
        let srcModel = sourceDir.appendingPathComponent("suzu.gguf")
        let srcVocab = sourceDir.appendingPathComponent("suzu.vocab.txt")

        var linkedAny = false
        if !fm.fileExists(atPath: dstModel.path) && !isBrokenSymlink(dstModel.path),
           fm.fileExists(atPath: srcModel.path) {
            if (try? fm.createSymbolicLink(at: dstModel, withDestinationURL: srcModel)) != nil {
                linkedAny = true
            }
        }
        if !fm.fileExists(atPath: dstVocab.path) && !isBrokenSymlink(dstVocab.path),
           fm.fileExists(atPath: srcVocab.path) {
            if (try? fm.createSymbolicLink(at: dstVocab, withDestinationURL: srcVocab)) != nil {
                linkedAny = true
            }
        }
        return linkedAny
    }

    private static func isBrokenSymlink(_ path: String) -> Bool {
        (try? FileManager.default.destinationOfSymbolicLink(atPath: path)) != nil
    }

    /// `Suzu --handshake`：不注册输入法，只走一遍握手、创建核心与会话、按键和释放快照。
    static func runHandshakeCheck() -> Bool {
        let (status, info) = handshake()
        guard status == SUZU_OK else {
            print("握手失败：status \(status.rawValue)")
            return false
        }
        let rimeVersion = info.librime_version.map { String(cString: $0) } ?? "-"
        print("Suzu Input Core \(String(cString: info.core_version)) (\(String(cString: info.git_commit)))，"
            + "ABI \(info.abi_version)，librime \(rimeVersion)，rime+lua \(info.has_rime)，ai \(info.has_ai)")

        let dir = FileManager.default.temporaryDirectory.path
        guard let core = CoreHandle(sharedDataDir: dir, userDataDir: dir) else {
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
        return info.has_rime && snap.serial == 1 && key.serial == 2 && !key.handled
    }
}

/// 核心实例。一个进程一个。suzu_core.h 约定 SuzuCore 的函数可在任意线程调用，所以可以跨线程传递。
final class CoreHandle: @unchecked Sendable {
    let raw: OpaquePointer

    init?(sharedDataDir: String, userDataDir: String, eventCallback: SuzuEventCallback? = nil) {
        var out: OpaquePointer?
        let status = sharedDataDir.withCString { shared in
            userDataDir.withCString { user in
                "rime.suzu".withCString { appName in
                    var config = SuzuCoreConfig()
                    config.struct_size = UInt32(MemoryLayout<SuzuCoreConfig>.size)
                    config.shared_data_dir = shared
                    config.user_data_dir = user
                    config.app_name = appName
                    config.event_callback = eventCallback
                    return suzu_core_create(&config, &out)
                }
            }
        }
        guard status == SUZU_OK, let out else { return nil }
        raw = out
    }

    deinit { suzu_core_destroy(raw) }

    func makeSession() -> SessionHandle? { SessionHandle(core: self) }
    var isDeploying: Bool { suzu_core_deploy_state(raw) == SUZU_DEPLOY_RUNNING }

    @discardableResult
    func deploy(fullCheck: Bool = true) -> SuzuStatus {
        suzu_core_deploy(raw, fullCheck)
    }

    @discardableResult
    func syncUserData() -> SuzuStatus {
        suzu_core_sync_user_data(raw)
    }

    func aiStatus() -> SuzuAiStatus? {
        var status = SuzuAiStatus()
        status.struct_size = UInt32(MemoryLayout<SuzuAiStatus>.size)
        return suzu_core_ai_get_status(raw, &status) == SUZU_OK ? status : nil
    }

    @discardableResult
    func setAIEnabled(_ enabled: Bool) -> SuzuStatus {
        suzu_core_ai_set_enabled(raw, enabled)
    }

    func resetAI() { _ = suzu_core_ai_reset_breaker(raw) }

    func schemaListJSON() -> String? {
        var ptr: UnsafeMutablePointer<CChar>?
        guard suzu_core_schema_list_json(raw, &ptr) == SUZU_OK, let ptr else { return nil }
        defer { suzu_string_free(ptr) }
        return String(cString: ptr)
    }

    func diagnosticsJSON() -> String? {
        var ptr: UnsafeMutablePointer<CChar>?
        guard suzu_core_diagnostics_json(raw, &ptr) == SUZU_OK, let ptr else { return nil }
        defer { suzu_string_free(ptr) }
        return String(cString: ptr)
    }

    func handleSIGTERM() -> any DispatchSourceSignal {
        let source = DispatchSource.makeSignalSource(signal: SIGTERM, queue: .global(qos: .userInitiated))
        signal(SIGTERM, SIG_IGN)
        source.setEventHandler { [self] in
            suzu_core_mark_planned_exit(raw)
            _exit(EXIT_SUCCESS)
        }
        source.activate()
        return source
    }
}

/// 会话操作在主线程串行调用，只有 setHostContext 可由后台调用。
/// 后台持有本对象期间，C 会话和核心都保持有效。
final class SessionHandle: @unchecked Sendable {
    private let raw: OpaquePointer
    private let core: CoreHandle

    fileprivate init?(core: CoreHandle) {
        var out: OpaquePointer?
        guard suzu_session_create(core.raw, &out) == SUZU_OK, let out else { return nil }
        raw = out
        self.core = core
    }

    deinit { suzu_session_destroy(raw) }

    func activate(appID: String?, secureInput: Bool) -> Snapshot? {
        var host = SuzuHostInfo()
        host.struct_size = UInt32(MemoryLayout<SuzuHostInfo>.size)
        host.secure_input = secureInput
        return withOptionalCString(appID) { app in
            host.app_id = app
            return take { suzu_session_activate(raw, &host, $0) }
        }
    }

    func deactivate() -> Snapshot? { take { suzu_session_deactivate(raw, $0) } }

    func processKey(keycode: Int32, modifiers: Int32) -> Snapshot? {
        take { suzu_session_process_key(raw, keycode, modifiers, $0) }
    }

    func command(_ command: SuzuCommand, _ argument: Int32 = 0) -> Snapshot? {
        take { suzu_session_command(raw, Int32(command.rawValue), argument, $0) }
    }

    func snapshot() -> Snapshot? {
        take { suzu_session_snapshot(raw, $0) }
    }

    func getOption(_ name: String) -> Bool? {
        var value = false
        let status = name.withCString { suzu_session_get_option(raw, $0, &value) }
        return status == SUZU_OK ? value : nil
    }

    func setOption(_ name: String, value: Bool) -> Snapshot? {
        name.withCString { cName in
            take { suzu_session_set_option(raw, cName, value, $0) }
        }
    }

    func selectSchema(_ schemaID: String) -> Snapshot? {
        schemaID.withCString { cID in
            take { suzu_session_select_schema(raw, cID, $0) }
        }
    }

    func setHostContext(_ text: String?, generation: UInt64) {
        withOptionalCString(text) { content in
            var context = SuzuHostContext()
            context.struct_size = UInt32(MemoryLayout<SuzuHostContext>.size)
            context.text_before_cursor = content
            context.source = Int32((text == nil ? SUZU_CONTEXT_NONE : SUZU_CONTEXT_AX).rawValue)
            context.generation = generation
            _ = suzu_session_set_host_context(raw, &context)
        }
    }

    private func take(_ call: (UnsafeMutablePointer<UnsafePointer<SuzuSnapshot>?>) -> SuzuStatus) -> Snapshot? {
        var ptr: UnsafePointer<SuzuSnapshot>?
        guard call(&ptr) == SUZU_OK, let ptr else { return nil }
        return Snapshot(ptr)
    }
}

/// 不可变快照。拥有核心分配的内存，释放时归还核心。
final class Snapshot {
    private let ptr: UnsafePointer<SuzuSnapshot>

    fileprivate init(_ ptr: UnsafePointer<SuzuSnapshot>) { self.ptr = ptr }
    deinit { suzu_snapshot_release(ptr) }

    var serial: UInt64 { ptr.pointee.serial }
    var handled: Bool { ptr.pointee.handled }
    var changed: UInt32 { ptr.pointee.changed }
    var commitText: String? { ptr.pointee.commit_text.map { String(cString: $0) } }
    var preedit: String { String(cString: ptr.pointee.preedit) }
    var rawInput: String? {
        guard ptr.pointee.struct_size >= MemoryLayout<SuzuSnapshot>.size else { return nil }
        return ptr.pointee.raw_input.map { String(cString: $0) }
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
