import Foundation

/// WebDAV 地址的规则（ime-303）：补全、来源、内网判断、拼网址。都是纯函数，不联网。
enum RemoteAddress {
    /// 用户的目录下固定用这个文件夹
    static let folder = "Suzu"

    /// 把用户填的地址整理成 https://主机/路径/。没写协议时补 https。写着账号密码、查询参数或不是网址时返回 nil
    static func normalize(_ text: String) -> URL? {
        var s = text.trimmingCharacters(in: .whitespacesAndNewlines)
        if !s.contains("://") { s = "https://" + s }
        guard var c = URLComponents(string: s), let scheme = c.scheme?.lowercased(), scheme == "https" || scheme == "http",
              let host = c.host, validHost(host), c.user == nil, c.password == nil, c.query == nil, c.fragment == nil else { return nil }
        c.scheme = scheme
        c.host = host.lowercased()
        if c.port == (scheme == "https" ? 443 : 80) { c.port = nil }
        if !c.percentEncodedPath.hasSuffix("/") { c.percentEncodedPath += "/" }
        guard let url = c.url, segments(url) != nil else { return nil }
        return url
    }

    // MARK: - 界面上的两栏

    enum Problem { case empty, server, port }

    /// 协议、主机和端口、路径
    private static func parts(_ s: String) -> (scheme: Substring, authority: Substring, path: Substring) {
        let from = s.range(of: "://")?.upperBound ?? s.startIndex
        let to = s[from...].firstIndex(of: "/") ?? s.endIndex
        return (s[..<from], s[from..<to], s[to...])
    }

