import AppKit

/// 主题工具：一张表，命令行（SuzuSettings theme …）和 MCP（SuzuSettings theme mcp）共用
struct ThemeCommand {
    struct Reply { var text: String; var image: Data? }
    struct Option: Sendable {
        enum Kind: String, Sendable { case string, array, object }
        let name: String, about: String
        var kind = Kind.string
        var required = false
        var choices: [String] = []
    }
    struct Tool: Sendable { let name: String, about: String; let options: [Option]; let run: @Sendable (ThemeWorkshop, SceneJSON) throws -> Reply }

    private static let theme = Option(name: "theme", about: "主题名", required: true)
    private static let words = Option(name: "words", about: "示例候选，省略时用自带的一组", kind: .array)
    private static let background = Option(name: "background", about: "窗口颜色，#RRGGBB，省略时为深色")

    static let tools: [Tool] = [
        Tool(name: "guide", about: "读说明：有哪些东西能用，场景文件怎么写", options: [
            Option(name: "topic", about: "features 有哪些东西、各有什么用，format 场景文件的全部字段和范围，edit 单步操作，settings 字号间距和文字发光", required: true,
                   choices: ["features", "format", "edit", "settings"])]) { _, a in Reply(text: try ThemeGuide.text(string(a, "topic"))) },
        Tool(name: "list", about: "列出已上架的主题和能用的 3D 模型", options: []) { w, _ in
            func line(_ a: [String]) -> String { a.isEmpty ? "无" : a.joined(separator: "、") }
            return Reply(text: "已上架的主题：\(line(w.library().filter { $0.scene && $0.published }.map(\.name)))\n3D 模型：\(line(w.models()))")
        },
        Tool(name: "new", about: "新建主题。不给 from 时从一份空白的浅色候选框开始", options: [
            Option(name: "theme", about: "起个名字", required: true), Option(name: "from", about: "照着哪个主题改。已上架的见 list，用户自己的主题知道名字也能用")]) { w, a in
            let d = try w.create(string(a, "theme"), from: a["from"]?.string)
            return Reply(text: "已新建“\(d.name)”。文件在 \(d.folder.path)\n\(d.scene.text)")
        },
        Tool(name: "show", about: "看主题现在的场景文件和改过的参数", options: [theme]) { w, a in
            let d = try w.open(string(a, "theme"))
            return Reply(text: "\(d.scene.text)\n\n不在场景里的参数（guide settings 有说明）：\n\(ThemeGuide.current(d.settings))")
        },
        Tool(name: "write", about: "整份换掉场景文件。有错时说明在哪一项，不会写坏原来的", options: [
            theme, Option(name: "scene", about: "完整的场景 JSON，格式见 guide format", kind: .object, required: true)]) { w, a in
            var d = try w.open(string(a, "theme"))
            guard let scene = a["scene"] else { throw ThemeWorkshop.Failure("缺少 scene") }
            try w.replace(&d, with: scene.string ?? scene.text(indented: true))
            return Reply(text: "已写入，引擎检查通过")
        },
        Tool(name: "edit", about: "做一批单步操作，和用户在绘境里点控件相同。有一步做不了就都不改", options: [
            theme, Option(name: "ops", about: "操作列表，见 guide edit。例：[{\"op\":\"material.number\",\"slot\":\"panel\",\"key\":\"thickness\",\"value\":6}]", kind: .array, required: true)]) { w, a in
            var d = try w.open(string(a, "theme"))
            guard let ops = a["ops"]?.items, !ops.isEmpty else { throw ThemeWorkshop.Failure("ops 要是一个不为空的列表") }
            try w.edit(&d, ops: ops)
            return Reply(text: "已做完 \(ops.count) 步")
        },
        Tool(name: "import", about: "把本机的图片、动图或 .glb 模型放进主题。图片会换成像素贴图，超过 128×64 时缩小", options: [
            theme, Option(name: "file", about: "文件的完整路径。png、gif、webp、bmp、tiff 或 glb", required: true), Option(name: "name", about: "部件名，省略时用文件名"),
            Option(name: "part", about: "换掉已有贴图的画面时，写它的序号，从 0 数。省略时新建"), Option(name: "state", about: "只给这个贴图的某个状态换画面，写状态名，要和 part 一起给")]) { w, a in
            var d = try w.open(string(a, "theme"))
            let part = a["part"].flatMap { $0.string.flatMap { Int($0) } ?? $0.double.flatMap { Int(exactly: $0) } }
            guard part != nil || a["part"] == nil else { throw ThemeWorkshop.Failure("part 要是一个整数") }
            return Reply(text: try w.importFile(&d, string(a, "file"), name: a["name"]?.string, part: part, state: a["state"]?.string))
        },
        Tool(name: "set", about: "改不在场景里的参数，如字号、间距，以及候选文字、序号、注释、AI 标记、箭头各自的颜色、字体、填充、描边、发光、投影和偏移", options: [
            theme, Option(name: "values", about: "例：{\"fontSize\":18,\"highlightTextGlowSize\":4}。值为 null 即恢复默认。见 guide settings", kind: .object, required: true)]) { w, a in
            var d = try w.open(string(a, "theme"))
            guard let values = a["values"]?.fields, !values.isEmpty else { throw ThemeWorkshop.Failure("values 要是一个不为空的对象") }
            let notes = try w.set(&d, values)
            return Reply(text: (["已改 \(values.count) 项"] + notes).joined(separator: "\n"))
        },
        Tool(name: "preview", about: "画出来看，附带尺寸和文字对比度", options: [
            theme, Option(name: "view", about: "sheet 全部（默认），still 静止，switch 换选过程，idle 不操作时的动画，states 状态机的每个状态，detail 放大看细节", choices: ThemePreview.View.allCases.map(\.rawValue)),
            words, background]) { w, a in
            let d = try w.open(string(a, "theme"))
            guard let view = ThemePreview.View(rawValue: a["view"]?.string ?? "sheet") else { throw ThemeWorkshop.Failure("没有这种 view") }
            let shot = try ThemePreview(d).picture(view, words: try list(a) ?? ThemePreview.words, background: try color(a))
            guard let png = ThemePreview.png(shot.image) else { throw ThemeWorkshop.Failure("图存不下来") }
            let file = try output(d, "\(view.rawValue).png")
            try png.write(to: file, options: .atomic)
            return Reply(text: (["图在 \(file.path)"] + shot.notes).joined(separator: "\n"), image: png)
        },
        Tool(name: "animate", about: "导出动画给人看：候选轮流选中，每秒 50 帧。场景里有来回动的东西时录满一个来回，首尾接得上", options: [
            theme, Option(name: "format", about: "gif（默认）到处能看，apng 颜色更准、文件更大，mp4 是视频", choices: ["gif", "apng", "mp4"]), words, background]) { w, a in
            let d = try w.open(string(a, "theme")), format = a["format"]?.string ?? "gif"
            guard ["gif", "apng", "mp4"].contains(format) else { throw ThemeWorkshop.Failure("format 只能是 gif、apng 或 mp4") }
            let file = try output(d, "animation." + (format == "apng" ? "png" : format))
            try ThemePreview(d).animate(to: file, words: try list(a) ?? ThemePreview.showWords, background: try color(a))
            return Reply(text: "动画在 \(file.path)")
        },
        Tool(name: "save", about: "存进“我的主题”。同一个主题再存时更新上次那张卡片。用户改过、改了名或正在用的卡片不动，另存一张。不替用户换上。用户满意后再存", options: [
            theme, Option(name: "name", about: "卡片名，省略时用主题名"), Option(name: "author", about: "作者")]) { w, a in
            let d = try w.open(string(a, "theme")), name = (a["name"]?.string ?? d.name).trimmingCharacters(in: .whitespacesAndNewlines)
            guard !name.isEmpty else { throw ThemeWorkshop.Failure("卡片名不能为空") }
            let saved = try w.save(d, name: name, author: a["author"]?.string ?? "")
            return Reply(text: "\(saved.updated ? "已更新“我的主题”里的卡片" : "已存进“我的主题”")：\(name)。切回 Suzu 设置的画廊就能看到")
        },
    ]

