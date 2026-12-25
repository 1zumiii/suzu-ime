import Foundation

/// MCP 的总开关，默认关闭。关闭时各应用里的配置不动，只是工具不能用。服务每次调用都重新读，拨动后立即生效
struct ThemeAccess: Codable {
    var enabled = false

    private static func file(_ dir: URL) -> URL { dir.appendingPathComponent("theme_mcp.json") }

    static func allowed(in dir: URL) -> Bool {
        guard let data = try? Data(contentsOf: file(dir)) else { return false }
        return (try? JSONDecoder().decode(ThemeAccess.self, from: data))?.enabled ?? false
    }

    static func allow(_ on: Bool, in dir: URL) throws {
        try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        try JSONEncoder().encode(ThemeAccess(enabled: on)).write(to: file(dir), options: .atomic)
    }
}

/// MCP 服务的收发循环。Suzu 换新后，趁没有请求时换成新版程序，进程号和连接都不变，AI 应用不用重连
struct ThemeService {
    private static let resumedKey = "SUZU_MCP_RESUMED"
    let mcp: ThemeMCP

    func run() -> Int32 {
        let path = Bundle.main.executablePath ?? CommandLine.arguments[0]
        let started = Self.stamp(path)
        var candidate: String?, ready = false, buffer = Data(), chunk = [UInt8](repeating: 0, count: 65536)
        if getenv(Self.resumedKey) != nil {
            unsetenv(Self.resumedKey)
            ready = true
            // 新版的工具可能有增减，请对方重新取一次列表
            Self.send(#"{"jsonrpc":"2.0","method":"notifications/tools/list_changed"}"#)
        }
        while true {
            var input = pollfd(fd: STDIN_FILENO, events: Int16(POLLIN), revents: 0)
            let state = poll(&input, 1, 1000)
            if state < 0 {
                if errno == EINTR { continue }
                return 1
            }
            if state == 0 {
                // 连续两次看到同一份新程序才换，避开正在写入的时候
                guard buffer.isEmpty, let started, let now = Self.stamp(path), now != started else { candidate = nil; continue }
                if candidate == now { Self.restart(path, ready: ready) }
                candidate = now
                continue
            }
            let n = read(STDIN_FILENO, &chunk, chunk.count)
            if n < 0 {
                if errno == EINTR { continue }
                return 1
            }
            if n == 0 {
                if !buffer.isEmpty { answer(buffer) }
                return 0
            }
            buffer.append(contentsOf: chunk[0..<n])
            while let end = buffer.firstIndex(of: 0x0A) {
                let line = Data(buffer[buffer.startIndex..<end])
                buffer = Data(buffer[buffer.index(after: end)...])
                answer(line)
                ready = true
            }
        }
    }

    private func answer(_ line: Data) {
        let text = String(decoding: line, as: UTF8.self)
        guard !text.allSatisfy(\.isWhitespace) else { return }
        if let reply = autoreleasepool(invoking: { mcp.reply(to: text) }) { Self.send(reply.text(indented: false)) }
    }

    private static func send(_ line: String) {
        FileHandle.standardOutput.write(Data((line + "\n").utf8))
    }

    /// 程序文件的身份，换过就不同。暂时读不到时返回 nil
    private static func stamp(_ path: String) -> String? {
        var s = stat()
        guard stat(path, &s) == 0 else { return nil }
        return "\(s.st_dev).\(s.st_ino).\(s.st_size).\(s.st_mtimespec.tv_sec).\(s.st_mtimespec.tv_nsec)"
    }

    /// 原地换成新版程序。换不成就继续用现在这份
    private static func restart(_ path: String, ready: Bool) {
        if ready { setenv(resumedKey, "1", 1) }
        var args: [UnsafeMutablePointer<CChar>?] = CommandLine.arguments.map { strdup($0) } + [nil]
        execv(path, &args)
        args.forEach { free($0) }
        unsetenv(resumedKey)
    }
}
