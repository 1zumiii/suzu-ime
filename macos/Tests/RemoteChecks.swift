import Foundation

/// 平台一侧的 HTTP 与地址规则。只连 127.0.0.1
extension OfflineChecks {
    static func addresses() throws {
        typealias A = RemoteAddress
        func normal(_ s: String) -> String? { A.normalize(s)?.absoluteString }
        for (typed, want) in [("dav.example.com", "https://dav.example.com/"), (" HTTPS://Dav.Example.com/dav ", "https://dav.example.com/dav/"),
                              ("nas:5006/a b", "https://nas:5006/a%20b/"), ("https://dav.example.com:443/", "https://dav.example.com/"),
                              ("http://192.168.1.2:5244/dav", "http://192.168.1.2:5244/dav/"), ("[fd00::1]:80", "https://[fd00::1]:80/")] {
            try check(normal(typed) == want, "地址补全：\(typed) → \(normal(typed) ?? "nil")")
        }
        for bad in ["", "https://", "ftp://example.com/", "https://alice:secret@example.com/", "https://example.com/?a=1", "https://example.com/a/../b",
                    "https://example.com/a%2fb/", "https://exa mple.com/", "192,168,1,2", "a,b.com", "192.168.1", "192.168.1.300", "1234", "nas..local", "-a.com"] {
            try check(normal(bad) == nil, "不接受的地址：\(bad)")
        }
        for (typed, want) in [("192，168,1。2", "1921681.2"), ("192。168。1。28：18080／dav", "192.168.1.28:18080/dav"), (" https://nas.local /a,b c", "https://nas.local/a,b c"),
                              ("https:/", "https:/"), ("[fd00::1]", "[fd00::1]")] {
            try check(A.clean(typed) == want, "去掉多余的字符：\(typed) → \(A.clean(typed))")
        }
        for (typed, server, port) in [("http://192.168.1.28:18080/dav/", "http://192.168.1.28/dav/", "18080"), ("192.168.1.28:18080", "192.168.1.28", "18080"),
                                      ("https://dav.example.com/dav/", "https://dav.example.com/dav/", ""), ("[fd00::1]:81/x", "[fd00::1]/x", "81")] {
            try check(A.split(typed) == (server, port) && A.join(server, port: port) == typed, "拆分和合并端口：\(typed)")
        }
        try check(A.join("nas.local:81", port: "82") == "nas.local:81" && A.check("", port: "80") == .empty && A.check("192,168,1,28", port: "80") == .server, "两栏的检查")
        try check(["0", "65536", "8a"].allSatisfy { A.check("nas.local", port: $0) == .port } && ["", "1", "65535"].allSatisfy { A.check("nas.local", port: $0) == nil }, "端口范围")
        let base = A.normalize("https://dav.example.com/我的/")!, root = A.root(base)
        try check(root.absoluteString == "https://dav.example.com/%E6%88%91%E7%9A%84/Suzu/" && A.root(root) == root, "同步目录只加一层")
        try check(A.url(root: root, path: ["a b#?%.bin"], directory: false)?.absoluteString == root.absoluteString + "a%20b%23%3F%25.bin", "逐段编码")
        try check(A.url(root: root, path: [], directory: true) == root, "目录请求带末尾的斜杠")
        for path in [[".."], ["."], [""], ["a/b"], ["ok", ".."]] { try check(A.url(root: root, path: path, directory: false) == nil, "越出根目录的路径：\(path)") }

        for (u, inside) in [("https://dav.example.com/%e6%88%91%E7%9A%84/Suzu/x", true), ("https://dav.example.com:443/我的/Suzu", true),
                            ("https://dav.example.com/%E6%88%91%E7%9A%84/Suzu2/x", false), ("https://dav.example.com/%E6%88%91%E7%9A%84/Suzu/%2e%2e/x", false),
                            ("https://dav.example.com/%E6%88%91%E7%9A%84/Suzu/..%2fx", false), ("http://dav.example.com/%E6%88%91%E7%9A%84/Suzu/x", false),
                            ("https://dav.example.com:8443/%E6%88%91%E7%9A%84/Suzu/x", false), ("https://example.com/%E6%88%91%E7%9A%84/Suzu/x", false)] {
            try check(A.isInside(URL(string: u)!, root: root) == inside, "是否在根目录内：\(u)")
        }

        for (host, ok) in [("127.0.0.1", true), ("10.0.0.8", true), ("172.16.0.1", true), ("172.31.255.1", true), ("192.168.1.2", true), ("169.254.3.4", true),
                           ("[::1]", true), ("[fd12::1]", true), ("[fe80::1]", true), ("[::ffff:192.168.1.2]", true), ("localhost", true), ("NAS.local", true),
                           ("172.32.0.1", false), ("172.15.0.1", false), ("192.169.1.1", false), ("8.8.8.8", false), ("100.64.0.1", false), ("[2001:db8::1]", false),
                           ("[::ffff:8.8.8.8]", false), ("nas", false), ("local", false), ("nas.local.example.com", false), ("192.168.1.2.example.com", false),
                           ("notlocal", false), ("3232235778", false)] {
            try check(A.mayUseHTTP(host: host) == ok, "能不能用 http：\(host)")
        }
        try check(A.allLocal(["192.168.1.2", "fe80::1%en0"]) && !A.allLocal(["192.168.1.2", "8.8.8.8"]) && !A.allLocal([]), "查到的地址要全部在内网")

        for (typed, needed) in [("dav.example.com", true), ("https://dav.example.com:5244", true), ("192.168.1.2:5244/dav", true), ("https://dav.example.com/dav/", false),
                                ("dav.example.com/dav", false), ("http://192.168.1.2/dav", false)] {
            try check(RemoteFinder.needed(typed) == needed, "要不要找地址：\(typed)")
        }
    }

