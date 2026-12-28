import AppKit
import ImageIO
import UniformTypeIdentifiers

/// ZIP 内只读配置引用的图片，以及自制场景（scenes/ 下的 .json 和模型）。文件名不作为解压路径，导入时统一分配本地名称。
enum ThemeArchive {
    enum Failure: LocalizedError {
        case invalid, tooLarge, missing, corrupt
        var errorDescription: String? {
            switch self {
            case .invalid: return String(localized: "请选择 Suzu 导出的主题包 ZIP 文件")
            case .tooLarge: return String(localized: "主题包或图片过大")
            case .missing: return String(localized: "找不到主题所需的图片")
            case .corrupt: return String(localized: "无法读取主题包中的图片")
            }
        }
    }

    static let limit = 64 * 1024 * 1024
    static let packageRecordDir = "package"

    /// 按画廊文件夹里另存的原样记录复原外观包，并附上签名。只在本地文件未被改动时调用
    static func exportOriginal(from dir: URL, to output: URL, signature: String?) throws {
        let pkg = dir.appendingPathComponent(packageRecordDir, isDirectory: true)
        let raw = try Data(contentsOf: pkg.appendingPathComponent("appearance.json"))
        guard let names = try JSONSerialization.jsonObject(with: Data(contentsOf: pkg.appendingPathComponent("names.json")))
                as? [String: String] else { throw Failure.invalid }
        try workspace { root in
            let skins = root.appendingPathComponent("skins", isDirectory: true)
            try FileManager.default.createDirectory(at: skins, withIntermediateDirectories: true)
            for (local, name) in names {
                guard name.utf8.count <= 180, name.first != ".", !name.contains(".."), !name.contains("/"),
                      let src = SkinImages.url(local, in: dir) else { throw Failure.invalid }
                try FileManager.default.copyItem(at: src, to: skins.appendingPathComponent(name))
            }
            try raw.write(to: root.appendingPathComponent("appearance.json"))
            var members = ["appearance.json", "skins"]
            if let id = (try? JSONDecoder().decode(AppearanceSettings.self, from: raw))?.sceneTheme,
               let scene = try PackagedScene.collect(id: id, in: dir) {
                try write(scene, in: root)
                members.append(SceneFiles.directoryName)
            }
            if let signature, !signature.isEmpty {
                try Data(signature.utf8).write(to: root.appendingPathComponent(ThemeVerification.signatureFileName))
                members.append(ThemeVerification.signatureFileName)
            }
            _ = try run("zip", ["-q", "-X", "-r", "theme.zip"] + members, in: root, limit: 4096)
            try Data(contentsOf: root.appendingPathComponent("theme.zip")).write(to: output, options: .atomic)
        }
    }

    /// 按包内路径写出场景和它的模型
    private static func write(_ scene: PackagedScene, in root: URL) throws {
        try FileManager.default.createDirectory(at: SceneFiles.directory(in: root), withIntermediateDirectories: true)
        for (path, data) in scene.files { try data.write(to: root.appendingPathComponent(path)) }
    }

    private static func run(_ tool: String, _ args: [String], in dir: URL, limit: Int) throws -> Data {
        let task = Process(), pipe = Pipe()
        task.executableURL = URL(fileURLWithPath: "/usr/bin/" + tool)
        task.currentDirectoryURL = dir
        task.environment = ["LC_ALL": "C"]
        task.arguments = args
        task.standardOutput = pipe
        task.standardError = FileHandle.nullDevice
        task.standardInput = FileHandle.nullDevice
        try task.run()
        defer {
            if task.isRunning { task.terminate(); task.waitUntilExit() }
        }
        var data = Data()
        while let chunk = try pipe.fileHandleForReading.read(upToCount: 65536), !chunk.isEmpty {
            guard data.count + chunk.count <= limit else {
                try? pipe.fileHandleForReading.close()
                throw Failure.tooLarge
            }
            data.append(chunk)
        }
        task.waitUntilExit()
        guard task.terminationStatus == 0 else { throw Failure.invalid }
        return data
    }

    private static func workspace<T>(_ body: (URL) throws -> T) throws -> T {
        let fm = FileManager.default
        let root = fm.temporaryDirectory.appendingPathComponent(UUID().uuidString, isDirectory: true)
        try fm.createDirectory(at: root, withIntermediateDirectories: false)
        defer { try? fm.removeItem(at: root) }
        return try body(root)
    }