    /// 把写在一起的端口拆出来。没有写端口时原样返回，端口为空
    static func split(_ text: String) -> (server: String, port: String) {
        let s = text.trimmingCharacters(in: .whitespacesAndNewlines), p = parts(s)
        guard let m = p.authority.wholeMatch(of: /(\[[^\]]*\]|[^:]*):([0-9]*)/) else { return (s, "") }
        return ("\(p.scheme)\(m.1)\(p.path)", String(m.2))
    }

    /// 两栏合成一个地址。服务器栏里也写了端口时以它为准
    static func join(_ server: String, port: String) -> String {
        let s = server.trimmingCharacters(in: .whitespacesAndNewlines), port = port.trimmingCharacters(in: .whitespaces)
        if port.isEmpty || !split(s).port.isEmpty { return s }
        let p = parts(s)
        return "\(p.scheme)\(p.authority):\(port)\(p.path)"
    }

    /// 两栏里有没有填错的
    static func check(_ server: String, port: String) -> Problem? {
        if server.trimmingCharacters(in: .whitespaces).isEmpty { return .empty }
        let typed = split(server), p = typed.port.isEmpty ? port.trimmingCharacters(in: .whitespaces) : typed.port
        if !p.isEmpty, !p.allSatisfy({ ("0"..."9").contains($0) }) || !(1...65535).contains(Int(p) ?? 0) { return .port }
        return normalize(typed.server) == nil ? .server : nil
    }

    /// 去掉主机名里不可能有的字符，全角的句号、冒号和斜杠换成半角。路径照原样
    static func clean(_ text: String) -> String {
        let s = text.replacing("：", with: ":").replacing("／", with: "/"), p = parts(s)
        let host = p.authority.map { $0 == "。" ? "." : $0 }.filter { validCharacter($0) || ".:[]%@".contains($0) }
        return p.scheme.filter { !$0.isWhitespace } + String(host) + String(p.path)
    }

    /// 主机名只能是字母、数字、连字符、下划线和点，或其他语言的文字
    private static func validHost(_ host: String) -> Bool {
        if host.contains(":") { return reach(ip: host) != nil }
        let labels = (host.hasSuffix(".") ? String(host.dropLast()) : host).split(separator: ".", omittingEmptySubsequences: false)
        guard labels.allSatisfy({ !$0.isEmpty && $0.count <= 63 && !$0.hasPrefix("-") && !$0.hasSuffix("-") && $0.allSatisfy(validCharacter) }) else { return false }
        // 全是数字的只能是完整的 IPv4，例如 192.168.1 和 300.1.1.1 都不行
        return !labels.last!.allSatisfy { ("0"..."9").contains($0) } || reach(ip: host) != nil
    }

    private static func validCharacter(_ c: Character) -> Bool {
        c.isASCII ? c.isLetter || c.isNumber || c == "-" || c == "_" : c.isLetter || c.isNumber
    }

    /// 只写了主机和端口
    static func isBare(_ url: URL) -> Bool { url.path(percentEncoded: true) == "/" }

    /// 同步目录的网址：用户的地址加上固定的文件夹。照着界面上的完整网址填的，不再多加一层
    static func root(_ base: URL) -> URL {
        base.lastPathComponent == folder ? base : base.appending(path: folder, directoryHint: .isDirectory)
    }

    /// 从根目录和未编码的路径段拼出网址，逐段编码。段不合法时返回 nil
    static func url(root: URL, path: [String], directory: Bool) -> URL? {
        guard var c = URLComponents(url: root, resolvingAgainstBaseURL: false) else { return nil }
        var p = c.percentEncodedPath
        if !p.hasSuffix("/") { p += "/" }
        for (i, s) in path.enumerated() {
            guard !s.isEmpty, s != ".", s != "..", !s.contains("/"), !s.contains("\0"),
                  let e = s.addingPercentEncoding(withAllowedCharacters: unreserved) else { return nil }
            p += e + (i + 1 < path.count || directory ? "/" : "")
        }
        c.percentEncodedPath = p
        return c.url
    }

    /// 协议、主机和端口都相同才算同一来源
    static func sameOrigin(_ a: URL, _ b: URL) -> Bool { origin(a) == origin(b) }

    static func origin(_ u: URL) -> String {
        let scheme = u.scheme?.lowercased() ?? ""
        return "\(scheme)://\(u.host(percentEncoded: false)?.lowercased() ?? ""):\(u.port ?? (scheme == "https" ? 443 : 80))"
    }

    /// 同一来源，而且在根目录以内。带 .. 或编码过的斜杠的一律不算
    static func isInside(_ u: URL, root: URL) -> Bool {
        guard sameOrigin(u, root), let a = segments(u), let r = segments(root) else { return false }
        return a.starts(with: r)
    }

    /// 还原后的路径段，忽略末尾的斜杠
    private static func segments(_ u: URL) -> [String]? {
        var out: [String] = []
        for raw in u.path(percentEncoded: true).split(separator: "/") {
            guard let s = String(raw).removingPercentEncoding, s != ".", s != "..", !s.contains("/"), !s.contains("\\") else { return nil }
            out.append(s)
        }
        return out
    }

    private static let unreserved = CharacterSet(charactersIn: "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-._~")

    // MARK: - 内网

    enum Reach { case loopback, lan, other }

    /// 直接写成 IP 的地址属于哪一类。不是 IP 时返回 nil
    static func reach(ip text: String) -> Reach? {
        let s = text.hasPrefix("[") && text.hasSuffix("]") ? String(text.dropFirst().dropLast()) : text
        var v4 = in_addr(), v6 = in6_addr()
        if inet_pton(AF_INET, s, &v4) == 1 { return reach(v4: withUnsafeBytes(of: v4) { Array($0) }) }
        guard inet_pton(AF_INET6, String(s.prefix { $0 != "%" }), &v6) == 1 else { return nil }
        let b = withUnsafeBytes(of: v6) { Array($0) }
        if b[..<10].allSatisfy({ $0 == 0 }), b[10] == 0xFF, b[11] == 0xFF { return reach(v4: Array(b[12...])) }
        if b[..<15].allSatisfy({ $0 == 0 }), b[15] == 1 { return .loopback }
        if b[0] & 0xFE == 0xFC || (b[0] == 0xFE && b[1] & 0xC0 == 0x80) { return .lan }
        return .other
    }

    private static func reach(v4 b: [UInt8]) -> Reach {
        switch (b[0], b[1]) {
        case (127, _): .loopback
        case (10, _), (192, 168), (169, 254), (172, 16...31): .lan
        default: .other
        }
    }

    /// 可以在用户允许后用 http 连的主机：直接写成内网 IP、本机，或 .local 名称。
    /// 其他域名可能解析到公网，密码会明文发出去
    static func mayUseHTTP(host: String) -> Bool {
        let h = host.lowercased()
        if let r = reach(ip: h) { return r != .other }
        return h == "localhost" || h.hasSuffix(".local") || h.hasSuffix(".local.")
    }

    /// 查出来的地址都是内网或本机
    static func allLocal(_ addresses: [String]) -> Bool {
        !addresses.isEmpty && addresses.allSatisfy { reach(ip: $0).map { $0 != .other } ?? false }
    }

    static func resolve(_ host: String) -> [String] {
        var hints = addrinfo(), list: UnsafeMutablePointer<addrinfo>?
        hints.ai_socktype = SOCK_STREAM
        guard getaddrinfo(host, nil, &hints, &list) == 0 else { return [] }
        defer { freeaddrinfo(list) }
        var out: [String] = []
        var at = list
        while let a = at?.pointee {
            var name = [CChar](repeating: 0, count: Int(NI_MAXHOST))
            if getnameinfo(a.ai_addr, a.ai_addrlen, &name, socklen_t(name.count), nil, 0, NI_NUMERICHOST) == 0 {
                out.append(String(decoding: name.prefix { $0 != 0 }.map { UInt8(bitPattern: $0) }, as: UTF8.self))
            }
            at = a.ai_next
        }
        return out
    }
}