    /// 每种跳转能不能跟、还带不带账号
    static func redirects() throws {
        let names = ["public.example": ["93.184.216.34"], "inner.example": ["10.0.0.9"], "mixed.example": ["93.184.216.34", "10.0.0.9"]]
        func go(_ to: String, from: String = "https://dav.example.com/dav/Suzu/a", method: String = "GET", status: Int = 302, own: Bool = true, root: String = "https://dav.example.com/dav/Suzu/") -> String {
            let r = RemoteHTTP.redirect(to: to, from: URL(string: from)!, method: method, status: status, own: own, root: URL(string: root)!) { names[$0] ?? [] }
            return r.map { $0.own ? "带账号" : "不带" } ?? "拒绝"
        }
        let lan = "http://192.168.1.2/dav/Suzu/"
        for (what, got, want) in [
            ("自己目录里", go("/dav/Suzu/b"), "带账号"), ("同一来源的目录外", go("/files/b"), "不带"), ("别的主机", go("https://public.example/x"), "不带"),
            ("别的端口", go("https://dav.example.com:8443/dav/Suzu/b"), "不带"), ("跳回来", go("https://dav.example.com/dav/Suzu/b", from: "https://public.example/x", own: false), "不带"),
            ("降到 http", go("http://dav.example.com/dav/Suzu/a"), "拒绝"), ("公网到内网 IP", go("https://192.168.1.1/x"), "拒绝"), ("公网到本机", go("https://127.0.0.1/x"), "拒绝"),
            ("公网到 .local", go("https://nas.local/x"), "拒绝"), ("公网到解析为内网的域名", go("https://inner.example/x"), "拒绝"), ("只有一个地址在内网", go("https://mixed.example/x"), "拒绝"),
            ("内网到内网", go("http://192.168.1.3/x", from: lan + "a", root: lan), "不带"), ("内网到公网", go("https://public.example/x", from: lan + "a", root: lan), "不带"),
            ("PUT 301", go("/dav/Suzu/b", method: "PUT", status: 301), "拒绝"), ("PUT 307", go("/dav/Suzu/b", method: "PUT", status: 307), "带账号"),
            ("PUT 308 到目录外", go("/files/b", method: "PUT", status: 308), "拒绝"), ("PROPFIND 307 到别的主机", go("https://public.example/x", method: "PROPFIND", status: 307), "拒绝"),
            ("夹着账号", go("https://a:b@public.example/x"), "拒绝"), ("别的协议", go("file:///etc/hosts"), "拒绝"), ("目录外的 ..", go("https://dav.example.com/dav/Suzu/%2e%2e/b"), "不带"),
        ] { try check(got == want, "跳转，\(what)：\(got)") }
    }