    private static func string(_ a: SceneJSON, _ key: String) throws -> String {
        guard let s = a[key]?.string, !s.isEmpty else { throw ThemeWorkshop.Failure("缺少 \(key)") }
        return s
    }
    private static func list(_ a: SceneJSON) throws -> [String]? {
        guard let v = a["words"], v != .null else { return nil }
        let words = v.items.compactMap(\.string).filter { !$0.isEmpty }
        guard (1...9).contains(words.count), words.allSatisfy({ $0.count <= 40 }) else { throw ThemeWorkshop.Failure("words 要 1 到 9 个，每个不超过 40 个字") }
        return words
    }
    private static func color(_ a: SceneJSON) throws -> NSColor? {
        guard let s = a["background"]?.string else { return nil }
        guard let hex = SceneHex.opaque(s) else { throw ThemeWorkshop.Failure("background 要写成 #RRGGBB") }
        return AppearanceSettings.nsColor(hex: hex, fallback: .black)
    }
    private static func output(_ d: ThemeWorkshop.Draft, _ name: String) throws -> URL {
        let dir = d.folder.appendingPathComponent("preview", isDirectory: true)
        try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        return dir.appendingPathComponent(name)
    }

    static func call(_ name: String, _ args: SceneJSON, in w: ThemeWorkshop) throws -> Reply {
        guard let tool = tools.first(where: { $0.name == name }) else { throw ThemeWorkshop.Failure("没有 \(name) 这个命令") }
        for f in args.fields {
            guard let o = tool.options.first(where: { $0.name == f.key }) else { throw ThemeWorkshop.Failure("\(name) 没有 \(f.key) 这个参数，可用：\(tool.options.map(\.name).joined(separator: "、"))") }
            guard o.choices.isEmpty || f.value.string.map(o.choices.contains) == true else { throw ThemeWorkshop.Failure("\(f.key) 只能是 \(o.choices.joined(separator: "、"))") }
        }
        return try tool.run(w, args)
    }

