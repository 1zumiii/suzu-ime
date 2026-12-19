import AppKit
import ImageIO
import UniformTypeIdentifiers

/// ZIP 内只读配置引用的图片。文件名不作为解压路径，导入时统一分配本地名称。
enum ThemeArchive {
    enum Failure: LocalizedError {
        case invalid, tooLarge, missing, corrupt
        var errorDescription: String? {
            switch self {
            case .invalid: return String(localized: "请选择 Suzu 导出的外观 ZIP 文件")
            case .tooLarge: return String(localized: "外观包或图片过大")
            case .missing: return String(localized: "找不到外观所需的图片")
            case .corrupt: return String(localized: "无法读取外观包中的图片")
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
            if let signature, !signature.isEmpty {
                try Data(signature.utf8).write(to: root.appendingPathComponent(ThemeVerification.signatureFileName))
                members.append(ThemeVerification.signatureFileName)
            }
            _ = try run("zip", ["-q", "-X", "-r", "theme.zip"] + members, in: root, limit: 4096)
            try Data(contentsOf: root.appendingPathComponent("theme.zip")).write(to: output, options: .atomic)
        }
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
        return s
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

    /// 外观引用的全部图片文件名（含像素挂件旁的 SVG）
    static func referencedImages(_ s: AppearanceSettings) -> Set<String> {
        var names: Set<String> = [s.backgroundImage, s.backgroundSource, s.widgetImage, s.widgetSource, s.frameImage, s.frameSource]
        names.formUnion(s.framePieces.values)
        names.formUnion(s.framePieceSources.values)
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
        return Contents(settings: result, images: images)
    }

    static func suggestedName(for url: URL) -> String {
        var name = url.deletingPathExtension().lastPathComponent
            .replacingOccurrences(of: "（Suzu 外观预设与制作教程）", with: "")
            .replacingOccurrences(of: "（Suzu 外观预设）", with: "")
            .replacingOccurrences(of: "(Suzu 外观预设)", with: "")
            .trimmingCharacters(in: .whitespacesAndNewlines)
        if name.isEmpty { name = String(localized: "未命名外观") }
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
            let cleanAuthor = author.trimmingCharacters(in: .whitespacesAndNewlines)
            if !cleanAuthor.isEmpty { json["author"] = String(cleanAuthor.prefix(40)) }
            try JSONSerialization.data(withJSONObject: json, options: [.prettyPrinted, .sortedKeys])
                .write(to: root.appendingPathComponent("appearance.json"))
            _ = try run("zip", ["-q", "-X", "-r", "theme.zip", "appearance.json", "skins"], in: root, limit: 4096)
            let archive = try Data(contentsOf: root.appendingPathComponent("theme.zip"))
            guard archive.count <= limit else { throw Failure.tooLarge }
            try archive.write(to: output, options: .atomic)
        }
    }

    struct Contents: Sendable {
        let settings: AppearanceSettings
        let images: [String: Data]
        let author: String
        let signature: String?
        /// 外观包指纹（见 ThemeVerification），只有从外观包读入时才有
        let packageDigest: String?
        /// 包里 appearance.json 的原始字节与“本地文件名 → 包内文件名”，原样导出时用来复原外观包，签名仍然有效
        let rawAppearance: Data?
        let packageNames: [String: String]

