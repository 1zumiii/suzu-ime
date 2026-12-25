import AppKit
import ImageIO

/// 主题工具的自检：走 MCP 的入口，和 AI 用的是同一条路
enum ThemeKitSelfCheck {
    private struct Failure: LocalizedError { let errorDescription: String? }

    static func run(in dir: URL) throws {
        let data = dir.appendingPathComponent("theme-kit", isDirectory: true)
        try? FileManager.default.removeItem(at: data)
        let mcp = ThemeMCP(shop: ThemeWorkshop(userDataDir: data))
        func check(_ ok: Bool, _ what: String) throws { if !ok { throw Failure(errorDescription: "主题工具：\(what)") } }
        func ask(_ method: String, _ params: SceneJSON) throws -> SceneJSON {
            let line = SceneJSON.fields(["jsonrpc": .string("2.0"), "id": .number(7), "method": .string(method), "params": params]).text(indented: false)
            guard let r = mcp.reply(to: line), r["id"]?.double == 7, let result = r["result"] else { throw Failure(errorDescription: "主题工具：\(method) 没有回应") }
            return result
        }
        func call(_ name: String, _ args: KeyValuePairs<String, SceneJSON>) throws -> (text: String, failed: Bool, image: Data?) {
            let r = try ask("tools/call", .fields(["name": .string(name), "arguments": .fields(args)]))
            let parts = r["content"]?.items ?? []
            return (parts.first?["text"]?.string ?? "", r["isError"]?.bool == true, parts.dropFirst().first?["data"]?.string.flatMap { Data(base64Encoded: $0) })
        }

        try check(ask("initialize", .fields(["protocolVersion": .string("2025-03-26")]))["protocolVersion"]?.string == "2025-03-26", "协议版本")
        try check(mcp.reply(to: "{\"jsonrpc\":\"2.0\",\"method\":\"notifications/initialized\"}") == nil, "通知不该有回应")
        try check(mcp.reply(to: "{")?["error"]?["code"]?.double == -32700, "坏的输入")
        try check(ask("tools/list", .object([]))["tools"]?.items.count == ThemeCommand.tools.count, "工具列表")
        for topic in ["design", "format", "edit", "settings"] {
            let r = try call("guide", ["topic": .string(topic)])
            try check(!r.failed && r.text.count > 400, "说明 \(topic)")
        }
        try check(ThemeWorkshop.parameters.contains { $0.key == "fontSize" } && !ThemeWorkshop.parameters.contains { $0.key.hasPrefix("aiBadge") }, "参数表")

        let name = SceneJSON.string("自检"), theme: KeyValuePairs<String, SceneJSON> = ["theme": name]
        try check(!call("new", theme).failed && call("new", theme).failed, "新建，重名要拒绝")
        for bad in ["../外面", ".隐藏", "a/b", " "] { try check(call("new", ["theme": .string(bad)]).failed, "名字 \(bad) 该拒绝") }
        let before = try call("show", theme).text
        let step = SceneJSON.parse("{\"op\":\"material.number\",\"slot\":\"panel\",\"key\":\"thickness\",\"value\":6}")!
        let wrong = try call("edit", ["theme": name, "ops": .array([step, .fields(["op": .string("nothing")])])])
        try check(wrong.failed && wrong.text.contains("第 2 步") && call("show", theme).text == before, "有一步做不了就都不改")
        try check(!call("edit", ["theme": name, "ops": .array([step])]).failed && call("show", theme).text.contains("\"thickness\": 6"), "单步操作")
        let broken = try call("write", ["theme": name, "scene": .string("{\"version\":1,\"name\":\"x\",\"glare\":9}")])
        try check(broken.failed && broken.text.contains("glare") && call("show", theme).text.contains("\"thickness\": 6"), "写坏时保留原来的，并说明在哪")
        let set = try call("set", ["theme": name, "values": .fields(["fontSize": .number(99), "highlightTextGlowColorHex": .string("#FF8800")])])
        try check(set.text.contains("24") && call("show", theme).text.contains("highlightTextGlowColorHex"), "参数收进范围")
        try check(call("set", ["theme": name, "values": .fields(["sceneTheme": .string("x")])]).failed, "不能改场景编号")

        let shot = try call("preview", theme)
        guard let png = shot.image, let src = CGImageSourceCreateWithData(png as CFData, nil), let image = CGImageSourceCreateImageAtIndex(src, 0, nil) else {
            throw Failure(errorDescription: "主题工具：没有预览图 \(shot.text)")
        }
        try check(image.width <= 2000 && image.height > 600 && shot.text.contains("对比度"), "预览图 \(image.width) × \(image.height)")
        try check(call("preview", theme).image == png, "同样的主题每次画出来要一样")
        try check(!call("animate", ["theme": name, "words": .array([.string("一"), .string("二")])]).failed, "动图")
        let gif = data.appendingPathComponent("theme-drafts/自检/preview/animation.gif")
        try check(CGImageSourceCreateWithURL(gif as CFURL, nil).map(CGImageSourceGetCount) == 80, "动图帧数")

        try check(!call("save", ["theme": name, "name": .string("成品")]).failed && !call("save", theme).failed, "存进我的主题")
        let shop = ThemeWorkshop(userDataDir: data)
        try check(shop.library().map(\.name).sorted() == ["成品", "自检"] && !FileManager.default.fileExists(atPath: AppearanceSettings.fileURL(in: data).path), "只新增卡片，不换用户的外观")
        _ = try call("edit", ["theme": name, "ops": .array([SceneJSON.parse("{\"op\":\"material.number\",\"slot\":\"panel\",\"key\":\"thickness\",\"value\":7}")!])])
        try check(call("save", theme).text.contains("已更新") && shop.library().count == 2, "再存一次应更新原来的卡片")
        guard let card = shop.library().first(where: { $0.name == "自检" }), var edited = ThemeWorkshop.meta(in: card.folder) else { throw Failure(errorDescription: "主题工具：卡片不见了") }
        try check(call("new", ["theme": .string("看更新"), "from": .string("自检")]).failed == false && call("show", ["theme": .string("看更新")]).text.contains("\"thickness\": 7"), "更新后的内容")
        edited.contentDigest = nil     // 用户在画布上改过之后就是这样
        try ThemeLibraryStore.writeMeta(edited, to: card.folder)
        try check(!call("save", theme).text.contains("已更新") && shop.library().count == 3, "用户改过的卡片不能盖掉")
        try check(!call("new", ["theme": .string("照着改"), "from": .string("成品")]).failed && call("show", ["theme": .string("照着改")]).text.contains("\"thickness\": 6"), "照着卡片改")
        try MainActor.assumeIsolated { try appears(data, shop) }
        try connect(data)
    }