    // MARK: 命令行

    /// SuzuSettings theme <命令> [--参数 值]…。列表和对象写成 JSON，值以 @ 开头时从文件读，@- 从标准输入读
    static func main(_ words: [String]) -> Int32 {
        var words = words, dir = AppearanceSettings.defaultUserDataDir
        if let i = words.firstIndex(of: "--data"), i + 1 < words.count {
            dir = URL(fileURLWithPath: words[i + 1], isDirectory: true)
            words.removeSubrange(i...i + 1)
        }
        let shop = ThemeWorkshop(userDataDir: dir)
        guard let name = words.first, name != "help", name != "--help" else { print(usage); return 0 }
        if name == "mcp" { return ThemeService(mcp: ThemeMCP(shop: shop)).run() }
        do {
            guard let tool = tools.first(where: { $0.name == name }) else { throw ThemeWorkshop.Failure("没有 \(name) 这个命令\n\n\(usage)") }
            var args = SceneJSON.object([]), rest = words.dropFirst()
            while let flag = rest.popFirst() {
                guard flag.hasPrefix("--"), let raw = rest.popFirst() else { throw ThemeWorkshop.Failure("参数要写成 --名称 值：\(flag)") }
                let key = String(flag.dropFirst(2))
                let text = raw.hasPrefix("@") ? try read(String(raw.dropFirst())) : raw
                if let o = tool.options.first(where: { $0.name == key }), o.kind != .string {
                    guard let v = SceneJSON.parse(text) else { throw ThemeWorkshop.Failure("\(flag) 不是有效的 JSON") }
                    args[key] = v
                } else { args[key] = .string(text) }
            }
            print(try call(name, args, in: shop).text)
            return 0
        } catch {
            FileHandle.standardError.write(Data((error.localizedDescription + "\n").utf8))
            return 1
        }
    }

    private static func read(_ path: String) throws -> String {
        let data = path == "-" ? FileHandle.standardInput.readDataToEndOfFile() : try Data(contentsOf: URL(fileURLWithPath: path))
        return String(decoding: data, as: UTF8.self)
    }

