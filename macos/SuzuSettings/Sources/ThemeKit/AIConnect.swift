import AppKit

/// 把主题工具接进别的 AI 应用。各家的办法不同：Cursor 和 VS Code 有专用链接，Claude 桌面版认安装包，Antigravity 只能写它的配置文件
struct AIConnect {
    static let serverName = "suzu-theme"

    enum Client: String, CaseIterable, Identifiable {
        case antigravity, claude, cursor, vscode
        var id: String { rawValue }
        var title: String {
            switch self { case .antigravity: "Antigravity"; case .claude: "Claude"; case .cursor: "Cursor"; case .vscode: "VS Code" }
        }
        var bundleID: String {
            switch self {
            case .antigravity: "com.google.antigravity"
            case .claude: "com.anthropic.claudefordesktop"
            case .cursor: "com.todesktop.230313mzl4w4u92"
            case .vscode: "com.microsoft.VSCode"
            }
        }
    }

    enum State { case absent, outdated, added }

    /// 设置程序自己的路径，AI 应用由它启动主题工具
    var program = Bundle.main.executablePath ?? CommandLine.arguments[0]
    var home = FileManager.default.homeDirectoryForCurrentUser

    private var server: SceneJSON { .fields(["command": .string(program), "args": .array([.string("theme"), .string("mcp")])]) }

    /// 本机装了哪些
    @MainActor static func installed() -> [(client: Client, app: URL)] {
        Client.allCases.compactMap { c in NSWorkspace.shared.urlForApplication(withBundleIdentifier: c.bundleID).map { (c, $0) } }
    }

    // MARK: 复制

    var configText: String { SceneJSON.fields(["mcpServers": .fields([:]).setting(Self.serverName, server)]).text(indented: true) }
    var claudeCodeCommand: String { "claude mcp add --scope user \(Self.serverName) -- \(quoted) theme mcp" }
    var codexCommand: String { "codex mcp add \(Self.serverName) -- \(quoted) theme mcp" }
    private var quoted: String { "'" + program.replacingOccurrences(of: "'", with: "'\\''") + "'" }

    // MARK: 专用链接

    func link(_ client: Client) -> URL? {
        // 只留字母和数字不转义，+ / = 在链接里另有含义
        func escaped(_ s: String) -> String { s.addingPercentEncoding(withAllowedCharacters: .alphanumerics) ?? "" }
        switch client {
        case .cursor:
            return URL(string: "cursor://anysphere.cursor-deeplink/mcp/install?name=\(Self.serverName)&config=\(escaped(Data(server.text(indented: false).utf8).base64EncodedString()))")
        case .vscode:
            return URL(string: "vscode:mcp/install?" + escaped(SceneJSON.fields(["name": .string(Self.serverName)]).merging(server).text(indented: false)))
        default: return nil
        }
    }

    // MARK: Claude 安装包

    /// 做一个 .mcpb，由 Claude 自己弹窗确认安装
    func claudePackage(in dir: URL, version: String) throws -> URL {
        let fm = FileManager.default, root = dir.appendingPathComponent("suzu-theme", isDirectory: true), out = dir.appendingPathComponent("suzu-theme.mcpb")
        for old in [root, out] where fm.fileExists(atPath: old.path) { try fm.removeItem(at: old) }
        try fm.createDirectory(at: root.appendingPathComponent("server"), withIntermediateDirectories: true)
        let script = root.appendingPathComponent("server/suzu-theme")
        try Data("#!/bin/sh\nexec \(quoted) theme mcp\n".utf8).write(to: script)
        try fm.setAttributes([.posixPermissions: 0o755], ofItemAtPath: script.path)
        let manifest = SceneJSON.fields([
            "manifest_version": .string("0.3"), "name": .string(Self.serverName), "display_name": .string("Suzu 主题工具"), "version": .string(version),
            "description": .string("为 Suzu 输入法的候选框做主题"), "author": .fields(["name": .string("Suzu")]),
            "server": .fields(["type": .string("binary"), "entry_point": .string("server/suzu-theme"), "mcp_config": server]),
            "compatibility": .fields(["platforms": .array([.string("darwin")])]),
        ])
        try Data(manifest.text(indented: true).utf8).write(to: root.appendingPathComponent("manifest.json"))
        let zip = Process()
        zip.executableURL = URL(fileURLWithPath: "/usr/bin/zip")
        zip.arguments = ["-q", "-X", "-r", out.path, "manifest.json", "server"]
        zip.currentDirectoryURL = root
        try zip.run()
        zip.waitUntilExit()
        try? fm.removeItem(at: root)
        guard zip.terminationStatus == 0 else { throw ThemeWorkshop.Failure(String(localized: "安装包做不出来")) }
        return out
    }

