import Darwin
import Foundation

/// macOS 进程间控制通道（Unix Domain Socket，路径 ~/Library/Application Support/Suzu/control.sock，0600 权限）。
/// SuzuInput 持有运行中的 SuzuCore 与 LevelDB，在后台队列响应 SuzuSettings 的查询与恢复请求，
/// 避免设置进程直接打开运行中的 .userdb，也不阻塞主线程输入。
enum UserDictControlIPC {
    static func socketURL(userDataDir: URL) -> URL {
        userDataDir.appendingPathComponent("control.sock")
    }

    /// 对端已关闭时 write 返回 EPIPE，而不是向进程发送 SIGPIPE。
    static func disableSigpipe(_ fd: Int32) {
        var on: Int32 = 1
        setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, socklen_t(MemoryLayout<Int32>.size))
    }

    struct Request: Codable, Sendable {
        let action: String
        var query: String?
        var offset: Int32?
        var limit: Int32?
        var dict: String?
        var raw_code: String?
        var text: String?
        // 动态个人词汇（user_dict.phrases.*）
        var day_from: Int32?
        var day_to: Int32?
        var sort: Int32?
        var items: String?
        // 设备同步（sync.*）
        var peer: String?
        var accept: Bool?
        var prefs: String?
        // 离线同步（offline.*）。body 是交给核心的 JSON
        var run: UInt64?
        var body: String?
    }

    struct Response: Codable, Sendable {
        let status: Int32
        let json: String
    }

    enum ClientError: LocalizedError {
        case unavailable
        case ioError(String)

        var errorDescription: String? {
            switch self {
            case .unavailable:
                return "未连接到 Suzu 输入法进程，请先切换到 Suzu 输入法后再试。"
            case .ioError(let msg):
                return msg
            }
        }
    }

    /// 客户端发送单次 JSON 请求并同步等待响应（在后台线程调用）。
    static func send(request: Request, userDataDir: URL, timeoutSec: Int = 10) -> Result<Response, ClientError> {
        let path = socketURL(userDataDir: userDataDir).path
        guard path.utf8.count < MemoryLayout.size(ofValue: sockaddr_un().sun_path) else {
            return .failure(.ioError("控制通道路径过长"))
        }
        let fd = socket(AF_UNIX, SOCK_STREAM, 0)
        guard fd >= 0 else { return .failure(.ioError("无法创建本地连接")) }
        defer { close(fd) }
        UserDictControlIPC.disableSigpipe(fd)

        var tv = timeval(tv_sec: timeoutSec, tv_usec: 0)
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, socklen_t(MemoryLayout<timeval>.size))
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, socklen_t(MemoryLayout<timeval>.size))

        var addr = sockaddr_un()
        addr.sun_family = sa_family_t(AF_UNIX)
        withUnsafeMutableBytes(of: &addr.sun_path) { buf in
            let bytes = Array(path.utf8)
            for i in 0..<min(bytes.count, buf.count - 1) {
                buf[i] = bytes[i]
            }
        }

        let connected = withUnsafePointer(to: &addr) { ptr in
            ptr.withMemoryRebound(to: sockaddr.self, capacity: 1) { sa in
                connect(fd, sa, socklen_t(MemoryLayout<sockaddr_un>.size))
            }
        }
        guard connected == 0 else { return .failure(.unavailable) }

        guard var payload = try? JSONEncoder().encode(request) else {
            return .failure(.ioError("请求编码失败"))
        }
        payload.append(0x0A)  // '\n'

        let wrote = payload.withUnsafeBytes { raw -> Bool in
            guard let base = raw.baseAddress else { return false }
            var total = 0
            while total < raw.count {
                let n = Darwin.write(fd, base.advanced(by: total), raw.count - total)
                if n <= 0 { return false }
                total += n
            }
            return true
        }
        guard wrote else { return .failure(.ioError("发送请求失败")) }
        shutdown(fd, SHUT_WR)

        var reply = Data()
        var chunk = [UInt8](repeating: 0, count: 4096)
        while true {
            let n = Darwin.read(fd, &chunk, chunk.count)
            if n > 0 {
                reply.append(chunk, count: n)
                if reply.count > 8 * 1024 * 1024 { break }
            } else {
                break
            }
        }
        guard !reply.isEmpty, let decoded = try? JSONDecoder().decode(Response.self, from: reply) else {
            return .failure(.ioError("读取输入法响应失败"))
        }
        return .success(decoded)
    }
}

/// 服务端监听循环：由 SuzuInput 启动，在后台队列处理控制请求。
final class UserDictControlServer: @unchecked Sendable {
    static let shared = UserDictControlServer()