    static func http() throws {
        let server = TestServer { _ in .status(200) }
        let root = server.url("/dav/Suzu/"), login = "Basic " + Data("alice:p@ss 密码".utf8).base64EncodedString()
        var options = RemoteHTTP.Options()
        options.idleTimeout = 1
        options.fileLimit = 100_000
        options.listLimit = 1000
        options.resolve = { $0 == "nas.local" ? ["127.0.0.1"] : $0 == "odd.local" ? ["127.0.0.1", "8.8.8.8"] : [] }
        func make(_ root: URL, allowsHTTP: Bool = true, options o: RemoteHTTP.Options? = nil) -> RemoteHTTP {
            RemoteHTTP(root: root, account: "alice", password: "p@ss 密码", allowsHTTP: allowsHTTP, options: o ?? options)
        }
        let http = make(root)
        func reset(_ answer: @escaping @Sendable (TestServer.Request) -> TestServer.Reply) {
            server.forget()
            server.respond(answer)
        }

        // 请求照原样发出，账号只由这里加
        let bytes = Data((0...255).map { UInt8($0) }) + Data("\r\n\0".utf8)
        reset { .init(status: 200, headers: ["Set-Cookie": "sid=1; Path=/", "ETag": "\"v1\""], body: $0.body) }
        var r = http.send(.init(method: "PUT", path: ["a b.bin"], headers: [("Depth", "1"), ("Authorization", "Bearer x"), ("Cookie", "c=1")], body: bytes))
        _ = http.send(.init(method: "MKCOL", directory: true))
        let seen = server.requests
        try check(r.status == 200 && r.body == bytes && r.header("etag") == "\"v1\"", "二进制内容原样收发")
        try check(seen.count == 2 && seen[0].method == "PUT" && seen[0].target == "/dav/Suzu/a%20b.bin" && seen[0].body == bytes && seen[0].headers["depth"] == "1", "请求行、请求头和正文")
        try check(seen.allSatisfy { $0.headers["authorization"] == login && $0.headers["cookie"] == nil }, "登录信息由平台加，不存也不发 Cookie")
        try check(seen[1].method == "MKCOL" && seen[1].target == "/dav/Suzu/", "目录请求的网址")
        try check(URLCredentialStorage.shared.allCredentials.keys.allSatisfy { $0.host != "127.0.0.1" }, "登录信息不进系统的凭据存储")

        // 401 只问一次
        for header in [["WWW-Authenticate": "Basic realm=\"x\""], ["WWW-Authenticate": "Digest realm=\"x\", nonce=\"y\""], [:]] {
            reset { _ in .status(401, header) }
            r = http.send(.init(method: "PROPFIND", directory: true))
            try check(r.status == 401 && server.requests.count == 1, "401 不重试：\(header)，\(server.requests.count) 次")
        }
        reset { _ in .status(429, ["Retry-After": "120"]) }
        r = http.send(.init(method: "GET", path: ["a"]))
        try check(r.status == 429 && r.header("retry-after") == "120" && server.requests.count == 1, "429 带回等待时间，不重试")

        // 跳转：真的发出去时账号跟到哪里为止
        let other = TestServer { _ in .init(status: 200, body: Data("elsewhere".utf8)) }
        reset { $0.target == "/dav/Suzu/a" ? .status(302, ["Location": "/dav/Suzu/b"]) : .init(status: 200, body: Data("b".utf8)) }
        r = http.send(.init(method: "GET", path: ["a"]))
        try check(r.body == Data("b".utf8) && server.requests.map { $0.headers["authorization"] } == [login, login], "目录内跳转带账号")
        let away = other.url("/blob?sig=1").absoluteString, back = root.absoluteString + "b"
        reset { $0.target == "/dav/Suzu/a" ? .status(302, ["Location": away, "Set-Cookie": "sid=2"]) : .init(status: 200, body: Data("back".utf8)) }
        r = http.send(.init(method: "GET", path: ["a"]))
        try check(r.body == Data("elsewhere".utf8) && other.requests.count == 1, "GET 可以跳到别的主机")
        try check(other.requests[0].headers["authorization"] == nil && other.requests[0].headers["cookie"] == nil, "跳到别的主机不带账号和 Cookie")
        other.respond { _ in .status(302, ["Location": back]) }
        r = http.send(.init(method: "GET", path: ["a"]))
        try check(r.body == Data("back".utf8) && server.requests.last?.target == "/dav/Suzu/b" && server.requests.last?.headers["authorization"] == nil, "跳回来也不再带账号")
        other.forget()
        reset { _ in .status(307, ["Location": away]) }
        r = http.send(.init(method: "PUT", path: ["a"], body: Data("x".utf8)))
        try check(r.status == 0 && r.error == "untrusted" && other.requests.isEmpty, "PUT 不能跳到别的主机")
        reset { $0.target == "/dav/Suzu/a" ? .status(307, ["Location": "/dav/Suzu/c"]) : .status(201) }
        r = http.send(.init(method: "PUT", path: ["a"], body: Data("x".utf8)))
        try check(r.status == 201 && server.requests.last?.method == "PUT" && server.requests.last?.body == Data("x".utf8), "PUT 在目录内跟随 307，正文照带")
        reset { _ in .status(302, ["Location": "/dav/Suzu/a"]) }
        r = http.send(.init(method: "GET", path: ["a"]))
        try check(r.error == "untrusted" && server.requests.count == 6, "最多跳五次，共发了 \(server.requests.count) 个")

        // 内网 http：没允许就一个字节也不发；名称要先查成内网地址
        reset { _ in .status(200) }
        try check(make(root, allowsHTTP: false).send(.init(method: "GET", path: ["a"])).error == "untrusted" && server.requests.isEmpty, "没允许 http 时不发请求")
        try check(make(URL(string: "http://odd.local:\(server.port)/")!).send(.init(method: "GET")).error == "untrusted" && server.requests.isEmpty, "名称解析到公网时不发请求")
        try check(make(URL(string: "http://dav.example.com:\(server.port)/")!).send(.init(method: "GET")).error == "untrusted" && server.requests.isEmpty, "普通域名不能用 http")
        try check(make(URL(string: "http://nas.local:\(server.port)/")!).send(.init(method: "GET")).status == 200 && server.requests.first?.headers["host"] == "nas.local:\(server.port)",
                  "连核对过的地址，Host 仍是原来的名称")

        // 大小、断开、超时、取消
        for noLength in [false, true] {
            reset { _ in .init(status: 200, body: Data(count: 100_001), noLength: noLength) }
            r = http.send(.init(method: "GET", path: ["a"]))
            try check(r.status == 0 && r.error == "other" && r.body.isEmpty, "超过大小上限，长度\(noLength ? "未知" : "已知")")
        }
        reset { _ in .init(status: 200, body: Data(count: 100_000)) }
        try check(http.send(.init(method: "GET", path: ["a"])).body.count == 100_000, "正好到上限")
        reset { _ in .init(status: 207, body: Data(count: 1001)) }
        try check(http.send(.init(method: "PROPFIND", directory: true)).error == "other", "列表的上限更小")
        reset { _ in .init(status: 200, body: Data(count: 10), length: 1000) }
        r = http.send(.init(method: "GET", path: ["a"]))
        try check(r.status == 0 && r.error == "network" && r.body.isEmpty, "传到一半断开不能当成功")
        reset { _ in .init(hangUp: true) }
        try check(http.send(.init(method: "PUT", path: ["a"], body: Data("x".utf8))).error == "network", "没有答话就断开")
        reset { _ in .init(stall: true) }
        var start = Date()
        try check(http.send(.init(method: "GET", path: ["a"])).error == "network" && Date().timeIntervalSince(start) < 5, "没有动静就超时")
        var patient = options
        patient.idleTimeout = 30
        let slow = make(root, options: patient)
        reset { _ in .init(stall: true) }
        start = Date()
        DispatchQueue.global().asyncAfter(deadline: .now() + 0.3) { slow.cancel() }
        try check(slow.send(.init(method: "GET", path: ["a"])).error == "cancelled" && Date().timeIntervalSince(start) < 5, "取消正在发的请求")
        server.forget()
        try check(slow.send(.init(method: "GET", path: ["a"])).error == "cancelled" && server.requests.isEmpty, "取消后不再发请求")

        // 代理：https 经代理，明文的内网请求不经过
        let proxy = TestServer { _ in .status(502) }
        var proxied = options
        proxied.proxy = ["HTTPSEnable": 1, "HTTPSProxy": "127.0.0.1", "HTTPSPort": proxy.port, "HTTPEnable": 1, "HTTPProxy": "127.0.0.1", "HTTPPort": proxy.port]
        reset { _ in .status(200) }
        try check(make(root, options: proxied).send(.init(method: "GET", path: ["a"])).status == 200 && proxy.requests.isEmpty, "内网 http 不走代理")
        try check(make(URL(string: "https://dav.example.com/Suzu/")!, options: proxied).send(.init(method: "GET", path: ["a"])).error == "network", "代理连不上")
        try check(proxy.requests.first?.method == "CONNECT" && proxy.requests.first?.target == "dav.example.com:443"
                  && proxy.requests.allSatisfy { !$0.headers.keys.contains("authorization") }, "https 经代理建立隧道，代理看不到账号")

        let gone = TestServer { _ in .status(200) }.url("/")
        try check(make(gone).send(.init(method: "GET")).error == "network", "连不上")
    }