    /// 两个方向共用同一份素材清单。禁止路径、通配符以及未知的分块键。
    private static func remap(_ source: AppearanceSettings, file: (String, String) throws -> String) throws -> AppearanceSettings {
        var s = source.clamped()
        s.otherBasicStyle = nil   // 另一套基础样式只属于本机
        func copy(_ name: String, _ role: String) throws -> String {
            guard !name.isEmpty else { return "" }
            guard name.utf8.count <= 180, name.first != ".", !name.contains(".."),
                  name.allSatisfy({ $0.isLetter || $0.isNumber || "-_.".contains($0) }) else { throw Failure.invalid }
            return try file(name, role)
        }
        s.backgroundImage = try copy(s.backgroundImage, "01-background")
        s.backgroundSource = try copy(s.backgroundSource, "01-background-original")
        s.widgetImage = try copy(s.widgetImage, "02-widget")
        s.widgetSource = try copy(s.widgetSource, "02-widget-original")
        s.frameImage = try copy(s.frameImage, "03-frame")
        s.frameSource = try copy(s.frameSource, "03-frame-original")
        for key in Set(s.framePieces.keys).union(s.framePieceSources.keys) {
            guard FramePiece(rawValue: key) != nil else { throw Failure.invalid }
            if let name = s.framePieces[key] { s.framePieces[key] = try copy(name, "03-" + key) }
            if let name = s.framePieceSources[key] { s.framePieceSources[key] = try copy(name, "03-" + key + "-original") }
        }
        for (key, name) in s.fillImages { s.nodeStyles?[key] = .text(try copy(name, fillRole(key))) }
        return s
    }

    /// highlightTextFillImage 对应 04-highlight-text，与 Windows 相同
    private static func fillRole(_ key: String) -> String {
        "04-" + key.dropLast("FillImage".count).map { $0.isUppercase ? "-" + $0.lowercased() : String($0) }.joined()
    }

    private static func imageExtension(_ data: Data, original: Bool) throws -> String {
        guard let src = CGImageSourceCreateWithData(data as CFData, nil),
              let type = CGImageSourceGetType(src), let uti = UTType(type as String),
              uti.conforms(to: .image), !uti.conforms(to: .svg),
              let ext = uti.preferredFilenameExtension, CGImageSourceGetCount(src) > 0 else { throw Failure.corrupt }
        let count = min(SkinImages.maxFrames, CGImageSourceGetCount(src))
        var pixels = 0
        for i in 0..<count {
            guard let props = CGImageSourceCopyPropertiesAtIndex(src, i, nil) as? [CFString: Any],
                  let w = props[kCGImagePropertyPixelWidth] as? Int,
                  let h = props[kCGImagePropertyPixelHeight] as? Int,
                  (1...16384).contains(w), (1...16384).contains(h) else { throw Failure.corrupt }
            pixels += w * h
            guard pixels <= SkinImport.maxTotalPixels else { throw Failure.tooLarge }
            if !original && CGImageSourceCreateImageAtIndex(src, i, nil) == nil { throw Failure.corrupt }
        }
        return ext
    }

    /// 把外观引用的图片克隆到 target 的 skins/ 下（按角色加新 ID 命名），返回改好文件名的设置。失败时删掉已复制的文件
    static func cloneImages(_ settings: AppearanceSettings, from dir: URL, into target: URL) throws -> AppearanceSettings {
        let fm = FileManager.default
        let skins = SkinImages.directory(in: target)
        try fm.createDirectory(at: skins, withIntermediateDirectories: true)
        let id = UUID().uuidString.lowercased()
        var created: [URL] = []
        do {
            let result = try remap(settings) { name, role in
                guard let src = SkinImages.url(name, in: dir),
                      (try? src.resourceValues(forKeys: [.isRegularFileKey]).isRegularFile) == true else { throw Failure.missing }
                let local = role + "-" + id + "." + (name as NSString).pathExtension.lowercased()
                let dst = skins.appendingPathComponent(local)
                try fm.copyItem(at: src, to: dst)
                created.append(dst)
                return local
            }
            // 像素挂件旁边的 SVG 跟着复制
            let svg = (settings.widgetImage as NSString).deletingPathExtension + ".svg"
            if !settings.widgetImage.isEmpty, let src = SkinImages.url(svg, in: dir), fm.fileExists(atPath: src.path) {
                let dst = skins.appendingPathComponent((result.widgetImage as NSString).deletingPathExtension + ".svg")
                try fm.copyItem(at: src, to: dst)
                created.append(dst)
            }
            return result
        } catch {
            for url in created { try? fm.removeItem(at: url) }
            throw error
        }
    }

