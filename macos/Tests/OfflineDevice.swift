import Foundation

/// 扮演一台设备上的输入法进程：真的核心，加上控制通道里离线同步的一侧。从标准输入读命令，每条答一行
final class OfflineDevice: @unchecked Sendable {
    private let shared: String
    private let user: URL
    private let service = SyncHandle()
    private let offline = OfflineHost()
    private var core: CoreHandle?

    init(user: URL, shared: String) {
        self.user = user
        self.shared = shared
    }

    func run() -> Int32 {
        guard install() else { return 1 }
        UserDictControlServer.shared.start(userDataDir: user) { [self] req in
            _ = service.open(name: user.lastPathComponent, user: Unmanaged.passUnretained(offline).toOpaque()) { host, event, detail in
                guard let host, let event, let detail else { return }
                _ = Unmanaged<OfflineHost>.fromOpaque(host).takeUnretainedValue().onEvent(String(cString: event), String(cString: detail))
            }
            return offline.handle(req, service)
        }
        while !FileManager.default.fileExists(atPath: UserDictControlIPC.socketURL(userDataDir: user).path) { Thread.sleep(forTimeInterval: 0.01) }
        print("ready")
        fflush(stdout)
        while let line = readLine() {
            let words = line.split(separator: " ").map(String.init)
            switch words.first {
            case "type": print(type(words[1], words[2]) ? "ok" : "missing")
            case "first": print(candidates(words[1]).first ?? "")
            case "swap": print(swap() ? "ok" : "held")
            case "overlap": print(overlap() ? "ok" : "early")
            default: print("?")
            }
            fflush(stdout)
        }
        _ = release()
        UserDictControlServer.shared.stop()
        return 0
    }

    private func install() -> Bool {
        guard let core = CoreHandle(sharedDataDir: shared, userDataDir: user.path) else { return false }
        let deadline = Date(timeIntervalSinceNow: 20)
        while core.isDeploying, Date() < deadline { Thread.sleep(forTimeInterval: 0.01) }
        self.core = core
        service.attach(core)
        return true
    }

    /// 换核心：停掉同步服务，等旧核心的最后一个引用放下，再建新的
    private func swap() -> Bool { release() && install() }

    /// 有调用还没返回时换核心：要等它返回才销毁服务
    private func overlap() -> Bool {
        let entered = DispatchSemaphore(value: 0), left = DispatchSemaphore(value: 0)
        Thread.detachNewThread { [service] in
            let used: Void? = service.use { _ in
                entered.signal()
                Thread.sleep(forTimeInterval: 0.3)
                left.signal()
            }
            if used == nil { entered.signal() }
        }
        entered.wait()
        nonisolated(unsafe) var waited = false
        return release { waited = left.wait(timeout: .now()) == .success } && waited && install()
    }

    private func release(destroyed: @escaping @Sendable () -> Void = {}) -> Bool {
        let done = DispatchSemaphore(value: 0)
        do {
            let old = service.detach()
            offline.interrupt()
            service.destroy(old) {
                destroyed()
                done.signal()
            }
        }
        guard done.wait(timeout: .now() + 10) == .success else { return false }
        weak let held = core
        core = nil
        let deadline = Date(timeIntervalSinceNow: 5)
        while held != nil, Date() < deadline { Thread.sleep(forTimeInterval: 0.01) }
        return held == nil
    }

    private func session(_ pinyin: String) -> (SessionHandle, Snapshot)? {
        guard let s = core?.makeSession() else { return nil }
        guard var snap = s.activate(appID: "com.apple.TextEdit", secureInput: false) else { return nil }
        for c in pinyin.utf8 { if let next = s.processKey(keycode: Int32(c), modifiers: 0) { snap = next } }
        return (s, snap)
    }

    private func texts(_ s: Snapshot) -> [String] { (0..<s.candidateCount).map { s.candidate(at: $0).text } }

    private func candidates(_ pinyin: String) -> [String] { session(pinyin).map { texts($0.1) } ?? [] }

    private func type(_ pinyin: String, _ word: String) -> Bool {
        guard let (s, snap) = session(pinyin), let i = texts(snap).firstIndex(of: word) else { return false }
        return s.command(SUZU_CMD_SELECT, Int32(i))?.commitText == word
    }
}