    /// 设置程序开着时，外面存进来的主题要自己出现，更新和删除也一样
    @MainActor private static func appears(_ data: URL, _ shop: ThemeWorkshop) throws {
        let library = ThemeLibraryStore(userDataDir: data)
        library.watchFolder()
        func wait(_ what: String, _ ok: () -> Bool) throws {
            let end = Date().addingTimeInterval(5)
            while !ok() {
                guard Date() < end else { throw Failure(errorDescription: "主题工具：\(what)") }
                RunLoop.main.run(until: Date().addingTimeInterval(0.05))
            }
        }
        let count = library.items.count
        var draft = try shop.open("照着改")
        let id = try shop.save(draft, name: "外面来的", author: "").id
        try wait("外面存进来的主题没有自己出现") { library.items.count == count + 1 && library.items.contains { $0.id == id } }
        draft.settings.fontSize = 21
        guard try shop.save(draft, name: "外面来的", author: "").updated else { throw Failure(errorDescription: "主题工具：应更新原来的卡片") }
        try wait("更新后的主题没有换上") { library.items.first { $0.id == id }?.settings.fontSize == 21 }
        try FileManager.default.removeItem(at: data.appendingPathComponent("gallery/themes/\(id)"))
        try wait("删掉的主题还在列表里") { library.items.count == count }
    }

    /// 接入别的 AI 应用：配置文件只动自己那一条，链接和安装包读得回来
    private static func connect(_ dir: URL) throws {
        func check(_ ok: Bool, _ what: String) throws { if !ok { throw Failure(errorDescription: "接入 AI：\(what)") } }
        let fm = FileManager.default, path = "/Users/某人/Input Methods/it's/SuzuSettings"
        let c = AIConnect(program: path, home: dir), file = c.antigravityFile
        try check(c.antigravityState() == .absent, "没有配置文件时")
        try c.setAntigravity(true)
        try check(c.antigravityState() == .added, "从没有文件起添加")
        let old = "{\n  \"theme\": 1.50,\n  \"mcpServers\": {\n    \"mine\": {\n      \"serverUrl\": \"http://x/\"\n    }\n  }\n}\n"
        try Data(old.utf8).write(to: file)
        try fm.setAttributes([.posixPermissions: 0o600], ofItemAtPath: file.path)
        try c.setAntigravity(true)
        let backup = file.appendingPathExtension("suzu-backup")
        try check(String(decoding: Data(contentsOf: backup), as: UTF8.self) == old, "备份")
        for f in [file, backup] { try check(fm.attributesOfItem(atPath: f.path)[.posixPermissions] as? Int == 0o600, "权限") }
        try check(AIConnect(program: "/别处", home: dir).antigravityState() == .outdated, "路径变了要能更新")
        try c.setAntigravity(false)
        try check(String(decoding: Data(contentsOf: file), as: UTF8.self) == old, "移除后和原来一样")
        try Data("{ // 注释\n}".utf8).write(to: file)
        try check((try? c.setAntigravity(true)) == nil && String(decoding: Data(contentsOf: file), as: UTF8.self) == "{ // 注释\n}", "看不懂的配置不动")

        let parts = c.link(.cursor).flatMap { URLComponents(url: $0, resolvingAgainstBaseURL: false) }
        let config = parts?.queryItems?.first { $0.name == "config" }?.value.flatMap { Data(base64Encoded: $0) }.flatMap { SceneJSON.parse(String(decoding: $0, as: UTF8.self)) }
        try check(config?["command"]?.string == path && config?["args"]?.items.count == 2, "Cursor 链接")
        let code = c.link(.vscode)?.absoluteString.components(separatedBy: "install?").last?.removingPercentEncoding.flatMap(SceneJSON.parse)
        try check(code?["name"]?.string == AIConnect.serverName && code?["command"]?.string == path, "VS Code 链接")
        try check((try fm.attributesOfItem(atPath: c.claudePackage(in: dir, version: "3.3.0").path)[.size] as? Int ?? 0) > 300, "Claude 安装包")
    }
}