    static var usage: String {
        "给 AI 和脚本用的主题工具。说明见 guide --topic features\n\n" + tools.map { t in
            "\(t.name)  \(t.about)" + t.options.map { "\n    --\($0.name)\($0.required ? "" : "（可省略）")  \($0.about)" }.joined()
        }.joined(separator: "\n") + "\nmcp  作为 MCP 服务运行，用标准输入输出通信\n\n列表和对象写成 JSON。值写成 @文件 时从文件读，@- 从标准输入读"
    }
}

/// MCP 服务，标准输入输出，一行一条 JSON-RPC
struct ThemeMCP {
    let shop: ThemeWorkshop
    private static let versions = ["2025-06-18", "2025-03-26", "2024-11-05"]

    /// 通知不用回，返回 nil
    func reply(to line: String) -> SceneJSON? {
        func fail(_ id: SceneJSON, _ code: Double, _ text: String) -> SceneJSON {
            .fields(["jsonrpc": .string("2.0"), "id": id, "error": .fields(["code": .number(code), "message": .string(text)])])
        }
        guard let m = SceneJSON.parse(line) else { return fail(.null, -32700, "Parse error") }
        guard let method = m["method"]?.string else { return m["id"].map { fail($0, -32600, "Invalid Request") } }
        guard let id = m["id"] else { return nil }
        let p = m["params"] ?? .object([]), result: SceneJSON
        switch method {
        case "initialize":
            let asked = p["protocolVersion"]?.string ?? ""
            result = .fields(["protocolVersion": .string(Self.versions.contains(asked) ? asked : Self.versions[0]), "capabilities": .fields(["tools": .fields(["listChanged": .bool(true)])]),
                              "serverInfo": .fields(["name": .string("suzu-theme"), "version": .string(Bundle.main.infoDictionary?["CFBundleShortVersionString"] as? String ?? "0")]),
                              "instructions": .string("为 Suzu 输入法的候选框做主题。guide 的 features 说明有哪些东西能用，format 说明场景文件怎么写。new 新建，write 或 edit 修改，preview 看效果，用户满意后再 save。题材和风格由你和用户决定。")])
        case "ping": result = .object([])
        case "tools/list": result = .fields(["tools": .array(ThemeCommand.tools.map(Self.describe))])
        case "tools/call":
            guard let name = p["name"]?.string else { return fail(id, -32602, "Missing tool name") }
            do {
                guard ThemeAccess.allowed(in: shop.userDataDir) else {
                    throw ThemeWorkshop.Failure("用户没有打开 MCP 服务。请用户在 Suzu 设置的“方寸绘境”右上角点“MCP”，打开“启用 MCP 服务”，然后重试。不用重新添加，也不用新开对话")
                }
                let r = try ThemeCommand.call(name, p["arguments"] ?? .object([]), in: shop)
                let image = r.image.map { [SceneJSON.fields(["type": .string("image"), "data": .string($0.base64EncodedString()), "mimeType": .string("image/png")])] } ?? []
                result = .fields(["content": .array([.fields(["type": .string("text"), "text": .string(r.text)])] + image)])
            } catch {
                result = .fields(["content": .array([.fields(["type": .string("text"), "text": .string(error.localizedDescription)])]), "isError": .bool(true)])
            }
        default: return fail(id, -32601, "Method not found")
        }
        return .fields(["jsonrpc": .string("2.0"), "id": id, "result": result])
    }

    private static func describe(_ t: ThemeCommand.Tool) -> SceneJSON {
        let props = t.options.map { o -> SceneJSON.Field in
            var v = SceneJSON.fields(["type": .string(o.kind.rawValue), "description": .string(o.about)])
            if o.kind == .array { v["items"] = .fields(["type": .string(o.name == "ops" ? "object" : "string")]) }
            if !o.choices.isEmpty { v["enum"] = .array(o.choices.map(SceneJSON.string)) }
            return .init(key: o.name, value: v)
        }
        return .fields(["name": .string(t.name), "description": .string(t.about),
                        "inputSchema": .fields(["type": .string("object"), "properties": .object(props),
                                                "required": .array(t.options.filter(\.required).map { .string($0.name) }), "additionalProperties": .bool(false)])])
    }
}
