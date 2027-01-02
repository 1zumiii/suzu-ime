import AppKit

/// 主题工具：一张表，命令行（SuzuSettings theme …）和 MCP（SuzuSettings theme mcp）共用
struct ThemeCommand {
    struct Reply { var text: String; var image: Data? }
    struct Option: Sendable {
        enum Kind: String, Sendable { case string, array, object, integer }
        let name: String, about: String
        var kind = Kind.string
        var required = false
        var choices: [String] = []
    }
    struct Tool: Sendable { let name: String, about: String; let options: [Option]; let run: @Sendable (ThemeWorkshop, SceneJSON) throws -> Reply }

    private static let theme = Option(name: "theme", about: "草稿名", required: true)
    private static let words = Option(name: "words", about: "示例候选，1 至 9 个，每个最多 40 个字符。省略时使用默认示例", kind: .array)
    private static let background = Option(name: "background", about: "窗口颜色，#RRGGBB，省略时为深色")

    static let tools: [Tool] = [
        Tool(name: "guide", about: "查阅方寸绘境的渲染能力和配置说明", options: [
            Option(name: "topic", about: "features 渲染能力，format 场景格式与示例，edit 编辑操作，settings 外观参数及默认值", required: true,
                   choices: ["features", "format", "edit", "settings"]),
            Option(name: "filter", about: "仅用于 settings。按参数名筛选，忽略大小写，如 glow、font 或 highlightLabel")]) { _, a in
            Reply(text: try ThemeGuide.text(string(a, "topic"), filter: a["filter"]?.string))
        },
        Tool(name: "list", about: "查询可用资源或本机草稿", options: [
            Option(name: "scope", about: "默认 resources 列出本机已上架的场景主题和内置模型。仅在用户要求查找草稿时使用 drafts，会列出其他对话的草稿名", choices: ["resources", "drafts"])]) { w, a in
            if a["scope"]?.string == "drafts" {
                return Reply(text: SceneJSON.array(try w.draftNames().map(SceneJSON.string)).text(indented: false))
            }
            func line(_ a: [String]) -> String { a.isEmpty ? "无" : a.joined(separator: "、") }
            return Reply(text: "已上架的主题：\(line(w.library().filter { $0.scene && $0.published }.map(\.name)))\n3D 模型：\(line(w.models()))")
        },
        Tool(name: "new", about: "创建草稿。默认使用空白浅色主题，也可从已有主题或草稿复制", options: [
            Option(name: "theme", about: "新草稿名，最多 40 个字符，不能与已有草稿重名", required: true),
            Option(name: "from", about: "“我的主题”中的场景主题名或卡片 ID。与 fromDraft 互斥"),
            Option(name: "fromDraft", about: "复制指定草稿的场景、外观参数和引用的模型。副本独立保存")]) { w, a in
            let d = try w.create(string(a, "theme"), from: a["from"]?.string, fromDraft: a["fromDraft"]?.string)
            return Reply(text: "已新建“\(d.name)”。文件在 \(d.folder.path)\n\(d.scene.text)")
        },
        Tool(name: "show", about: "查看草稿的场景配置、外观参数或图层顺序", options: [
            theme, Option(name: "view", about: "默认 scene 返回完整场景和非默认参数。layers 返回图层顺序和部件编号，供 edit 使用", choices: ["scene", "layers"])]) { w, a in
            let d = try w.open(string(a, "theme"))
            if a["view"]?.string == "layers" {
                return Reply(text: SceneJSON.fields(["layers": d.scene.view["layers"] ?? .array([]),
                                                     "parts": d.scene.view["parts"] ?? .array([])]).text(indented: false))
            }
            return Reply(text: "\(d.scene.text)\n\n非默认外观参数（见 guide settings）：\n\(ThemeGuide.current(d.settings))")
        },
        Tool(name: "write", about: "替换草稿的完整场景。校验失败时返回错误，保留原场景", options: [
            theme, Option(name: "scene", about: "完整的场景 JSON，格式见 guide format", kind: .object, required: true)]) { w, a in
            var d = try w.open(string(a, "theme"))
            guard let scene = a["scene"] else { throw ThemeWorkshop.Failure("缺少 scene") }
            try w.replace(&d, with: scene.string ?? scene.text(indented: true))
            return Reply(text: "已写入，引擎检查通过")
        },
        Tool(name: "edit", about: "按顺序批量编辑场景。任一步骤失败，整批操作均不生效", options: [
            theme, Option(name: "ops", about: "操作列表，见 guide edit。例：[{\"op\":\"material.number\",\"slot\":\"panel\",\"key\":\"thickness\",\"value\":6}]", kind: .array, required: true)]) { w, a in
            var d = try w.open(string(a, "theme"))
            guard let ops = a["ops"]?.items, !ops.isEmpty else { throw ThemeWorkshop.Failure("ops 要是一个不为空的列表") }
            try w.edit(&d, ops: ops)
            return Reply(text: "已做完 \(ops.count) 步")
        },
        Tool(name: "import", about: "导入本机图片、动图或 .glb 模型。图片转为像素贴图，最大 128 × 64 像素。模型可带底色、法线、粗糙度和金属度贴图", options: [
            theme, Option(name: "file", about: "文件的完整路径。png、gif、webp、bmp、tiff 或 glb", required: true), Option(name: "name", about: "部件名，省略时用文件名"),
            Option(name: "part", about: "要替换的贴图索引，以字符串传入，从 0 开始。省略时新建贴图"), Option(name: "state", about: "指定要替换画面的状态名，须同时提供 part"),
            Option(name: "slot", about: "把 .glb 里的贴图铺到这块底板（如 panel），不新增模型")]) { w, a in
            var d = try w.open(string(a, "theme"))
            let part = a["part"].flatMap { $0.string.flatMap { Int($0) } ?? $0.double.flatMap { Int(exactly: $0) } }
            guard part != nil || a["part"] == nil else { throw ThemeWorkshop.Failure("part 要是一个整数") }
            return Reply(text: try w.importFile(&d, string(a, "file"), name: a["name"]?.string, part: part, state: a["state"]?.string, slot: a["slot"]?.string))
        },
        Tool(name: "set", about: "调整字号、间距和文字样式。候选文字、序号、注释、AI 标记和翻页箭头可分别设置", options: [
            theme, Option(name: "values", about: "例：{\"fontSize\":18,\"highlightTextGlowSize\":4}。值为 null 即恢复默认。见 guide settings", kind: .object, required: true)]) { w, a in
            var d = try w.open(string(a, "theme"))
            guard let values = a["values"]?.fields, !values.isEmpty else { throw ThemeWorkshop.Failure("values 要是一个不为空的对象") }
            let notes = try w.set(&d, values)
            return Reply(text: (["已改 \(values.count) 项"] + notes).joined(separator: "\n"))
        },
        Tool(name: "preview", about: "渲染预览图。sheet 和 still 同时报告尺寸和文字对比度", options: [
            theme, Option(name: "view", about: "sheet 综合预览（默认，不含逐状态预览），still 静态对照，switch 换选过程（至少两个候选），idle 待机动画，states 各状态，detail 局部放大，event 事件预览（需指定 event）", choices: ThemePreview.View.allCases.map(\.rawValue)),
            Option(name: "event", about: "触发一次 appear 弹出、type 打字、select 换选或 page 翻页。指定后可省略 view，候选保持不变", choices: ThemePreview.Event.allCases.map(\.rawValue)),
            words, background, Option(name: "timesMs", about: "用于 idle、switch 和 event。指定 1 至 8 个递增的整数毫秒数，范围 0 至 10000，如 [0,85,240]", kind: .array)]) { w, a in
            let d = try w.open(string(a, "theme"))
            let event = a["event"]?.string.flatMap(ThemePreview.Event.init(rawValue:))
            guard let view = ThemePreview.View(rawValue: a["view"]?.string ?? (event == nil ? "sheet" : "event")) else { throw ThemeWorkshop.Failure("没有这种 view") }
            let shot = try ThemePreview(d).picture(view, words: try list(a) ?? ThemePreview.words, background: try color(a), times: try times(a, view), event: event)
            guard let png = ThemePreview.png(shot.image) else { throw ThemeWorkshop.Failure("图存不下来") }
            let file = try output(d, (event.map { "event-\($0.rawValue)" } ?? view.rawValue) + ".png")
            try png.write(to: file, options: .atomic)
            return Reply(text: (["图在 \(file.path)"] + shot.notes).joined(separator: "\n"), image: png)
        },
        Tool(name: "animate", about: "导出动画预览，每秒 50 帧，依次选中各候选。多个动画周期可能无法同步循环", options: [
            theme, Option(name: "format", about: "gif（默认）、apng（保留更多颜色）或 mp4（视频）", choices: ["gif", "apng", "mp4"]), words, background]) { w, a in
            let d = try w.open(string(a, "theme")), format = a["format"]?.string ?? "gif"
            guard ["gif", "apng", "mp4"].contains(format) else { throw ThemeWorkshop.Failure("format 只能是 gif、apng 或 mp4") }
            let file = try output(d, "animation." + (format == "apng" ? "png" : format))
            try ThemePreview(d).animate(to: file, words: try list(a) ?? ThemePreview.showWords, background: try color(a))
            return Reply(text: "动画在 \(file.path)")
        },
        Tool(name: "save", about: "用户确认后，将草稿保存到“我的主题”，不会自动启用。再次保存会更新原卡片。如果用户已修改、重命名或正在使用原卡片，则另存为新卡片", options: [
            theme, Option(name: "name", about: "卡片名，默认为草稿名"), Option(name: "author", about: "作者")]) { w, a in
            let d = try w.open(string(a, "theme")), name = (a["name"]?.string ?? d.name).trimmingCharacters(in: .whitespacesAndNewlines)
            guard !name.isEmpty else { throw ThemeWorkshop.Failure("卡片名不能为空") }
            let saved = try w.save(d, name: name, author: a["author"]?.string ?? "")
            return Reply(text: "\(saved.updated ? "已更新“我的主题”里的卡片" : "已存进“我的主题”")：\(name)。切回 Suzu 设置的画廊就能看到")
        },
        Tool(name: "history", about: "查看草稿历史，撤销或重做最近 100 步修改。每次 write、edit、set 或 import 算一步。不会修改已保存的卡片", options: [
            theme, Option(name: "action", about: "list 查看历史（默认），undo 撤销，redo 重做。撤销后有新修改会清除重做记录", choices: ["list", "undo", "redo"]),
            Option(name: "steps", about: "撤销或重做的步数，1 至 100，默认为 1", kind: .integer)]) { w, a in
            let action = a["action"]?.string ?? "list"
            let steps = a["steps"]?.double.flatMap { Int(exactly: $0) }
            guard a["steps"] == nil || (action != "list" && (1...100).contains(steps ?? 0)) else {
                throw ThemeWorkshop.Failure("steps 仅用于 undo 和 redo，范围为 1 至 100 的整数")
            }
            return Reply(text: try w.history(string(a, "theme"), action: action, steps: steps ?? 1))
        },
    ]

