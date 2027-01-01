import Foundation

/// 场景文件的位置与命名。先找用户目录的 scenes/，再找应用包自带的；同名时用户目录优先，与 Windows 相同
enum SceneFiles {
    static let directoryName = "scenes"
    static let maxThemeBytes = 256 * 1024
    static let maxModelBytes = 8 * 1024 * 1024

    static func directory(in userDataDir: URL = AppearanceSettings.defaultUserDataDir) -> URL {
        userDataDir.appendingPathComponent(directoryName, isDirectory: true)
    }

    /// 应用包自带的 3D 模型（不带场景主题）。设置程序在 Suzu.app/Contents/Helpers/ 里，用的是外层应用包的那一份
    static let bundled: URL? = {
        let bundle = Bundle.main.bundleURL
        let candidates = [
            Bundle.main.resourceURL?.appendingPathComponent(directoryName, isDirectory: true),
            bundle.deletingLastPathComponent().deletingLastPathComponent()
                .appendingPathComponent("Resources/" + directoryName, isDirectory: true),
            bundle.appendingPathComponent("Suzu.app/Contents/Resources/" + directoryName, isDirectory: true),
        ]
        return candidates.compactMap { $0 }.first { FileManager.default.fileExists(atPath: $0.path) }
    }()

    static func directories(_ userDataDir: URL) -> [URL] {
        [directory(in: userDataDir)] + (bundled.map { [$0] } ?? [])
    }

    /// 只收字母、数字和 . _ -，不以点开头、不含 ..，不会指到 scenes/ 以外。空字符串算有效（不用场景）
    static func isPlainName(_ s: String) -> Bool {
        s.isEmpty || (s.utf8.count <= 180 && !s.hasPrefix(".") && !s.contains("..") && s.utf8.allSatisfy {
            switch $0 {
            case UInt8(ascii: "a")...UInt8(ascii: "z"), UInt8(ascii: "A")...UInt8(ascii: "Z"),
                 UInt8(ascii: "0")...UInt8(ascii: "9"), UInt8(ascii: "."), UInt8(ascii: "_"), UInt8(ascii: "-"): true
            default: false
            }
        })
    }

    static func find(_ name: String, in dirs: [URL]) -> URL? {
        guard !name.isEmpty, isPlainName(name) else { return nil }
        return dirs.map { $0.appendingPathComponent(name) }.first { FileManager.default.fileExists(atPath: $0.path) }
    }

    static func read(_ url: URL, limit: Int) -> Data? {
        guard let size = try? url.resourceValues(forKeys: [.fileSizeKey]).fileSize, size > 0, size <= limit else { return nil }
        return try? Data(contentsOf: url)
    }
}

/// 用户在主题之上的调整
struct SceneAdjust: Equatable, Sendable {
    var light = 1.0, shadow = 1.0, speed = 1.0
    var panelHex = "", selectedHex = ""
    var customColors = false

    init(_ s: AppearanceSettings) {
        light = s.sceneLight; shadow = s.sceneShadow; speed = s.sceneSpeed
        panelHex = s.panelBackgroundHex; selectedHex = s.highlightBackgroundHex
        customColors = s.sceneCustomColors
    }
}

/// 读好的场景主题。建好后不再改变，可以跨线程共用
final class SceneTheme: @unchecked Sendable {
    let handle: OpaquePointer
    let name: String
    let animated: Bool
    let template: UInt8?      // 主题指定的排版模板
    let userColors: Bool
    let hasPanel: Bool
    let takesText: Bool       // 文字交给场景画，见 CandidateLayout.ink
    let pixel: Bool           // 像素装置：没选中的标记与注释同色，泡到才亮
    let frosted: Bool         // 底板想透出背后模糊过的画面
    let darkPanel: Bool
    let textGrid: CGFloat     // 每个字画成几格高，0 为照原样
    let hdr: CGFloat          // 高光能用掉屏幕多少余量，0 为不用