    // MARK: Antigravity 的配置文件

    var antigravityFile: URL { home.appendingPathComponent(".gemini/config/mcp_config.json") }

    func antigravityState() -> State {
        guard let have = (try? read(antigravityFile))?["mcpServers"]?[Self.serverName] else { return .absent }
        return have["command"] == server["command"] && have["args"] == server["args"] ? .added : .outdated
    }

    /// 只加或去掉自己这一条，其余原样保留。动手前把原文件备份在旁边
    func setAntigravity(_ on: Bool) throws {
        let fm = FileManager.default, file = antigravityFile.resolvingSymlinksInPath(), exists = fm.fileExists(atPath: file.path)
        var root = try read(file)
        var servers = root["mcpServers"] ?? .object([])
        guard servers.isObject else { throw Self.unreadable(file) }
        guard on ? antigravityState() != .added : servers[Self.serverName] != nil else { return }     // 已经是想要的样子就不写
        servers[Self.serverName] = on ? server : nil
        root["mcpServers"] = servers
        // 里面可能有别的服务的令牌，新文件和备份都沿用原来的权限
        let mode = exists ? (try fm.attributesOfItem(atPath: file.path)[.posixPermissions] ?? 0o600) : 0o600
        try fm.createDirectory(at: file.deletingLastPathComponent(), withIntermediateDirectories: true)
        if exists {
            let backup = file.appendingPathExtension("suzu-backup")
            if fm.fileExists(atPath: backup.path) { try fm.removeItem(at: backup) }
            try fm.copyItem(at: file, to: backup)
        }
        let temp = file.deletingLastPathComponent().appendingPathComponent(".\(UUID().uuidString).json")
        guard fm.createFile(atPath: temp.path, contents: Data((root.text(indented: true) + "\n").utf8), attributes: [.posixPermissions: mode]) else {
            throw ThemeWorkshop.Failure(String(localized: "写不了 \(file.path)"))
        }
        guard rename(temp.path, file.path) == 0 else {
            try? fm.removeItem(at: temp)
            throw ThemeWorkshop.Failure(String(localized: "写不了 \(file.path)"))
        }
    }

    /// 没有文件或是空文件时当作空配置；读不懂就不动它
    private func read(_ file: URL) throws -> SceneJSON {
        guard FileManager.default.fileExists(atPath: file.path) else { return .object([]) }
        let text = String(decoding: try Data(contentsOf: file), as: UTF8.self)
        guard !text.allSatisfy(\.isWhitespace) else { return .object([]) }
        guard let root = SceneJSON.parse(text), root.isObject else { throw Self.unreadable(file) }
        return root
    }
    private static func unreadable(_ file: URL) -> Error { ThemeWorkshop.Failure(String(localized: "看不懂 \(file.path)，没有改动。可以用“复制配置”手动添加")) }
}

private extension SceneJSON {
    func setting(_ key: String, _ value: SceneJSON) -> SceneJSON { var v = self; v[key] = value; return v }
    func merging(_ other: SceneJSON) -> SceneJSON { other.fields.reduce(self) { $0.setting($1.key, $1.value) } }
}
