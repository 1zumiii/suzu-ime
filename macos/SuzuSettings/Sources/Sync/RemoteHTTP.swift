import Foundation

/// 搬运用的 HTTP（ime-303）。适配器只给出方法和路径，网址、账号和跳转都由这里处理，规则见 remote/store.h。
/// 不写缓存和 Cookie，不自动重试，也不记日志。send 会阻塞，在后台线程调用，一次只发一个请求。
final class RemoteHTTP: @unchecked Sendable {
    struct Request {
        var method: String
        var path: [String] = []
        var directory = false
        var headers: [(String, String)] = []
        var body = Data()
    }

    struct Response {
        var status = 0
        var error = ""                       // remote::Error 的代号，收到响应时为空
        var headers: [(String, String)] = []
        var body = Data()

        func header(_ name: String) -> String? { headers.first { $0.0.caseInsensitiveCompare(name) == .orderedSame }?.1 }
    }

    struct Options: Sendable {
        var idleTimeout: TimeInterval = 30   // 多久没有收发就算断开
        var totalTimeout: TimeInterval = 600
        var fileLimit = 64 << 20
        var listLimit = 8 << 20
        var proxy: [String: any Sendable]?            // 为 nil 时用系统的代理设置。只用于测试
        var resolve: @Sendable (String) -> [String] = RemoteAddress.resolve
    }

    private static let maxRedirects = 5

    private let root: URL
    private let login: String?
    private let allowsHTTP: Bool
    private let options: Options
    private let relay = Relay()
    private let session: URLSession
    private let direct: URLSession           // 不走代理。明文的内网请求不能经过别的机器
    private let lock = NSLock()
    private var stopped = false
    private var running: URLSessionTask?

    /// root：同步目录。account 为 nil 时不登录。allowsHTTP：用户允许了用 http 连内网
    init(root: URL, account: String?, password: String = "", allowsHTTP: Bool, options: Options = Options()) {
        self.root = root
        self.allowsHTTP = allowsHTTP
        self.options = options
        login = account.map { "Basic " + Data("\($0):\(password)".utf8).base64EncodedString() }
        let c = URLSessionConfiguration.ephemeral
        c.urlCache = nil
        c.httpCookieStorage = nil
        c.httpCookieAcceptPolicy = .never
        c.httpShouldSetCookies = false
        c.urlCredentialStorage = nil
        c.requestCachePolicy = .reloadIgnoringLocalCacheData
        c.timeoutIntervalForRequest = options.idleTimeout
        c.timeoutIntervalForResource = options.totalTimeout
        c.waitsForConnectivity = false
        c.httpAdditionalHeaders = ["User-Agent": "Suzu"]
        if let proxy = options.proxy { c.connectionProxyDictionary = proxy }
        session = URLSession(configuration: c, delegate: relay, delegateQueue: nil)
        c.connectionProxyDictionary = [:]
        direct = URLSession(configuration: c, delegate: relay, delegateQueue: nil)
    }

    deinit {
        session.invalidateAndCancel()
        direct.invalidateAndCancel()
    }

    var isCancelled: Bool { lock.withLock { stopped } }

    /// 正在发的请求立刻结束，之后的也不再发
    func cancel() {
        let task = lock.withLock { stopped = true; return running }
        task?.cancel()
    }

    func send(_ r: Request) -> Response {
        guard var url = RemoteAddress.url(root: root, path: r.path, directory: r.directory) else { return Response(error: "bad_address") }
        var own = true                       // 还在自己的目录里。离开过就不再带账号，跳回来也不带
        for _ in 0...Self.maxRedirects {
            let out = fetch(url, r, login: own)
            guard [301, 302, 303, 307, 308].contains(out.status), let to = out.header("Location") else { return out }
            guard let next = Self.redirect(to: to, from: url, method: r.method, status: out.status, own: own, root: root, resolve: options.resolve)
            else { return Response(error: "untrusted") }
            (url, own) = next
        }
        return Response(error: "untrusted")
    }

    /// 能不能跟着跳转，跳过去还带不带账号。不允许时返回 nil。
    /// 离开自己的目录只限 GET；不能从 https 降到 http；用户填的是公网地址时，不能被带到本机或内网去
    static func redirect(to location: String, from url: URL, method: String, status: Int, own: Bool, root: URL,
                         resolve: (String) -> [String]) -> (url: URL, own: Bool)? {
        guard let next = URL(string: location, relativeTo: url)?.absoluteURL, let scheme = next.scheme?.lowercased(),
              scheme == "https" || scheme == "http", next.host() != nil, next.user() == nil,
              !(url.scheme == "https" && scheme == "http") else { return nil }
        if own, RemoteAddress.isInside(next, root: root) {
            return method == "GET" || status == 307 || status == 308 ? (next, true) : nil
        }
        func local(_ u: URL) -> Bool {
            let host = u.host(percentEncoded: false) ?? ""
            if RemoteAddress.mayUseHTTP(host: host) { return true }
            if RemoteAddress.reach(ip: host) != nil { return false }
            return resolve(host).contains { RemoteAddress.reach(ip: $0).map { $0 != .other } ?? false }
        }
        guard method == "GET", RemoteAddress.sameOrigin(next, root) || !local(next) || local(root) else { return nil }
        return (next, false)
    }