    static func certificates(in dir: URL) throws {
        try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        let script = URL(fileURLWithPath: #filePath).deletingLastPathComponent().appendingPathComponent("tls_server.py")
        let p = Process(), out = Pipe()
        p.executableURL = URL(fileURLWithPath: "/usr/bin/python3")
        p.arguments = ["-I", script.path, dir.path]
        p.standardOutput = out
        try p.run()
        defer { p.terminate() }
        let line = String(decoding: out.fileHandleForReading.availableData, as: UTF8.self)
        guard let port = Int(line.trimmingCharacters(in: .whitespacesAndNewlines)) else { throw Failure(detail: "HTTPS 测试服务没有启动") }
        let r = RemoteHTTP(root: URL(string: "https://127.0.0.1:\(port)/")!, account: "a", password: "b", allowsHTTP: true).send(.init(method: "GET", path: ["a"]))
        try check(r.status == 0 && r.error == "untrusted", "自签证书不可信：\(r.error)")
        p.terminate()
        try check(out.fileHandleForReading.readDataToEndOfFile().isEmpty, "证书不可信时请求没有发出去")
    }

    static func finder() throws {
        let server = TestServer { $0.target == "/dav/" ? .status(401) : .init(status: 200, body: Data("<html>".utf8)) }
        let host = "127.0.0.1:\(server.port)"
        try check(RemoteFinder.find("http://" + host) == .address(URL(string: "http://\(host)/dav/")!), "找到常见的 /dav/")
        try check(server.requests.allSatisfy { $0.headers["authorization"] == nil && $0.method == "PROPFIND" }, "找地址时不带账号")
        server.respond { _ in .status(404) }
        try check(RemoteFinder.find("http://" + host) == .failed("bad_address"), "能连上但没有 WebDAV")
        server.respond { $0.target == "/dav/" ? .status(207) : .status(405) }
        try check(RemoteFinder.find(host, options: .init(idleTimeout: 1)) == .address(URL(string: "http://\(host)/dav/")!), "没写协议的内网地址，https 不通时试 http")
    }
}