        init(settings: AppearanceSettings, images: [String: Data], author: String = "", signature: String? = nil,
             packageDigest: String? = nil, rawAppearance: Data? = nil, packageNames: [String: String] = [:]) {
            self.settings = settings
            self.images = images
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

        func install(in dir: URL, settings: AppearanceSettings? = nil) throws {
            let skins = SkinImages.directory(in: dir)
            try FileManager.default.createDirectory(at: skins, withIntermediateDirectories: true)
            var created: [URL] = []
            do {
                for (name, data) in images {
                    let url = skins.appendingPathComponent(name)
                    try data.write(to: url, options: .withoutOverwriting)
                    created.append(url)
                }
                try (settings ?? self.settings).save(to: dir)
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
                author: author,
                signature: signature?.isEmpty == false ? signature : nil,
                packageDigest: ThemeVerification.packageDigest(files: packageFiles),
                rawAppearance: data,
                packageNames: packageNames
            )
        }
    }
}

extension SettingsStore {
    func exportTheme() {
        let panel = NSSavePanel()
        panel.allowedContentTypes = [.zip]
        panel.nameFieldStringValue = "Suzu 外观.zip"
        panel.message = String(localized: "外观包会包含当前配置引用的图片和原图，包括已关闭的装饰。分享前请检查包内文件。")
        guard panel.runModal() == .OK, let url = panel.url else { return }
        let current = appearance, dir = userDataDir
        themeBusy = true
        appearanceToast = String(localized: "正在导出外观…")
        Task {
            defer { themeBusy = false }
            do {
                try await Task.detached(priority: .userInitiated) {
                    try ThemeArchive.export(current, from: dir, to: url)
                }.value
                appearanceToast = String(localized: "外观已导出")
            } catch {
                appearanceToast = String(localized: "导出失败：\(error.localizedDescription)")
            }
        }
    }

    func chooseTheme() {
        let panel = NSOpenPanel()
        panel.allowedContentTypes = [.zip]
        panel.allowsMultipleSelection = false
        guard panel.runModal() == .OK, let url = panel.url else { return }
        importTheme(url)
    }

    func importTheme(_ url: URL) {
        guard !skinBusy, !themeBusy else { return }
        let current = appearance
        themeBusy = true
        appearanceToast = String(localized: "正在读取外观…")
        Task {
            defer { themeBusy = false }
            do {
                let contents = try await Task.detached(priority: .userInitiated) {
                    try ThemeArchive.read(url)
                }.value
                guard appearance == current else {
                    appearanceToast = String(localized: "当前外观已更改，请重新导入")
                    return
                }
                let settings = contents.settings.adoptingOtherStyle(from: current)
                try contents.install(in: userDataDir, settings: settings)
                previousAppearance = current
                appearance = settings
                reloadSkinPreview()
                AppearanceSettings.notifyChanged()
                pruneSkins()
                appearanceToast = String(localized: "已应用外观。关闭设置前，可从右上角菜单恢复上一次的外观。")
            } catch {
                appearanceToast = String(localized: "导入失败：\(error.localizedDescription)")
            }
        }
    }

    /// 回收 skins/ 里当前外观和上一次外观都不再引用的图片。只删 Suzu 按角色命名的文件（01-、02-、03- 开头）
    func pruneSkins() {
        var keep = ThemeArchive.referencedImages(appearance)
        if let previousAppearance { keep.formUnion(ThemeArchive.referencedImages(previousAppearance)) }
        let dir = SkinImages.directory(in: userDataDir)
        guard let files = try? FileManager.default.contentsOfDirectory(atPath: dir.path) else { return }
        for name in files where !keep.contains(name)
            && (name.hasPrefix("01-") || name.hasPrefix("02-") || name.hasPrefix("03-")) {
            try? FileManager.default.removeItem(at: dir.appendingPathComponent(name))
        }
    }

    func restorePreviousAppearance() {
        guard let previousAppearance else { return }
        do {
            try previousAppearance.save(to: userDataDir)
            appearance = previousAppearance
            self.previousAppearance = nil
            reloadSkinPreview()
            AppearanceSettings.notifyChanged()
            pruneSkins()
            appearanceToast = nil
        } catch {
            appearanceToast = String(localized: "恢复失败：\(error.localizedDescription)")
        }
    }
}

/// 设置程序内置的外观预设（Resources 里的外观包）
struct ThemePreset: Identifiable {
    let id: String        // 资源文件名（不含 .zip）
    let title: String
    let subtitle: String

    var menuTitle: String { title + " · " + subtitle }
    var url: URL? { Bundle.main.url(forResource: id, withExtension: "zip") }

    static let all = [
        ThemePreset(id: "StarlitSnow", title: "星夜初雪", subtitle: "Starlit Snow"),
        ThemePreset(id: "SakuraNap", title: "樱下小憩", subtitle: "Sakura Nap"),
    ]
}