    private init(_ handle: OpaquePointer) {
        self.handle = handle
        var info = SuzuRenderSceneInfo()
        info.struct_size = UInt32(MemoryLayout<SuzuRenderSceneInfo>.size)
        _ = suzu_render_scene_info(handle, &info)
        name = info.name_utf8.map { String(cString: $0) } ?? ""
        animated = info.animated != 0
        template = info.has_template != 0 ? info.template_kind : nil
        userColors = info.user_colors != 0
        hasPanel = info.has_panel != 0
        takesText = info.takes_text != 0
        pixel = info.pixel != 0
        frosted = info.frost > 0
        textGrid = CGFloat(info.text_grid)
        hdr = CGFloat(info.hdr)
        darkPanel = Int(info.panel_color.r) * 3 + Int(info.panel_color.g) * 6 + Int(info.panel_color.b) < 1280
    }

    deinit { suzu_render_scene_destroy(handle) }

    struct LoadError: Error { let reason: String }

    /// asset 按文件名取主题引用的模型
    static func load(_ json: Data, asset: (String) -> Data?) throws -> SceneTheme {
        var error = [CChar](repeating: 0, count: 256)
        let handle: OpaquePointer? = withoutActuallyEscaping(asset) { asset in
            var box = AssetBox(read: asset)
            return withUnsafeMutablePointer(to: &box) { box in
                json.withUnsafeBytes { raw in
                    suzu_render_scene_load(raw.bindMemory(to: CChar.self).baseAddress, raw.count, { user, name, out in
                        guard let user, let name,
                              let data = user.assumingMemoryBound(to: AssetBox.self).pointee.read(String(cString: name)) else { return 0 }
                        data.withUnsafeBytes { suzu_render_bytes_assign(out, $0.bindMemory(to: UInt8.self).baseAddress, $0.count) }
                        return 1
                    }, box, &error, error.count)
                }
            }
        }
        guard let handle else {
            throw LoadError(reason: String(decoding: error.prefix { $0 != 0 }.map(UInt8.init(bitPattern:)), as: UTF8.self))
        }
        return SceneTheme(handle)
    }

    private struct AssetBox { let read: (String) -> Data? }

    func adjusted(_ a: SceneAdjust) -> SceneTheme {
        var c = SuzuRenderSceneAdjust()
        c.struct_size = UInt32(MemoryLayout<SuzuRenderSceneAdjust>.size)
        c.light = Float(a.light); c.shadow = Float(a.shadow); c.speed = Float(a.speed)
        c.recolor = a.customColors || userColors ? 1 : 0
        c.panel = SuzuRenderRgba(hex: a.panelHex, fallback: SuzuRenderRgba(r: 255, g: 255, b: 255, a: 255))
        c.selected = SuzuRenderRgba(hex: a.selectedHex, fallback: SuzuRenderRgba(r: 126, g: 85, b: 180, a: 255))
        return suzu_render_scene_adjust(handle, &c).map(SceneTheme.init) ?? self
    }

    func lift(selected: Bool, scale: CGFloat) -> CGFloat {
        CGFloat(suzu_render_scene_text_lift(handle, selected ? 1 : 0, Float(scale)))
    }
}

/// 在后台读场景主题。文件没变就用上次读好的；改了会重读，读坏时保留上一次的样子
final class SceneSource: @unchecked Sendable {
    struct Request: Equatable, Sendable {
        var id: String
        var userDataDir: URL
        var adjust: SceneAdjust
        var draft: Data?         // 正在编辑、还没写进文件的内容，代替文件
    }
    struct Result: Sendable {
        let theme: SceneTheme?
        let failed: Bool         // 主题缺失或内容有误；theme 可能是上一次读成功的版本
        let reason: String?
    }

    private let queue = DispatchQueue(label: "izumiii.suzu.scene-source", qos: .userInitiated)
    private let lock = NSLock()
    private var latest: UInt64 = 0
    // 以下只在 queue 上访问
    private var request: Request?
    private var source: SceneTheme?
    private var stamps: [URL: Date?] = [:]
    private var result = Result(theme: nil, failed: false, reason: nil)

