import Foundation

enum MacInputFeatures {
    static let cursorSwapKey = "suzu_fix/cursor_swap"
    // 光标换词的宿主性能问题修复并验收后，恢复设置页与运行时入口。
    static let cursorSwapAvailable = true
}

/// 只在这台 Mac 上用的设置：英文状态的辅助开关和候选窗大小。不进主题、外观包和设置备份
struct MacInputPrefs: Codable, Equatable, Sendable {
    static let changedNotification = Notification.Name("izumiii.suzu.inputmethod.Suzu.macInputPrefsChanged")
    static let fileName = "mac_input_prefs.json"

    var englishTopGlow: Bool = false
    var englishFocusHint: Bool = false
    var englishIdleRevert: Bool = false
    /// 候选窗显示成主题原本大小的多少倍
    var windowScale: Double = 1
    /// 语音输入，用户打开时才下载模型
    var voiceInput: Bool = false
    var voiceKey = VoiceKey.standard

    static let windowScaleRange: ClosedRange<Double> = 0.7...1.5

    init(englishTopGlow: Bool = false, englishFocusHint: Bool = false, englishIdleRevert: Bool = false) {
        self.englishTopGlow = englishTopGlow
        self.englishFocusHint = englishFocusHint
        self.englishIdleRevert = englishIdleRevert
    }

    init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        englishTopGlow = (try? c.decodeIfPresent(Bool.self, forKey: .englishTopGlow)) ?? false
        englishFocusHint = (try? c.decodeIfPresent(Bool.self, forKey: .englishFocusHint)) ?? false
        englishIdleRevert = (try? c.decodeIfPresent(Bool.self, forKey: .englishIdleRevert)) ?? false
        let scale = (try? c.decodeIfPresent(Double.self, forKey: .windowScale)) ?? 1
        windowScale = scale.isFinite ? scale.clamped(to: Self.windowScaleRange) : 1
        voiceInput = (try? c.decodeIfPresent(Bool.self, forKey: .voiceInput)) ?? false
        voiceKey = (try? c.decodeIfPresent(VoiceKey.self, forKey: .voiceKey)) ?? .standard
    }

    static func load(from dir: URL = AppearanceSettings.defaultUserDataDir) -> MacInputPrefs {
        let url = dir.appendingPathComponent(fileName)
        guard let data = try? Data(contentsOf: url),
              let prefs = try? JSONDecoder().decode(MacInputPrefs.self, from: data) else {
            return MacInputPrefs()
        }
        return prefs
    }

    /// 只改一项，其余以文件里现有的为准
    static func update(in dir: URL, _ change: (inout MacInputPrefs) -> Void) {
        var prefs = load(from: dir)
        change(&prefs)
        prefs.save(to: dir)
    }

    func save(to dir: URL = AppearanceSettings.defaultUserDataDir, notify: Bool = true) {
        try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        let url = dir.appendingPathComponent(Self.fileName)
        let encoder = JSONEncoder()
        encoder.outputFormatting = [.prettyPrinted, .sortedKeys]
        if let data = try? encoder.encode(self) {
            try? data.write(to: url, options: .atomic)
        }
        if notify {
            DistributedNotificationCenter.default().postNotificationName(
                Self.changedNotification, object: nil, userInfo: nil, deliverImmediately: true
            )
        }
    }
}