    /// 把画廊文件夹里的外观用到 target：复制图片，再写场景和外观文件。
    /// slot 是这张卡片在本机固定的场景编号后缀：一张卡片只有一份场景，再套用就换成卡片里的，不会越存越多。写失败时还原
    static func apply(_ settings: AppearanceSettings, from dir: URL, into target: URL, keepingOtherStyleOf current: AppearanceSettings,
                      slot: String) throws -> AppearanceSettings {
        let scene = try PackagedScene.collect(id: settings.sceneTheme, in: dir) ?? PackagedScene.builtin(id: settings.sceneTheme, in: target)
        var next = try cloneImages(settings, from: dir, into: target).adoptingOtherStyle(from: current)
        let placed = try scene?.place(in: target, slot: slot)
        if let placed { next.sceneTheme = placed.id }
        do { try next.save(to: target) } catch {
            placed?.undo()
            throw error
        }
        return next
    }

    /// 反过来，把画布上的外观存进主题库的文件夹
    static func store(_ settings: AppearanceSettings, from dir: URL, in folder: URL) throws {
        let scene = try PackagedScene.collect(id: settings.sceneTheme, in: dir)
        let next = try cloneImages(settings, from: dir, into: folder)
        if let scene { try write(scene, in: folder) }
        try next.save(to: folder)
    }

    private static func installScene(_ scene: PackagedScene?, into target: URL, settings: AppearanceSettings,
                                     then save: (AppearanceSettings) throws -> Void) throws -> AppearanceSettings {
        var next = settings
        let installed = try scene?.install(in: target)
        if let installed { next.sceneTheme = installed.id }
        do { try save(next) } catch {
            if let created = installed?.created { try? FileManager.default.removeItem(at: created) }
            throw error
        }
        return next
    }

    /// 外观引用的全部图片文件名（含像素挂件旁的 SVG）
    static func referencedImages(_ s: AppearanceSettings) -> Set<String> {
        var names: Set<String> = [s.backgroundImage, s.backgroundSource, s.widgetImage, s.widgetSource, s.frameImage, s.frameSource]
        names.formUnion(s.framePieces.values)
        names.formUnion(s.framePieceSources.values)
        names.formUnion(s.fillImages.values)
        if !s.widgetImage.isEmpty { names.insert((s.widgetImage as NSString).deletingPathExtension + ".svg") }
        names.remove("")
        return names
    }

    static func snapshot(_ settings: AppearanceSettings, from dir: URL) throws -> Contents {
        var images: [String: Data] = [:]
        var remaining = limit
        let id = UUID().uuidString.lowercased()
        let result = try remap(settings) { name, role in
            guard let url = SkinImages.url(name, in: dir),
                  (try? url.resourceValues(forKeys: [.isRegularFileKey]).isRegularFile) == true else { throw Failure.missing }
            let data = try Data(contentsOf: url, options: .mappedIfSafe)
            remaining -= data.count
            guard remaining >= 0 else { throw Failure.tooLarge }
            let ext = try imageExtension(data, original: role.hasSuffix("-original"))
            let local = role + "-" + id + "." + ext
            images[local] = data
            return local
        }
        return Contents(settings: result, images: images, scene: try PackagedScene.collect(id: result.sceneTheme, in: dir))
    }

    static func suggestedName(for url: URL) -> String {
        var name = url.deletingPathExtension().lastPathComponent
            .replacingOccurrences(of: "（Suzu 外观预设与制作教程）", with: "")
            .replacingOccurrences(of: "（Suzu 外观预设）", with: "")
            .replacingOccurrences(of: "(Suzu 外观预设)", with: "")
            .trimmingCharacters(in: .whitespacesAndNewlines)
        if name.isEmpty { name = String(localized: "未命名主题") }
        return name
    }