    private func fetch(_ url: URL, _ r: Request, login own: Bool) -> Response {
        var q = URLRequest(url: url)
        let plain = url.scheme == "http"
        if plain {
            let host = url.host(percentEncoded: false) ?? ""
            guard allowsHTTP, RemoteAddress.mayUseHTTP(host: host) else { return Response(error: "untrusted") }
            if RemoteAddress.reach(ip: host) == nil {
                // 名称先查成地址，核对过再连这个地址，免得密码明文发到外面
                let found = options.resolve(host)
                guard !found.isEmpty else { return Response(error: "network") }
                guard RemoteAddress.allLocal(found), let pinned = Self.pin(url, to: found) else { return Response(error: "untrusted") }
                q.url = pinned
                q.setValue(url.port.map { "\(host):\($0)" } ?? host, forHTTPHeaderField: "Host")
            }
        }
        q.httpMethod = r.method
        q.httpShouldHandleCookies = false
        for (k, v) in r.headers where !["authorization", "cookie", "host"].contains(k.lowercased()) { q.setValue(v, forHTTPHeaderField: k) }
        if own, let login { q.setValue(login, forHTTPHeaderField: "Authorization") }
        if !r.body.isEmpty || r.method == "PUT" { q.httpBody = r.body }

        let job = Exchange(limit: r.method == "GET" ? options.fileLimit : options.listLimit, localOnly: plain)
        let task = (plain ? direct : session).dataTask(with: q)
        relay.add(task, job)                 // 先登记，马上被取消时也收得到结束通知
        let go = lock.withLock {
            if !stopped { running = task }
            return !stopped
        }
        if go { task.resume() } else { task.cancel() }
        job.done.wait()
        lock.withLock { running = nil }
        return isCancelled ? Response(error: "cancelled") : job.response
    }

    /// 优先 IPv4：本机链路的 IPv6 地址带着网卡名，写不进网址
    private static func pin(_ url: URL, to found: [String]) -> URL? {
        guard let ip = found.first(where: { !$0.contains(":") }) ?? found.first(where: { !$0.contains("%") }),
              var c = URLComponents(url: url, resolvingAgainstBaseURL: false) else { return nil }
        c.host = ip.contains(":") ? "[\(ip)]" : ip
        return c.url
    }

    // MARK: - 收发

    /// 一次请求。只在会话的代理队列上读写，done 之后才由发请求的线程读
    private final class Exchange: @unchecked Sendable {
        let limit: Int
        let localOnly: Bool
        let done = DispatchSemaphore(value: 0)
        var response = Response()
        var tooLarge = false
        var strayed = false                  // 连到了内网以外
        var refused = false                  // 服务器不认登录信息，response 是它的答复

        init(limit: Int, localOnly: Bool) {
            self.limit = limit
            self.localOnly = localOnly
        }

        func take(_ http: HTTPURLResponse?) {
            response.status = http?.statusCode ?? 401
            response.headers = http?.allHeaderFields.compactMap { k, v in (k as? String).map { ($0, "\(v)") } } ?? []
        }
    }

    private final class Relay: NSObject, URLSessionDataDelegate, @unchecked Sendable {
        private let lock = NSLock()
        private var jobs: [ObjectIdentifier: Exchange] = [:]

        func add(_ task: URLSessionTask, _ job: Exchange) { lock.withLock { jobs[ObjectIdentifier(task)] = job } }

        private func job(_ task: URLSessionTask) -> Exchange? { lock.withLock { jobs[ObjectIdentifier(task)] } }

        // 跳转自己逐跳检查
        func urlSession(_ session: URLSession, task: URLSessionTask, willPerformHTTPRedirection response: HTTPURLResponse,
                        newRequest request: URLRequest, completionHandler: @escaping @Sendable (URLRequest?) -> Void) {
            completionHandler(nil)
        }

