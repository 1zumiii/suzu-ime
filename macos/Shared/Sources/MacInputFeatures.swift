import Foundation

enum MacInputFeatures {
    static let cursorSwapKey = "suzu_fix/cursor_swap"
    // 光标换词的宿主性能问题修复并验收后，恢复设置页与运行时入口。
    static let cursorSwapAvailable = true
}

/// macOS 端英文状态辅助开关，全部默认关闭。
struct MacInputPrefs: Codable, Equatable, Sendable {
    static let changedNotification = Notification.Name("izumiii.suzu.inputmethod.Suzu.macInputPrefsChanged")
    static let fileName = "mac_input_prefs.json"

    var englishTopGlow: Bool = false
    var englishFocusHint: Bool = false
    var englishIdleRevert: Bool = false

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
    }

    static func load(from dir: URL = AppearanceSettings.defaultUserDataDir) -> MacInputPrefs {
        let url = dir.appendingPathComponent(fileName)
        guard let data = try? Data(contentsOf: url),
              let prefs = try? JSONDecoder().decode(MacInputPrefs.self, from: data) else {
            return MacInputPrefs()
        }
        return prefs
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
