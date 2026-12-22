import Foundation

/// 核心里的一条蓝牙连接（suzu_core.h 的 suzu_sync_link_*），两种角色共用。
/// 核心持有它的一份引用，到 closed 回调为止；句柄在那之后才释放。
final class SyncLink: @unchecked Sendable {
    /// 核心关闭连接的原因（packet_stream.h 的 LinkClose）里要区别对待的
    static let closeVersion: Int32 = 4
    static let closeDuplicate: Int32 = Int32(SUZU_SYNC_LINK_DUPLICATE)
    static let maxPacket = 512

    private let core: CoreHandle
    private let send: @Sendable (SyncLink, Data) -> Int32
    private let closed: @Sendable (SyncLink, Int32) -> Void
    private var raw: OpaquePointer?
    private var api: SuzuCoreApi { core.library.api.pointee }

    /// send、closed 都在核心的线程上回调。send：1 已交给系统，0 队列满（腾出后调 [ready]），-1 断了
    init(core: CoreHandle, send: @escaping @Sendable (SyncLink, Data) -> Int32,
         closed: @escaping @Sendable (SyncLink, Int32) -> Void) {
        self.core = core
        self.send = send
        self.closed = closed
    }

    func open(_ sync: OpaquePointer, central: Bool, maxPacket: Int) -> Bool {
        let retained = Unmanaged.passRetained(self)
        let status = api.suzu_sync_link_open?(sync, central, Int32(min(maxPacket, Self.maxPacket)), { user, data, size in
            guard let user, let data else { return -1 }
            let link = Unmanaged<SyncLink>.fromOpaque(user).takeUnretainedValue()
            return link.send(link, Data(bytes: data, count: Int(size)))
        }, { user, reason in
            guard let user else { return }
            let link = Unmanaged<SyncLink>.fromOpaque(user).takeRetainedValue()
            link.closed(link, reason)
        }, retained.toOpaque(), &raw)
        guard status == SUZU_OK, let raw else {
            retained.release()
            return false
        }
        api.suzu_sync_link_start?(raw)
        return true
    }

    func receive(_ data: Data) {
        guard let raw else { return }
        data.withUnsafeBytes { p in
            guard let base = p.bindMemory(to: UInt8.self).baseAddress else { return }
            api.suzu_sync_link_packet?(raw, base, Int32(p.count))
        }
    }

    func ready() { if let raw { api.suzu_sync_link_ready?(raw) } }
    func close(down: Bool) { if let raw { api.suzu_sync_link_close?(raw, down) } }

    /// closed 之后、不会再有别的调用时才能用。要等核心的发送线程收尾，它可能正等着蓝牙队列，所以换到别的线程做
    func free() {
        DispatchQueue.global(qos: .utility).async { [self] in
            if let raw { api.suzu_sync_link_free?(raw) }
            raw = nil
        }
    }
}