    private static func times(_ args: SceneJSON, _ view: ThemePreview.View) throws -> [Int]? {
        guard let input = args["timesMs"] else { return nil }
        guard view == .idle || view == .switch || view == .event else { throw ThemeWorkshop.Failure("timesMs 仅用于 idle、switch 和 event") }
        let values = input.items.compactMap { $0.double.flatMap { Int(exactly: $0) } }
        guard (1...8).contains(input.items.count), values.count == input.items.count,
              values.allSatisfy({ (0...10000).contains($0) }), zip(values, values.dropFirst()).allSatisfy({ $0 < $1 }) else {
            throw ThemeWorkshop.Failure("timesMs 需要 1 至 8 个严格递增的整数，范围为 0 至 10000 毫秒")
        }
        return values
    }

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
        if ["write", "edit", "set", "import", "history"].contains(name) {
            let draft = try string(args, "theme")
            return try w.withDraftLock(draft) {
                if name == "history" { return try tool.run(w, args) }
                return try w.record(draft, operation: name, args: args) { try tool.run(w, args) }
            }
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
        "方寸绘境主题工具。运行 guide --topic features 查看渲染能力\n\n" + tools.map { t in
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
                              "instructions": .string("方寸绘境用于设计 Suzu 输入法的候选框主题。根据用户需求选择题材和风格。用 guide 查询渲染能力和配置格式。用 new 创建草稿，续改时先用 show 查看现有配置。write 替换完整场景，edit 局部编辑，set 调整外观参数，import 导入素材。用 history 查看、撤销或重做修改。用 preview 检查布局、文字对比度和指定时间点的动画，用 animate 展示动效。用户确认后再用 save 保存到“我的主题”，保存后不会自动启用。")])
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
            if o.kind == .array { v["items"] = .fields(["type": .string(o.name == "ops" ? "object" : o.name == "timesMs" ? "integer" : "string")]) }
            if !o.choices.isEmpty { v["enum"] = .array(o.choices.map(SceneJSON.string)) }
            return .init(key: o.name, value: v)
        }
        return .fields(["name": .string(t.name), "description": .string(t.about),
                        "inputSchema": .fields(["type": .string("object"), "properties": .object(props),
                                                "required": .array(t.options.filter(\.required).map { .string($0.name) }), "additionalProperties": .bool(false)])])
    }
}