    private let queue = DispatchQueue(label: "izumiii.suzu.control.ipc", qos: .userInitiated)
    private let lock = NSLock()
    private var listenFD: Int32 = -1   // 用 lock 保护
    private var started = false
    private var handler: (@Sendable (UserDictControlIPC.Request) -> UserDictControlIPC.Response)?

    func start(userDataDir: URL,
               handler: @escaping @Sendable (UserDictControlIPC.Request) -> UserDictControlIPC.Response) {
        // 对端提前关闭时，已断开的套接字上 setsockopt(SO_NOSIGPIPE) 会失败，写回仍会触发 SIGPIPE。
        // 输入法进程不依赖 SIGPIPE，整体忽略，避免设置页关窗口或超时把输入法带崩
        signal(SIGPIPE, SIG_IGN)
        queue.async { [self] in
            guard !started else { return }
            self.handler = handler
            let sockPath = UserDictControlIPC.socketURL(userDataDir: userDataDir).path
            guard sockPath.utf8.count < MemoryLayout.size(ofValue: sockaddr_un().sun_path) else { return }
            unlink(sockPath)

            let fd = socket(AF_UNIX, SOCK_STREAM, 0)
            guard fd >= 0 else { return }

            var addr = sockaddr_un()
            addr.sun_family = sa_family_t(AF_UNIX)
            withUnsafeMutableBytes(of: &addr.sun_path) { buf in
                let bytes = Array(sockPath.utf8)
                for i in 0..<min(bytes.count, buf.count - 1) {
                    buf[i] = bytes[i]
                }
            }

            let bound = withUnsafePointer(to: &addr) { ptr in
                ptr.withMemoryRebound(to: sockaddr.self, capacity: 1) { sa in
                    bind(fd, sa, socklen_t(MemoryLayout<sockaddr_un>.size))
                }
            }
            guard bound == 0 else {
                close(fd)
                return
            }
            chmod(sockPath, 0o600)
            guard listen(fd, 8) == 0 else {
                close(fd)
                unlink(sockPath)
                return
            }

            self.lock.withLock { self.listenFD = fd }
            self.started = true
            self.acceptLoop()
        }
    }

    /// 关掉套接字让阻塞的 accept 返回，等监听循环退出。换前端时先停旧的，新版才能在同一路径上监听
    func stop() {
        let fd = lock.withLock { let fd = listenFD; listenFD = -1; return fd }
        if fd >= 0 {
            shutdown(fd, SHUT_RDWR)
            close(fd)
        }
        queue.sync {
            started = false
            handler = nil
        }
    }

    private func acceptLoop() {
        while case let fd = lock.withLock({ listenFD }), fd >= 0 {
            let clientFD = accept(fd, nil, nil)
            if clientFD < 0 {
                if errno == EINTR { continue }
                break
            }
            let handle = self.handler
            DispatchQueue.global(qos: .userInitiated).async {
                Self.serve(clientFD: clientFD, handler: handle)
            }
        }
    }

    private static func serve(clientFD: Int32,
                              handler: (@Sendable (UserDictControlIPC.Request) -> UserDictControlIPC.Response)?) {
        defer { close(clientFD) }
        // 设置页在回包前断开时写回返回 EPIPE；对端已断开时这里可能设置失败，进程级忽略见 start()
        UserDictControlIPC.disableSigpipe(clientFD)
        var tv = timeval(tv_sec: 10, tv_usec: 0)
        setsockopt(clientFD, SOL_SOCKET, SO_RCVTIMEO, &tv, socklen_t(MemoryLayout<timeval>.size))
        setsockopt(clientFD, SOL_SOCKET, SO_SNDTIMEO, &tv, socklen_t(MemoryLayout<timeval>.size))

        var data = Data()
        var buf = [UInt8](repeating: 0, count: 4096)
        while true {
            let n = Darwin.read(clientFD, &buf, buf.count)
            if n > 0 {
                data.append(buf, count: n)
                if buf[..<n].contains(0x0A) || data.count > 1024 * 1024 { break }   // 批量删除时一次会带上很多条
            } else {
                break
            }
        }
        let response: UserDictControlIPC.Response
        if let req = try? JSONDecoder().decode(UserDictControlIPC.Request.self, from: data), let handler {
            response = handler(req)
        } else {
            response = UserDictControlIPC.Response(status: 1, json: "{\"error\":\"请求格式无效\"}")
        }
        guard var out = try? JSONEncoder().encode(response) else { return }
        out.append(0x0A)
        out.withUnsafeBytes { raw in
            guard let base = raw.baseAddress else { return }
            var total = 0
            while total < raw.count {
                let n = Darwin.write(clientFD, base.advanced(by: total), raw.count - total)
                if n <= 0 { break }
                total += n
            }
        }
    }
}