    /// author、signature 只在画廊导出时传入，让作者名和官方签名随包流转；接收方导入时仍会重新验签。
    static func export(_ settings: AppearanceSettings, from dir: URL, to output: URL,
                       author: String = "") throws {
        try workspace { root in
            let skins = SkinImages.directory(in: root)
            try FileManager.default.createDirectory(at: skins, withIntermediateDirectories: true)
            var remaining = limit
            let result = try remap(settings) { name, role in
                guard let url = SkinImages.url(name, in: dir),
                      (try? url.resourceValues(forKeys: [.isRegularFileKey]).isRegularFile) == true else { throw Failure.missing }
                let data = try Data(contentsOf: url, options: .mappedIfSafe)
                remaining -= data.count
                guard remaining >= 0 else { throw Failure.tooLarge }
                let ext = try imageExtension(data, original: role.hasSuffix("-original"))
                let target = role + "." + ext
                try data.write(to: skins.appendingPathComponent(target))
                return target
            }
            guard var json = try JSONSerialization.jsonObject(with: JSONEncoder().encode(result)) as? [String: Any]
            else { throw Failure.invalid }
            json["suzuThemeVersion"] = 1
            let scene = try PackagedScene.collect(id: result.sceneTheme, in: dir)?.exported
            if let scene { json["sceneTheme"] = scene.id }
            if let needs = AppearanceCore.minAppVersion(result, scene: scene) { json["minAppVersion"] = needs }
            let cleanAuthor = author.trimmingCharacters(in: .whitespacesAndNewlines)
            if !cleanAuthor.isEmpty { json["author"] = String(cleanAuthor.prefix(40)) }
            try JSONSerialization.data(withJSONObject: json, options: [.prettyPrinted, .sortedKeys])
                .write(to: root.appendingPathComponent("appearance.json"))
            var members = ["appearance.json", "skins"]
            if let scene {
                try write(scene, in: root)
                members.append(SceneFiles.directoryName)
            }
            _ = try run("zip", ["-q", "-X", "-r", "theme.zip"] + members, in: root, limit: 4096)
            let archive = try Data(contentsOf: root.appendingPathComponent("theme.zip"))
            guard archive.count <= limit else { throw Failure.tooLarge }
            try archive.write(to: output, options: .atomic)
        }
    }

    struct Contents: Sendable {
        let settings: AppearanceSettings
        let images: [String: Data]
        /// 包里带的自制场景；用内置场景或没有场景时为 nil
        let scene: PackagedScene?
        let author: String
        let signature: String?
        /// 外观包指纹（见 ThemeVerification），只有从外观包读入时才有
        let packageDigest: String?
        /// 包里 appearance.json 的原始字节与“本地文件名 → 包内文件名”，原样导出时用来复原外观包，签名仍然有效
        let rawAppearance: Data?
        let packageNames: [String: String]

        init(settings: AppearanceSettings, images: [String: Data], scene: PackagedScene? = nil, author: String = "", signature: String? = nil,
             packageDigest: String? = nil, rawAppearance: Data? = nil, packageNames: [String: String] = [:]) {
            self.settings = settings
            self.images = images
            self.scene = scene
            self.author = author
            self.signature = signature
            self.packageDigest = packageDigest
            self.rawAppearance = rawAppearance
            self.packageNames = packageNames
        }

        /// 画廊文件夹里另存外观包原样（package/appearance.json 与 package/names.json），供原样导出
        func writePackageRecord(in dir: URL) throws {
            guard let rawAppearance else { return }
            let pkg = dir.appendingPathComponent(ThemeArchive.packageRecordDir, isDirectory: true)
            try FileManager.default.createDirectory(at: pkg, withIntermediateDirectories: true)
            try rawAppearance.write(to: pkg.appendingPathComponent("appearance.json"))
            let names = try JSONSerialization.data(withJSONObject: packageNames, options: [.sortedKeys])
            try names.write(to: pkg.appendingPathComponent("names.json"))
        }

        /// 装进画廊文件夹：图片、原样的场景和外观文件
        func install(in dir: URL, settings: AppearanceSettings? = nil) throws {
            if let scene { try ThemeArchive.write(scene, in: dir) }
            try writeImages(in: dir) { try (settings ?? self.settings).save(to: dir) }
        }

        /// 用作当前外观：场景另存成自己的一份，不盖掉已有的。返回实际写入的外观
        func apply(in dir: URL, keepingOtherStyleOf current: AppearanceSettings) throws -> AppearanceSettings {
            try ThemeArchive.installScene(scene, into: dir, settings: settings.adoptingOtherStyle(from: current)) { next in
                try writeImages(in: dir) { try next.save(to: dir) }
            }
        }