        // 证书按系统是否信任处理。登录信息已经带上，服务器再要就是不对：记下它的答复就结束，
        // 用其他处置方式系统会把请求再发一次，有的服务器会因此锁定更久
        func urlSession(_ session: URLSession, task: URLSessionTask, didReceive challenge: URLAuthenticationChallenge,
                        completionHandler: @escaping @Sendable (URLSession.AuthChallengeDisposition, URLCredential?) -> Void) {
            let way = challenge.protectionSpace.authenticationMethod
            if way == NSURLAuthenticationMethodServerTrust || way == NSURLAuthenticationMethodClientCertificate || challenge.protectionSpace.isProxy() {
                return completionHandler(.performDefaultHandling, nil)
            }
            if let job = job(task) {
                job.refused = true
                job.take(challenge.failureResponse as? HTTPURLResponse)
            }
            completionHandler(.cancelAuthenticationChallenge, nil)
        }

        func urlSession(_ session: URLSession, dataTask: URLSessionDataTask, didReceive response: URLResponse,
                        completionHandler: @escaping @Sendable (URLSession.ResponseDisposition) -> Void) {
            guard let job = job(dataTask), let http = response as? HTTPURLResponse else { return completionHandler(.cancel) }
            job.take(http)
            job.tooLarge = http.expectedContentLength > Int64(job.limit)
            completionHandler(job.tooLarge ? .cancel : .allow)
        }

        func urlSession(_ session: URLSession, dataTask: URLSessionDataTask, didReceive data: Data) {
            guard let job = job(dataTask), !job.tooLarge else { return }
            if job.response.body.count + data.count > job.limit {
                job.tooLarge = true
                dataTask.cancel()
            } else {
                job.response.body.append(data)
            }
        }

        func urlSession(_ session: URLSession, task: URLSessionTask, didFinishCollecting metrics: URLSessionTaskMetrics) {
            guard let job = job(task), job.localOnly else { return }
            job.strayed = metrics.transactionMetrics.contains { t in t.remoteAddress.map { !RemoteAddress.allLocal([$0]) } ?? false }
        }

        func urlSession(_ session: URLSession, task: URLSessionTask, didCompleteWithError error: (any Error)?) {
            guard let job = lock.withLock({ jobs.removeValue(forKey: ObjectIdentifier(task)) }) else { return }
            if job.strayed {
                job.response = Response(error: "untrusted")
            } else if job.tooLarge {
                job.response = Response(error: "other")
            } else if let error, !job.refused {
                job.response = Response(error: Self.name(error))
            }
            job.done.signal()
        }

        private static func name(_ error: any Error) -> String {
            switch (error as? URLError)?.code {
            case .serverCertificateUntrusted, .serverCertificateHasBadDate, .serverCertificateHasUnknownRoot, .serverCertificateNotYetValid,
                 .clientCertificateRejected, .clientCertificateRequired, .appTransportSecurityRequiresSecureConnection: "untrusted"
            case .cancelled: "cancelled"
            default: "network"
            }
        }
    }
}

// MARK: - 找地址

/// 用户只写了主机时，不带账号试几个常见的位置
enum RemoteFinder {
    enum Found: Equatable {
        case address(URL)
        case failed(String)                  // remote::Error 的代号
    }

    /// 只写了主机，或没写协议而主机在内网时才需要找。其余的照用户写的来
    static func needed(_ text: String) -> Bool {
        guard let url = RemoteAddress.normalize(text) else { return false }
        return RemoteAddress.isBare(url) || (!text.contains("://") && RemoteAddress.mayUseHTTP(host: url.host() ?? ""))
    }

    /// 要试好几个，所以每个只等一小会儿
    static func find(_ text: String, options: RemoteHTTP.Options = .init(idleTimeout: 8)) -> Found {
        guard let url = RemoteAddress.normalize(text) else { return .failed("bad_address") }
        var tries = [url]
        if !text.contains("://"), RemoteAddress.mayUseHTTP(host: url.host() ?? ""), let plain = RemoteAddress.normalize("http://" + text.trimmingCharacters(in: .whitespacesAndNewlines)) {
            tries.append(plain)              // 只有 http 能连上时，界面再问用户允不允许
        }
        var why = "network"
        for base in tries {
            let http = RemoteHTTP(root: base, account: nil, allowsHTTP: true, options: options)
            for path in RemoteAddress.isBare(base) ? [[], ["dav"], ["webdav"], ["remote.php", "webdav"]] : [[]] {
                let r = http.send(.init(method: "PROPFIND", path: path, directory: true, headers: [("Depth", "0")]))
                if r.status == 0 {
                    why = r.error
                    break
                }
                if r.status == 207 || r.status == 401, let found = RemoteAddress.url(root: base, path: path, directory: true) { return .address(found) }
                why = "bad_address"
            }
            if why == "untrusted" { break }
        }
        return .failed(why)
    }
}
