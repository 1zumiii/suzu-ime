import AppKit

/// 把主题工具接进别的 AI 应用。各家的办法不同：Cursor 和 VS Code 有专用链接，Claude 桌面版认安装包，Codex 用它自带的命令，Antigravity 只能写它的配置文件
struct AIConnect {
    static let serverName = "suzu-theme"

    enum Client: String, CaseIterable, Identifiable {
        case antigravity, claude, codex, cursor, vscode
        var id: String { rawValue }
        var title: String {
            switch self { case .antigravity: "Antigravity"; case .claude: "Claude"; case .codex: "Codex"; case .cursor: "Cursor"; case .vscode: "VS Code" }
        }
        var bundleID: String {
            switch self {
            case .antigravity: "com.google.antigravity"
            case .claude: "com.anthropic.claudefordesktop"
            case .codex: "com.openai.codex"
            case .cursor: "com.todesktop.230313mzl4w4u92"
            case .vscode: "com.microsoft.VSCode"
            }
        }
    }

    enum State { case absent, outdated, added }

    /// 设置程序自己的路径，AI 应用由它启动主题工具
    var program = Bundle.main.executablePath ?? CommandLine.arguments[0]
    var home = FileManager.default.homeDirectoryForCurrentUser
    /// Codex 自带的命令行
    var codexTool = NSWorkspace.shared.urlForApplication(withBundleIdentifier: Client.codex.bundleID)?.appendingPathComponent("Contents/Resources/codex-cli/bin/codex")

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

    static var about: String { String(localized: "让 AI 助手通过 MCP 设计主题。") }
    private static var details: String {
        String(localized: """
        说出想要的样子，Agent 就能在方寸绘境里做出 Suzu 输入法的候选框主题。

        - **设计**：材质、描边、灯光、光晕、3D 模型、文字发光和切换动画，和你在绘境里能调的一样。
        - **预览**：每改一轮都会自己看效果，包括静止、切换过程和细节，也能导出动图。
        - **保存**：做好后存进“我的主题”，不会替换正在使用的主题。

        可以这样说：“做一套雨夜霓虹的主题，选中的候选像刚通电的灯牌。”
        """)
    }

