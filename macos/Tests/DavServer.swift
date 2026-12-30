import Foundation

/// 测试用的 HTTP 服务，只监听 127.0.0.1 的随机端口。每个连接只答一次
final class TestServer: @unchecked Sendable {
    struct Request {
        var method = "", target = ""
        var headers: [String: String] = [:]   // 名称都转成小写
        var body = Data()
    }

    struct Reply {
        var status = 200
        var headers: [String: String] = [:]
        var body = Data()
        var length: Int?                      // 声明的长度与实际不同，用来扮演中途断开
        var noLength = false                  // 不说长度，靠断开表示结束
        var stall = false                     // 不答话也不断开
        var hangUp = false                    // 直接断开

        static func status(_ s: Int, _ headers: [String: String] = [:]) -> Reply { Reply(status: s, headers: headers) }
    }

    private let fd: Int32
    let port: Int
    private let lock = NSLock()
    private var seen: [Request] = []
    private var answer: @Sendable (Request) -> Reply
    private var held: [Int32] = []

    init(_ answer: @escaping @Sendable (Request) -> Reply) {
        signal(SIGPIPE, SIG_IGN)
        self.answer = answer
        let fd = socket(AF_INET, SOCK_STREAM, 0)
        self.fd = fd
        var addr = sockaddr_in()
        addr.sin_family = sa_family_t(AF_INET)
        addr.sin_addr.s_addr = inet_addr("127.0.0.1")
        var size = socklen_t(MemoryLayout<sockaddr_in>.size)
        withUnsafeMutablePointer(to: &addr) {
            $0.withMemoryRebound(to: sockaddr.self, capacity: 1) {
                precondition(bind(fd, $0, size) == 0 && listen(fd, 16) == 0 && getsockname(fd, $0, &size) == 0)
            }
        }
        port = Int(UInt16(bigEndian: addr.sin_port))
        Thread.detachNewThread { [weak self] in
            while true {
                let c = accept(fd, nil, nil)
                guard c >= 0, let server = self else { return }
                Thread.detachNewThread { server.serve(c) }
            }
        }
    }

    deinit {
        close(fd)
        held.forEach { close($0) }
    }

    var requests: [Request] { lock.withLock { seen } }
    func forget() { lock.withLock { seen = [] } }
    func respond(_ answer: @escaping @Sendable (Request) -> Reply) { lock.withLock { self.answer = answer } }
    func url(_ path: String) -> URL { URL(string: "http://127.0.0.1:\(port)\(path)")! }

    private func serve(_ c: Int32) {
        var data = Data(), chunk = [UInt8](repeating: 0, count: 65536)
        let end = Data("\r\n\r\n".utf8)
        var r = Request(), need: Int?
        while true {
            if need == nil, let cut = data.range(of: end) {
                let lines = String(decoding: data[..<cut.lowerBound], as: UTF8.self).components(separatedBy: "\r\n")
                let first = lines[0].split(separator: " ")
                guard first.count == 3 else { close(c); return }
                r.method = String(first[0])
                r.target = String(first[1])
                for l in lines.dropFirst() {
                    guard let colon = l.firstIndex(of: ":") else { continue }
                    r.headers[l[..<colon].lowercased()] = l[l.index(after: colon)...].trimmingCharacters(in: .whitespaces)
                }
                need = Int(r.headers["content-length"] ?? "0") ?? 0
                data = Data(data[cut.upperBound...])
            }
            if let need, data.count >= need { break }
            let n = read(c, &chunk, chunk.count)
            guard n > 0 else { close(c); return }
            data.append(chunk, count: n)
        }
        r.body = data
        let reply = lock.withLock { seen.append(r); return answer }(r)
        if reply.stall { lock.withLock { held.append(c) }; return }
        defer { close(c) }
        guard !reply.hangUp else { return }
        var head = "HTTP/1.1 \(reply.status) Test\r\nConnection: close\r\n"
        if !reply.noLength { head += "Content-Length: \(reply.length ?? reply.body.count)\r\n" }
        for (k, v) in reply.headers { head += "\(k): \(v)\r\n" }
        let out = Data((head + "\r\n").utf8) + reply.body
        out.withUnsafeBytes { raw in
            var at = 0
            while at < raw.count {
                let n = write(c, raw.baseAddress! + at, raw.count - at)
                if n <= 0 { return }
                at += n
            }
        }
    }
}

/// 内存里的 WebDAV 目录，要登录。上级目录不存在时 PUT 返回 409
final class DavFolder: @unchecked Sendable {
    private let lock = NSLock()
    private var dirs: Set<String> = ["/dav/"]
    private var stored: [String: (data: Data, version: Int)] = [:]
    private var version = 0
    private let login: String

    init(account: String, password: String) { login = "Basic " + Data("\(account):\(password)".utf8).base64EncodedString() }

    /// 文件名，不含目录
    var names: [String] { lock.withLock { stored.keys.map { ($0 as NSString).lastPathComponent }.sorted() } }
    var contents: [Data] { lock.withLock { stored.values.map(\.data) } }

    func answer(_ r: TestServer.Request) -> TestServer.Reply {
        guard r.headers["authorization"] == login else { return .status(401, ["WWW-Authenticate": "Basic realm=\"test\""]) }
        guard let path = r.target.removingPercentEncoding else { return .status(400) }
        return lock.withLock { act(r, path) }
    }

    private func act(_ r: TestServer.Request, _ path: String) -> TestServer.Reply {
        let parent = String(path[...path.dropLast().lastIndex(of: "/")!])
        switch r.method {
        case "MKCOL":
            guard !dirs.contains(path) else { return .status(405) }
            guard dirs.contains(parent) else { return .status(409) }
            dirs.insert(path)
            return .status(201)
        case "PROPFIND":
            guard dirs.contains(path) else { return .status(404) }
            func item(_ href: String, _ props: String) -> String {
                "<D:response><D:href>\(href.addingPercentEncoding(withAllowedCharacters: .urlPathAllowed)!)</D:href><D:propstat><D:prop>\(props)</D:prop><D:status>HTTP/1.1 200 OK</D:status></D:propstat></D:response>"
            }
            var x = "<?xml version=\"1.0\"?><D:multistatus xmlns:D=\"DAV:\">" + item(path, "<D:resourcetype><D:collection/></D:resourcetype>")
            for (name, f) in stored where name.hasPrefix(path) { x += item(name, "<D:resourcetype/><D:getetag>\"\(f.version)\"</D:getetag>") }
            return .init(status: 207, headers: ["Content-Type": "application/xml"], body: Data((x + "</D:multistatus>").utf8))
        case "PUT":
            guard dirs.contains(parent) else { return .status(409) }
            version += 1
            stored[path] = (r.body, version)
            return .status(201)
        case "GET":
            return stored[path].map { .init(status: 200, body: $0.data) } ?? .status(404)
        case "DELETE":
            return .status(stored.removeValue(forKey: path) == nil ? 404 : 204)
        default:
            return .status(405)
        }
    }
}