        private func writeImages(in dir: URL, then save: () throws -> Void) throws {
            let skins = SkinImages.directory(in: dir)
            try FileManager.default.createDirectory(at: skins, withIntermediateDirectories: true)
            var created: [URL] = []
            do {
                for (name, data) in images {
                    let url = skins.appendingPathComponent(name)
                    try data.write(to: url, options: .withoutOverwriting)
                    created.append(url)
                }
                try save()
            } catch {
                for url in created { try? FileManager.default.removeItem(at: url) }
                throw error
            }
        }
    }

    static func read(_ url: URL) throws -> Contents {
        try workspace { root in
            guard let size = try url.resourceValues(forKeys: [.fileSizeKey]).fileSize, size <= limit else { throw Failure.tooLarge }
            let package = try Data(contentsOf: url)
            guard package.count <= limit else { throw Failure.tooLarge }
            try package.write(to: root.appendingPathComponent("theme.zip"))
            let data = try run("unzip", ["-p", "theme.zip", "appearance.json"], in: root, limit: 256 * 1024)
            guard let json = try JSONSerialization.jsonObject(with: data) as? [String: Any],
                  json["suzuThemeVersion"] as? Int == 1, json["fontSize"] is NSNumber,
                  json["decorationsEnabled"] is Bool, json["frameMode"] is String,
                  json["backgroundImage"] is String, json["widgetImage"] is String,
                  json["framePieces"] is [String: String],
                  let raw = try? JSONDecoder().decode(AppearanceSettings.self, from: data),
                  [raw.frameSliceTop, raw.frameSliceBottom, raw.frameSliceLeft, raw.frameSliceRight]
                    .allSatisfy({ (0...16384).contains($0) }) else { throw Failure.invalid }
            var images: [String: Data] = [:]
            var packageFiles: [String: Data] = ["appearance.json": data]
            var packageNames: [String: String] = [:]
            var remaining = limit
            let id = UUID().uuidString.lowercased()
            let settings = try remap(raw) { name, role in
                let bytes = try run("unzip", ["-p", "theme.zip", "skins/" + name], in: root, limit: remaining)
                remaining -= bytes.count
                let ext = try imageExtension(bytes, original: role.hasSuffix("-original"))
                let local = role + "-" + id + "." + ext
                images[local] = bytes
                packageFiles["skins/" + name] = bytes
                packageNames[local] = name
                return local
            }
            // 原样字节计入指纹，与 Windows 相同
            let entries = Set(String(decoding: try run("unzip", ["-Z1", "theme.zip"], in: root, limit: 1024 * 1024), as: UTF8.self)
                .split(separator: "\n").map(String.init))
            let scene = try PackagedScene(id: settings.sceneTheme) { path, limit in
                guard entries.contains(path) else { return nil }
                let bytes = try run("unzip", ["-p", "theme.zip", path], in: root, limit: min(limit, remaining))
                remaining -= bytes.count
                return bytes
            }
            if let scene { packageFiles.merge(scene.files) { a, _ in a } }
            // SVG 可从像素挂件重建，不直接信任外部文件中的矢量指令。
            if settings.widgetPixelated, let bytes = images[settings.widgetSource] {
                let widget = root.appendingPathComponent(settings.widgetSource)
                try bytes.write(to: widget)
                if let anim = SkinImages.load(widget),
                   let svg = try SkinImport.widget(anim, removeBackground: settings.widgetRemoveBackground, restorePixels: true).svg {
                    images[(settings.widgetImage as NSString).deletingPathExtension + ".svg"] = Data(svg.utf8)
                }
            }
            // 作者只用于展示；签名在包内 signature.txt，不计入指纹。绝不信任包内自称的 verified 字段
            let author = ThemeVerification.sanitizedAuthor((json["author"] as? String) ?? "")
            let signature = (try? run("unzip", ["-p", "theme.zip", ThemeVerification.signatureFileName], in: root, limit: 4096))
                .flatMap { String(data: $0, encoding: .utf8) }?
                .trimmingCharacters(in: .whitespacesAndNewlines)
            return Contents(
                settings: settings,
                images: images,
                scene: scene,
                author: author,
                signature: signature?.isEmpty == false ? signature : nil,
                packageDigest: ThemeVerification.packageDigest(files: packageFiles),
                rawAppearance: data,
                packageNames: packageNames
            )
        }
    }
}