    /// 连续调用时中间的请求会跳过，只为最后一次回调
    func load(_ r: Request, completion: @escaping @MainActor @Sendable (Result) -> Void) {
        let ticket = lock.withLock { latest += 1; return latest }
        queue.async { [self] in
            guard lock.withLock({ latest }) == ticket else { return }
            let out = read(r)
            DispatchQueue.main.async {
                guard self.lock.withLock({ self.latest }) == ticket else { return }
                MainActor.assumeIsolated { completion(out) }
            }
        }
    }

    /// 同步读取，供画廊和检查程序在自己的后台线程里用
    func loadNow(_ r: Request) -> Result { queue.sync { read(r) } }

    private static func modified(_ url: URL) -> Date? {
        (try? FileManager.default.attributesOfItem(atPath: url.path))?[.modificationDate] as? Date
    }

    private func read(_ r: Request) -> Result {
        guard !r.id.isEmpty else {
            request = nil; source = nil; stamps = [:]
            result = Result(theme: nil, failed: false, reason: nil)
            return result
        }
        let sameSource = request?.id == r.id && request?.userDataDir == r.userDataDir && request?.draft == r.draft
            && stamps.allSatisfy { Self.modified($0.key) == $0.value }
        if sameSource {
            if request?.adjust != r.adjust, let source {
                result = Result(theme: source.adjusted(r.adjust), failed: result.failed, reason: result.reason)
            }
            request = r
            return result
        }
        let previous = request?.id == r.id && request?.userDataDir == r.userDataDir ? source : nil
        request = r
        stamps = [:]
        do {
            source = try open(r)
            result = Result(theme: source?.adjusted(r.adjust), failed: false, reason: nil)
        } catch {
            source = previous
            result = Result(theme: previous?.adjusted(r.adjust), failed: true, reason: (error as? SceneTheme.LoadError)?.reason)
        }
        return result
    }

    private func open(_ r: Request) throws -> SceneTheme {
        let dirs = SceneFiles.directories(r.userDataDir)
        // 先记时间再读：读的过程中文件又变了，下次检查会重读
        func watch(_ url: URL) -> Bool {
            let date = Self.modified(url)
            stamps[url] = .some(date)
            return date != nil
        }
        var json = r.draft
        if json == nil {
            guard SceneFiles.isPlainName(r.id),
                  let file = dirs.map({ $0.appendingPathComponent(r.id + ".json") }).first(where: watch) else {
                throw SceneTheme.LoadError(reason: "not found")
            }
            json = SceneFiles.read(file, limit: SceneFiles.maxThemeBytes)
        }
        guard let json else { throw SceneTheme.LoadError(reason: "cannot read file") }
        return try SceneTheme.load(json) { name in
            guard !name.isEmpty, SceneFiles.isPlainName(name) else { return nil }
            return dirs.map { $0.appendingPathComponent(name) }.first(where: watch)
                .flatMap { SceneFiles.read($0, limit: SceneFiles.maxModelBytes) }
        }
    }
}

extension SuzuRenderRgba {
    /// #RRGGBB 或 #RRGGBBAA
    init(hex: String, fallback: SuzuRenderRgba) { self = SuzuRenderRgba(hex: hex) ?? fallback }

    /// 写错时为 nil
    init?(hex: String) {
        let cleaned = hex.trimmingCharacters(in: .whitespacesAndNewlines).replacingOccurrences(of: "#", with: "")
        guard cleaned.count == 6 || cleaned.count == 8, let v = UInt32(cleaned, radix: 16) else { return nil }
        let rgba = cleaned.count == 8 ? v : v << 8 | 0xFF
        self.init(r: UInt8(rgba >> 24 & 0xFF), g: UInt8(rgba >> 16 & 0xFF), b: UInt8(rgba >> 8 & 0xFF), a: UInt8(rgba & 0xFF))
    }
}
