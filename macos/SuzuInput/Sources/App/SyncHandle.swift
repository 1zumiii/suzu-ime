import Foundation
import os

/// 核心的同步服务，蓝牙同步与离线同步共用一个。用到时才建；换核心和退出时先等正在调用的结束再销毁。
final class SyncHandle: @unchecked Sendable {
    struct Open {
        let core: CoreHandle
        let raw: OpaquePointer
    }

    private let lock = NSLock()
    private var waiting: CoreHandle?      // 已装好、还没启动服务的核心
    private var opened: Open?
    private var calls = DispatchGroup()   // 正在用 opened 的调用

    var current: Open? { lock.withLock { opened } }

    func attach(_ core: CoreHandle) {
        lock.withLock { waiting = core }
    }

    /// 已经建好就直接返回。核心不支持同步或还没装好时为 nil
    func open(name: String, user: UnsafeMutableRawPointer?, callback: SuzuSyncCallback?) -> Open? {
        lock.withLock {
            if let opened { return opened }
            guard let core = waiting, let create = core.library.api.pointee.suzu_sync_create else { return nil }
            var out: OpaquePointer?
            let status = name.withCString { n in "macos".withCString { create(core.raw, n, $0, callback, user, &out) } }
            guard status == SUZU_OK, let out else {
                Logger(subsystem: "izumiii.suzu.inputmethod", category: "sync").error("sync create failed \(status.rawValue)")
                return nil
            }
            waiting = nil
            opened = Open(core: core, raw: out)
            return opened
        }
    }

    /// 调用期间服务不会被销毁，所以 body 里不能长时间等待。没有服务时返回 nil
    func use<T>(_ body: (Open) -> T) -> T? {
        lock.lock()
        guard let open = opened else { lock.unlock(); return nil }
        let calls = calls
        calls.enter()
        lock.unlock()
        defer { calls.leave() }
        return body(open)
    }

    /// 摘下服务，之后的 use 都拿不到它。接着要交给 destroy
    func detach() -> (open: Open, calls: DispatchGroup)? {
        lock.withLock {
            waiting = nil
            guard let open = opened else { return nil }
            opened = nil
            defer { calls = DispatchGroup() }
            return (open, calls)
        }
    }

    /// 在后台等调用和进行中的同步结束，销毁服务，放下核心后再通知
    func destroy(_ old: (open: Open, calls: DispatchGroup)?, completion: @escaping @Sendable () -> Void) {
        guard let old else { completion(); return }
        nonisolated(unsafe) var held: (open: Open, calls: DispatchGroup)? = old
        DispatchQueue.global(qos: .utility).async {
            if let old = held {
                old.calls.wait()
                old.open.core.library.api.pointee.suzu_sync_destroy?(old.open.raw)
            }
            held = nil
            completion()
        }
    }
}
