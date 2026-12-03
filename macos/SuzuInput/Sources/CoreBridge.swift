// Suzu Input Core 的 Swift 薄封装。只做 C 句柄与 Swift 类型之间的转换，不含输入逻辑。
import Foundation

enum CoreBridge {
    /// 握手：确认核心的 ABI 主版本与前端一致。
    static func handshake() -> (status: SuzuStatus, info: SuzuBuildInfo) {
        var info = SuzuBuildInfo()
        info.struct_size = UInt32(MemoryLayout<SuzuBuildInfo>.size)
        let status = suzu_core_handshake(UInt32(SUZU_CORE_ABI_VERSION), &info)
        return (status, info)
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

    init?(sharedDataDir: String, userDataDir: String) {
        var out: OpaquePointer?
        let status = sharedDataDir.withCString { shared in
            userDataDir.withCString { user in
                "rime.suzu".withCString { appName in
                    var config = SuzuCoreConfig()
                    config.struct_size = UInt32(MemoryLayout<SuzuCoreConfig>.size)
                    config.shared_data_dir = shared
                    config.user_data_dir = user
                    config.app_name = appName
                    return suzu_core_create(&config, &out)
                }
            }
        }
        guard status == SUZU_OK, let out else { return nil }
        raw = out
    }

    deinit { suzu_core_destroy(raw) }

    func makeSession() -> SessionHandle? { SessionHandle(core: self) }
}

/// 一个宿主输入会话，归前端主线程所有。持有 core 的强引用，保证核心晚于会话销毁。
final class SessionHandle {
    let raw: OpaquePointer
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
    var candidateCount: Int { Int(ptr.pointee.candidate_count) }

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
