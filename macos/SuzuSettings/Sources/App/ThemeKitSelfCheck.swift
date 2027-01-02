import AVFoundation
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
        // 总开关默认关：能看到工具但用不了，拨动后同一个服务立即生效
        let blocked = try call("new", ["theme": .string("不该有")])
        try check(blocked.failed && blocked.text.contains("启用 MCP 服务") && !FileManager.default.fileExists(atPath: data.appendingPathComponent("theme-drafts").path), "默认要关闭")
        try ThemeAccess.allow(true, in: data)
        try check(!call("list", [:]).failed, "打开后能用")
        try ThemeAccess.allow(false, in: data)
        try check(call("list", [:]).failed, "关闭后不能用")
        try ThemeAccess.allow(true, in: data)
        for topic in ["features", "format", "edit", "settings"] {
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
        let own = try call("set", ["theme": name, "values": .fields(["highlightLabelColorHex": .string("#112233"), "highlightLabelGlowStrength": .number(0), "pagerGlowColorHex": .string("#FFAA00")])])
        let shown = try call("show", theme).text
        try check(!own.failed && ["highlightLabelColorHex", "highlightLabelGlowStrength：0", "pagerGlowColorHex"].allSatisfy(shown.contains), "每种文字都能单独设")
        try check(!call("edit", ["theme": name, "ops": .array([SceneJSON.parse("{\"op\":\"effect\",\"slot\":\"panel\",\"name\":\"texture\",\"on\":true}")!])]).failed, "加效果")
        try imports(data, call)
        // 先改文字颜色、再写底板颜色，底板要跟着换，改过的文字颜色留着
        let dark = SceneJSON.parse("{\"op\":\"material.color\",\"slot\":\"panel\",\"color\":\"#101418\"}")!
        _ = try call("set", ["theme": .string("自检"), "values": .fields(["textColorHex": .string("#C0D0E0")])])
        try check(!call("edit", ["theme": name, "ops": .array([dark])]).failed, "改底板颜色")
        let mixed = try ThemeWorkshop(userDataDir: data).open("自检").settings
        try check(mixed.panelBackgroundHex.hasPrefix("#101418") && mixed.textColorHex == "#C0D0E0", "底板颜色 \(mixed.panelBackgroundHex)")
        try check(!call("list", [:]).text.contains("自检"), "草稿不列给别的对话")
        let drafts = try call("list", ["scope": .string("drafts")])
        try check(SceneJSON.parse(drafts.text)?.items.contains(name) == true, "指定 drafts 才列出草稿")
        let fonts = try call("guide", ["topic": .string("settings"), "filter": .string("FONTSIZE")])
        try check(fonts.text.contains("fontSize：") && !fonts.text.contains("sceneSpeed："), "筛选外观参数")
        try check(call("guide", ["topic": .string("format"), "filter": .string("x")]).failed, "筛选仅用于 settings")
        try check(call("preview", ["theme": name, "view": .string("switch"), "words": .array([name])]).failed, "单个候选无法换选")
        try check(call("preview", ["theme": name, "view": .string("states")]).failed, "无状态机时不返回空白图")
        let copy = SceneJSON.string("草稿副本")
        try check(call("new", ["theme": copy, "from": name, "fromDraft": name]).failed, "不能同时指定两个来源")
        try check(!call("new", ["theme": copy, "fromDraft": name]).failed && call("show", ["theme": copy]).text.contains("#C0D0E0"), "复制外观参数")
        let original = try call("show", theme).text
        for (topic, tool, key) in [("format", "write", "scene"), ("edit", "edit", "ops")] {
            let guide = try call("guide", ["topic": .string(topic)]).text
            guard let sample = guide.components(separatedBy: "```json\n").dropFirst().first?.components(separatedBy: "```").first,
                  let json = SceneJSON.parse(sample) else { throw Failure(errorDescription: "缺少示例 \(topic)") }
            let result = try call(tool, ["theme": copy, key: json])
            try check(!result.failed, result.text)
        }
        try check(call("show", theme).text == original, "副本修改不影响原草稿")
        let editedCopy = try call("show", ["theme": copy]).text
        func stepHistory(_ action: String, _ steps: Double = 1) throws -> Bool {
            try !call("history", ["theme": copy, "action": .string(action), "steps": .number(steps)]).failed
        }
        let log = try call("history", ["theme": copy]).text
        try check(log.contains("可撤销 2 步") && log.contains("1. edit effect、slot.glass"), "副本不继承历史，整批操作算一步")
        try check(!stepHistory("undo", 3) && stepHistory("undo", 2), "撤销范围和连续撤销")
        try check(call("show", ["theme": copy]).text.contains("#C0D0E0"), "恢复原配色")
        try check(call("write", ["theme": copy, "scene": .object([])]).failed, "失败操作不清除重做")
        try check(stepHistory("redo", 2) && call("show", ["theme": copy]).text == editedCopy, "连续重做")
        try check(stepHistory("undo"), "撤销一步")
        try check(!call("set", ["theme": copy, "values": .fields(["fontSize": .number(19)])]).failed &&
                  !stepHistory("redo"), "新修改清除重做")
        try check(stepHistory("undo") && call("show", ["theme": copy]).text.contains("fontSize：24"), "撤销字号修改")
        for invalid in ["[]", "[0,0]", "[50,20]", "[-1]", "[1.5]", "[10001]", "[0,1,2,3,4,5,6,7,8]"] {
            try check(call("preview", ["theme": copy, "view": .string("switch"), "timesMs": SceneJSON.parse(invalid)!]).failed, "无效时间点 \(invalid)")
        }
        let marks = SceneJSON.array([.number(0), .number(85), .number(240)])
        try check(call("preview", ["theme": copy, "timesMs": marks]).failed, "综合预览不接受时间点")
        try check(call("preview", ["theme": copy, "view": .string("switch"), "timesMs": marks]).image != nil, "自定义换选时间点")
        try check(call("preview", ["theme": copy, "view": .string("event")]).failed, "缺少事件")
        try check(call("preview", ["theme": copy, "event": .string("other")]).failed, "未知事件")
        try check(call("preview", ["theme": copy, "view": .string("idle"), "event": .string("type")]).failed, "待机不能触发事件")
        let burst = SceneJSON.parse(#"[{"op":"part.add","kind":6,"preset":"sparks"},{"op":"part.put","part":[6,0],"path":["burst","appear"],"value":24}]"#)!
        try check(!call("edit", ["theme": copy, "ops": burst]).failed, "仅在事件发生时喷发")
        for event in ["appear", "type", "select", "page"] {
            let preview = try call("preview", ["theme": copy, "event": .string(event), "timesMs": marks])
            try check(preview.image != nil && preview.text.contains("event-\(event).png"), "预览\(event)")
            let disable = SceneJSON.parse(#"[{"op":"part.put","part":[6,0],"path":["burst","\#(event)"],"value":0}]"#)!
            try check(!call("edit", ["theme": copy, "ops": disable]).failed, "关闭\(event)")
            let quiet = try call("preview", ["theme": copy, "view": .string("event"), "event": .string(event), "timesMs": marks])
            try check(quiet.image != nil && quiet.image != preview.image, "\(event) 触发粒子")
        }
        try check(!call("edit", ["theme": copy, "ops": SceneJSON.parse(#"[{"op":"part.delete","part":[6,0]}]"#)!]).failed, "移除喷发粒子")
        let motion = SceneJSON.parse(#"[{"op":"part.add_model","file":"crystal.glb","name":"test"},{"op":"part.set","part":[2,0],"key":"spin","value":[0,90,0]}]"#)!
        try check(!call("edit", ["theme": copy, "ops": motion]).failed, "添加旋转模型")
        try check(call("preview", ["theme": copy, "view": .string("idle"), "timesMs": marks]).image != nil, "自定义待机时间点")
        for step in [#"{"op":"part.add","kind":6,"preset":"snow"}"#, #"{"op":"part.put","part":[6,0],"path":["burst","type"],"value":20}"#, #"{"op":"part.preset","part":[6,0],"preset":"sparks"}"#] {
            try check(!call("edit", ["theme": copy, "ops": .array([SceneJSON.parse(step)!])]).failed, "粒子 \(step)")
        }
        try check(call("edit", ["theme": copy, "ops": .array([SceneJSON.parse(#"{"op":"part.put","part":[6,0],"path":["rate"],"value":999}"#)!])]).failed, "粒子数量超出范围")
        try check(call("preview", ["theme": copy, "view": .string("switch"), "timesMs": marks]).image != nil, "粒子的换选画面")
        try check(!call("edit", ["theme": copy, "ops": .array([SceneJSON.parse(#"{"op":"part.delete","part":[6,0]}"#)!])]).failed, "删除粒子")
        try check(!call("edit", ["theme": name, "ops": .array([SceneJSON.parse("{\"op\":\"effect\",\"slot\":\"panel\",\"name\":\"texture\",\"on\":false}")!])]).failed, "移除效果")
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
        try check(!call("animate", ["theme": name, "format": .string("mp4"), "words": .array([.string("一"), .string("二")])]).failed, "视频")
        let film = AVURLAsset(url: data.appendingPathComponent("theme-drafts/自检/preview/animation.mp4")), done = DispatchSemaphore(value: 0)
        nonisolated(unsafe) var seen: (seconds: Double, size: CGSize)?
        Task.detached {
            if let track = try? await film.loadTracks(withMediaType: .video).first, let (range, size) = try? await track.load(.timeRange, .naturalSize) { seen = (range.duration.seconds, size) }
            done.signal()
        }
        done.wait()
        try check(seen.map { abs($0.seconds - 1.6) < 0.01 && Int($0.size.width) % 2 == 0 && Int($0.size.height) % 2 == 0 } == true, "视频时长和尺寸 \(String(describing: seen))")

        // 新加的光影走同一条路：说明里有，单步操作能加，对比度不受折弯影响
        for (topic, words) in [("format", ["environment", "contact", "slots.*.glass", "react", "refract"]), ("edit", ["slot.glass", "environment_color", "refract"]), ("features", ["environment", "contact", "glass", "react", "refract"])] {
            let guide = try call("guide", ["topic": .string(topic)]).text
            for w in words { try check(guide.contains(w), "说明 \(topic) 里没有 \(w)") }
        }
        func ops(_ json: String) throws { let r = try call("edit", ["theme": .string("光影"), "ops": SceneJSON.parse(json)!]); try check(!r.failed, r.text) }
        func contrast() throws -> [String] { try call("preview", ["theme": .string("光影"), "view": .string("still")]).text.split(separator: "\n").filter { $0.contains("对比度：") }.map(String.init) }
        try check(!call("new", ["theme": .string("光影")]).failed, "新建光影")
        try ops(#"[{"op":"environment","key":"intensity","value":1},{"op":"contact","value":0.6},{"op":"effect","slot":"selected","name":"glass","on":true},{"op":"slot.glass","slot":"selected","key":"thickness","value":14},{"op":"slot.glass","slot":"selected","key":"bend","value":0}]"#)
        let straight = try contrast()
        try ops(#"[{"op":"slot.glass","slot":"selected","key":"bend","value":1}]"#)
        try check(straight.count == 2 && contrast() == straight, "折弯不该改变对比度")
        // 标记和底板一个颜色时要点名说出来，文字清楚也不能盖过去
        try check(straight.allSatisfy { $0.contains("序号") && !$0.contains("看不清") }, "默认的标记看得清：\(straight)")
        try check(!call("set", ["theme": .string("光影"), "values": .fields(["highlightMarkerColorHex": .string("#E0EEFF")])]).failed, "改标记颜色")
        try check(contrast().allSatisfy { $0.contains("选中的AI 标记看不清") }, "看不清的标记要点名")
        // 有随换选转动的模型时，多画几张停稳的样子
        func tall() throws -> Int {
            let data = try call("preview", ["theme": .string("光影"), "view": .string("switch")]).image
            return data.flatMap { NSBitmapImageRep(data: $0)?.pixelsHigh } ?? 0
        }
        try ops(#"[{"op":"part.add_model","file":"crystal.glb","name":"m"}]"#)
        let still = try tall()
        try ops(#"[{"op":"part.set","part":[2,0],"key":"react","value":90}]"#)
        try check(still > 0 && tall() > still * 3 / 2, "停稳的画面")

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
        try check(AppearanceSettings.load(from: shop.library().first { $0.name == "成品" }!.folder).sceneCustomColors == shop.open("照着改").settings.sceneCustomColors, "改过的配色要一起带来")
        try MainActor.assumeIsolated { try appears(data, shop) }
        try MainActor.assumeIsolated { try connect(data) }
    }

    /// 设置程序开着时，外面存进来的主题要自己出现，更新和删除也一样
    /// 导入图片、模型，给状态换画面
    private static func imports(_ data: URL, _ call: (String, KeyValuePairs<String, SceneJSON>) throws -> (text: String, failed: Bool, image: Data?)) throws {
        func check(_ ok: Bool, _ what: String) throws { if !ok { throw Failure(errorDescription: "主题工具：\(what)") } }
        let name = SceneJSON.string("导入"), png = data.appendingPathComponent("方块.png")
        let ctx = CGContext(data: nil, width: 6, height: 4, bitsPerComponent: 8, bytesPerRow: 0, space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
        ctx.setFillColor(CGColor(srgbRed: 1, green: 0, blue: 0, alpha: 1))
        ctx.fill(CGRect(x: 0, y: 0, width: 6, height: 4))
        try NSBitmapImageRep(cgImage: ctx.makeImage()!).representation(using: .png, properties: [:])!.write(to: png)
        let file = SceneJSON.string(png.path)
        _ = try call("new", ["theme": name])
        let first = try call("import", ["theme": name, "file": file])
        try check(!first.failed && first.text.contains("[5, 0]") && call("show", ["theme": name]).text.contains("方块"), "导入贴图：\(first.text)")
        let table = SceneJSON.parse(#"[{"op":"part.put","part":[5,0],"path":["states"],"value":[{"name":"待机"},{"name":"跳跃"}]}]"#)!
        try check(!call("edit", ["theme": name, "ops": table]).failed, "写状态")
        try check(call("import", ["theme": name, "file": file, "part": .string("0")]).failed, "有状态机时要说明换哪个状态")
        let given = try call("import", ["theme": name, "file": file, "part": .string("0"), "state": .string("跳跃")])
        let draft = try ThemeWorkshop(userDataDir: data).open("导入"), p = ScenePartID(kind: .sprite, index: 0)
        try check(!given.failed && draft.scene.prop(p, ["states", "1", "frames"])?.items.compactMap(\.double) == [1] && draft.scene.prop(p, ["states", "0", "frames"])?.items.compactMap(\.double) == [0], "给状态换画面：\(given.text)")
        try check(call("import", ["theme": name, "file": file, "part": .string("0"), "state": .string("没有")]).failed, "没有的状态要拒绝")
        try check(call("import", ["theme": name, "file": .string("/没有/这个.png")]).failed, "没有的文件要拒绝")
        guard let glb = SceneFiles.find("crystal.glb", in: [SceneFiles.bundled].compactMap { $0 }) else { throw Failure(errorDescription: "没有自带的模型") }
        let model = try call("import", ["theme": name, "file": .string(glb.path), "name": .string("晶体")])
        try check(!model.failed && model.text.contains("[2, 0]"), "导入模型：\(model.text)")
        let imported = try call("show", ["theme": name]).text
        try check(!call("history", ["theme": name, "action": .string("undo")]).failed &&
                  !call("show", ["theme": name]).text.contains("晶体"), "撤销导入模型")
        try check(!call("history", ["theme": name, "action": .string("redo")]).failed &&
                  call("show", ["theme": name]).text == imported, "重做导入模型")
        let clear = try SceneSelfCheck.clearModel(in: data)
        let glassy = try call("import", ["theme": .string("透光"), "file": .string(clear.path)])
        try check(glassy.failed, "没有这份草稿时不能导入")
        _ = try call("new", ["theme": .string("透光")])
        let seen = try call("import", ["theme": .string("透光"), "file": .string(clear.path)])
        try check(!seen.failed && seen.text.contains("refract") && call("show", ["theme": .string("透光")]).text.contains("refract"), "导入透光的模型：\(seen.text)")
        let wall = SceneJSON.string(try SceneSelfCheck.texturedModel(in: data).path), stone = SceneJSON.string("石墙")
        _ = try call("new", ["theme": stone])
        let laid = try call("import", ["theme": stone, "file": wall, "slot": .string("panel")]), stood = try call("import", ["theme": stone, "file": wall])
        let built = try call("show", ["theme": stone]).text
        try check(!laid.failed && !stood.failed && stood.text.contains("贴图") && built.components(separatedBy: "\"texture\"").count == 3, "导入贴图到底板和模型：\(laid.text)\(stood.text)")
        try check(call("import", ["theme": stone, "file": .string(glb.path), "slot": .string("panel")]).text.contains("没有贴图") && call("import", ["theme": stone, "file": file, "slot": .string("panel")]).failed, "没有贴图的文件铺不了底板")
        let copy = SceneJSON.string("素材副本")
        try check(!call("new", ["theme": copy, "fromDraft": name]).failed, "复制带模型的草稿")
        let layers = try call("show", ["theme": copy, "view": .string("layers")])
        let index = SceneJSON.parse(layers.text)
        try check(index?["layers"]?.items.count == 3 && index?["parts"]?.items.count == 2, "图层包含候选框和两个部件")
        let move = SceneJSON.parse(#"[{"op":"part.place","part":[5,0],"row":0}]"#)!
        try check(!call("edit", ["theme": copy, "ops": move]).failed, "移动图层")
        let moved = try call("show", ["theme": copy, "view": .string("layers")])
        try check(SceneJSON.parse(moved.text)?["layers"]?.items.first?.items.compactMap(\.double) == [5, 0], "贴图移到最前方")
    }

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
    @MainActor private static func connect(_ dir: URL) throws {
        func check(_ ok: Bool, _ what: String) throws { if !ok { throw Failure(errorDescription: "MCP：\(what)") } }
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
        let pack = try c.claudePackage(in: dir, version: "3.3.0"), unzip = Process(), out = dir.appendingPathComponent("unpacked")
        unzip.executableURL = URL(fileURLWithPath: "/usr/bin/unzip")
        unzip.arguments = ["-q", pack.path, "-d", out.path]
        try unzip.run()
        unzip.waitUntilExit()
        let manifest = SceneJSON.parse(String(decoding: try Data(contentsOf: out.appendingPathComponent("manifest.json")), as: UTF8.self))
        try check(manifest?["display_name"]?.string == "方寸绘境" && manifest?["tools"]?.items.count == ThemeCommand.tools.count, "Claude 安装包的介绍")
        try check(NSImage(contentsOf: out.appendingPathComponent("icon.png"))?.isValid == true, "Claude 安装包的图标")

        // 用真的 Codex 命令行，写进隔离的目录；没装就跳过
        guard let tool = c.codexTool, fm.isExecutableFile(atPath: tool.path) else { return }
        let toml = dir.appendingPathComponent(".codex/config.toml"), mine = "# 我的\nmodel = \"x\"\n"
        try check(c.codexState() == .absent, "Codex 没有配置时")
        try fm.createDirectory(at: toml.deletingLastPathComponent(), withIntermediateDirectories: true)
        try Data(mine.utf8).write(to: toml)
        for _ in 0..<2 { try c.setCodex(true) }
        let text = String(decoding: try Data(contentsOf: toml), as: UTF8.self)
        try check(c.codexState() == .added && text.components(separatedBy: AIConnect.serverName).count == 2 && text.hasPrefix(mine), "Codex 重复添加只有一条")
        try c.setCodex(false)
        try check(c.codexState() == .absent && String(decoding: try Data(contentsOf: toml), as: UTF8.self).hasPrefix(mine), "Codex 移除")
    }
}