    /// 应用图标，512 像素
    @MainActor private static func icon() throws -> Data {
        let size = 512
        guard let rep = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: size, pixelsHigh: size, bitsPerSample: 8, samplesPerPixel: 4, hasAlpha: true,
                                         isPlanar: false, colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0) else { throw ThemeWorkshop.Failure(String(localized: "无法生成安装包")) }
        NSGraphicsContext.saveGraphicsState()
        NSGraphicsContext.current = NSGraphicsContext(bitmapImageRep: rep)
        NSWorkspace.shared.icon(forFile: Bundle.main.bundlePath).draw(in: NSRect(x: 0, y: 0, width: size, height: size))
        NSGraphicsContext.restoreGraphicsState()
        guard let png = rep.representation(using: .png, properties: [:]) else { throw ThemeWorkshop.Failure(String(localized: "无法生成安装包")) }
        return png
    }

    /// 做一个 .mcpb，由 Claude 自己弹窗确认安装
    @MainActor func claudePackage(in dir: URL, version: String) throws -> URL {
        let fm = FileManager.default, root = dir.appendingPathComponent("suzu-theme", isDirectory: true), out = dir.appendingPathComponent("suzu-theme.mcpb")
        for old in [root, out] where fm.fileExists(atPath: old.path) { try fm.removeItem(at: old) }
        try fm.createDirectory(at: root.appendingPathComponent("server"), withIntermediateDirectories: true)
        let script = root.appendingPathComponent("server/suzu-theme")
        try Data("#!/bin/sh\nexec \(quoted) theme mcp\n".utf8).write(to: script)
        try fm.setAttributes([.posixPermissions: 0o755], ofItemAtPath: script.path)
        let manifest = SceneJSON.fields([
            "manifest_version": .string("0.3"), "name": .string(Self.serverName), "display_name": .string(String(localized: "方寸绘境")), "version": .string(version),
            "description": .string(Self.about), "long_description": .string(Self.details), "icon": .string("icon.png"),
            "author": .fields(["name": .string("Suzu"), "url": .string("https://github.com/1zumiii/suzu-ime")]),
            "homepage": .string("https://github.com/1zumiii/suzu-ime"),
            "tools": .array(ThemeCommand.tools.map { .fields(["name": .string($0.name), "description": .string($0.about)]) }),
            "server": .fields(["type": .string("binary"), "entry_point": .string("server/suzu-theme"), "mcp_config": server]),
            "compatibility": .fields(["platforms": .array([.string("darwin")])]),
        ])
        try Data(manifest.text(indented: true).utf8).write(to: root.appendingPathComponent("manifest.json"))
        try Self.icon().write(to: root.appendingPathComponent("icon.png"))
        let zip = Process()
        zip.executableURL = URL(fileURLWithPath: "/usr/bin/zip")
        zip.arguments = ["-q", "-X", "-r", out.path, "manifest.json", "icon.png", "server"]
        zip.currentDirectoryURL = root
        try zip.run()
        zip.waitUntilExit()
        try? fm.removeItem(at: root)
        guard zip.terminationStatus == 0 else { throw ThemeWorkshop.Failure(String(localized: "无法生成安装包")) }
        return out
    }

    // MARK: Codex

    private var codexHome: URL { home.appendingPathComponent(".codex") }

    /// 由 Codex 自己读配置，写法再怎么变也认得
    func codexState() -> State {
        guard FileManager.default.fileExists(atPath: codexHome.appendingPathComponent("config.toml").path),
              let out = try? codex(["mcp", "get", Self.serverName, "--json"]), let have = SceneJSON.parse(out)?["transport"] else { return .absent }
        return have["command"] == server["command"] && have["args"] == server["args"] ? .added : .outdated
    }

    /// 同名的会被换掉，不会越加越多。其余配置和注释由 Codex 原样保留
    func setCodex(_ on: Bool) throws {
        _ = try codex(on ? ["mcp", "add", Self.serverName, "--", program, "theme", "mcp"] : ["mcp", "remove", Self.serverName])
    }

    private func codex(_ arguments: [String]) throws -> String {
        guard let tool = codexTool, FileManager.default.isExecutableFile(atPath: tool.path) else {
            throw ThemeWorkshop.Failure(String(localized: "未找到 Codex 命令行工具。可在“更多”中复制命令并手动添加。"))
        }
        let run = Process(), out = Pipe()
        run.executableURL = tool
        run.arguments = arguments
        run.environment = ProcessInfo.processInfo.environment.merging(["CODEX_HOME": codexHome.path]) { $1 }
        run.standardOutput = out
        run.standardError = FileHandle.nullDevice
        run.standardInput = FileHandle.nullDevice
        try run.run()
        let data = out.fileHandleForReading.readDataToEndOfFile()
        run.waitUntilExit()
        guard run.terminationStatus == 0 else { throw ThemeWorkshop.Failure(String(localized: "Codex 未能应用更改。可在“更多”中复制命令并手动添加。")) }
        return String(decoding: data, as: UTF8.self)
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
            throw ThemeWorkshop.Failure(String(localized: "无法写入 \(file.path)"))
        }
        guard rename(temp.path, file.path) == 0 else {
            try? fm.removeItem(at: temp)
            throw ThemeWorkshop.Failure(String(localized: "无法写入 \(file.path)"))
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
    private static func unreadable(_ file: URL) -> Error { ThemeWorkshop.Failure(String(localized: "无法解析 \(file.path)，原配置未修改。可在“更多”中复制配置并手动添加。")) }
}

private extension SceneJSON {
    func setting(_ key: String, _ value: SceneJSON) -> SceneJSON { var v = self; v[key] = value; return v }
    func merging(_ other: SceneJSON) -> SceneJSON { other.fields.reduce(self) { $0.setting($1.key, $1.value) } }
}