extension ThemeArchive.Contents {
    /// 在“我的主题”里新增一张卡片，root 是存放卡片的文件夹。写到一半失败时整张删掉
    func saveCard(id: String, name: String, author: String, in root: URL) throws {
        let fm = FileManager.default, dest = root.appendingPathComponent(id, isDirectory: true)
        try fm.createDirectory(at: dest, withIntermediateDirectories: true)
        do {
            try install(in: dest, settings: settings)
            try writePackageRecord(in: dest)
            let now = Date()
            try ThemeLibraryStore.writeMeta(GalleryThemeMeta(id: id, name: name, author: author, source: .custom, version: "1.0.0", createdAt: now, updatedAt: now,
                                                             contentDigest: ThemeVerification.contentDigest(settings: settings, in: dest)), to: dest)
        } catch {
            try? fm.removeItem(at: dest)
            throw error
        }
    }
}

/// 套用一次主题的结果。id 用来认出是哪一次套用
struct AppliedTheme {
    let id = UUID()
    let appearance: AppearanceSettings
}

extension SettingsStore {
    /// 外观还是刚套用的主题，没再改过：这时撤销就是回到套用之前
    var canUndoTheme: Bool { previousAppearance != nil && appliedTheme?.appearance == appearance }

    /// 提示上的“撤销”。提示还在时又换了主题或已经恢复过，就不再起作用
    func undoThemeAction(_ applied: AppliedTheme) -> AppToast.Action {
        AppToast.Action(title: String(localized: "撤销")) { [weak self] in
            guard let self, appliedTheme?.id == applied.id, !skinBusy, !themeBusy else { return }
            restorePreviousAppearance()
        }
    }

    func exportTheme() {
        let panel = NSSavePanel()
        panel.allowedContentTypes = [.zip]
        panel.nameFieldStringValue = "Suzu 主题.zip"
        panel.message = String(localized: "主题包会包含当前配置引用的图片和原图，包括已关闭的装饰，以及自制场景。分享前请检查包内文件。")
        guard panel.runModal() == .OK, let url = panel.url else { return }
        flushPendingAppearance()
        let current = appearance, dir = userDataDir
        themeBusy = true
        notice(String(localized: "正在导出主题包…"), .progress)
        Task {
            defer { themeBusy = false }
            do {
                try await Task.detached(priority: .userInitiated) {
                    try ThemeArchive.export(current, from: dir, to: url)
                }.value
                notice(String(localized: "主题包已导出"), .success)
            } catch {
                notice(String(localized: "导出失败：\(error.localizedDescription)"), .error)
            }
        }
    }

    /// 回收 skins/ 里当前外观和上一次外观都不再引用的图片。只删 Suzu 按角色命名的文件（01- 到 04- 开头）
    func pruneSkins() {
        var keep = ThemeArchive.referencedImages(appearance)
        if let previousAppearance { keep.formUnion(ThemeArchive.referencedImages(previousAppearance)) }
        let dir = SkinImages.directory(in: userDataDir)
        guard let files = try? FileManager.default.contentsOfDirectory(atPath: dir.path) else { return }
        for name in files where !keep.contains(name)
            && ["01-", "02-", "03-", "04-"].contains(where: name.hasPrefix) {
            try? FileManager.default.removeItem(at: dir.appendingPathComponent(name))
        }
    }

    func restorePreviousAppearance() {
        guard let previousAppearance else { return }
        let canvas = previousCanvas
        do {
            // 同一张卡片再套用过的话，场景文件已换成卡片里的，先写回来
            if let canvas, !canvas.look.scene.isEmpty, let doc = SceneDocument(id: previousAppearance.sceneTheme, text: canvas.look.scene) {
                try doc.write(in: SceneFiles.directory(in: userDataDir))
            }
            try previousAppearance.save(to: userDataDir)
            appearance = previousAppearance
            self.previousAppearance = nil
            previousCanvas = nil
            appliedTheme = nil
            reloadSkinPreview()
            AppearanceSettings.notifyChanged(in: userDataDir)
            pruneSkins()
            appearanceToast = nil
            themes?.returned(to: canvas?.themeID)
        } catch {
            notice(String(localized: "恢复失败：\(error.localizedDescription)"), .error)
        }
    }
}
