import Foundation

/// 设置备份：核心设置、候选映射和外观存成一个 JSON 文件，用于重装或换电脑。
/// 格式与 Windows 设置应用相同；外观两端字段不同，只在同一平台之间导入。
enum SettingsBackup {
    static let format = "suzu-settings"
    static let version = 1
    static let platform = "macos"
    static let maxBytes = 1 << 20
    static let suggestedFileName = "suzu-settings.json"

    struct Contents {
        var settings: [String: SettingValue]
        var mapping: [SettingsBridge.EmojiEntry]?
        var appearance: [String: Any]?
        var platform: String
    }

    struct Summary: Equatable {
        var settings = 0
        var skippedSettings = 0
        var mapping: Int?
        var appearance = false
        var appearanceFromOtherPlatform = false
        var fuzzyRulesChanged = false
    }

    enum BackupError: LocalizedError {
        case invalid
        case tooLarge

        var errorDescription: String? {
            switch self {
            case .invalid: return String(localized: "无法读取这份 Suzu 设置备份")
            case .tooLarge: return String(localized: "备份文件过大")
            }
        }
    }

    static func export(userDataDir: URL) throws -> Data {
        let values = try SettingsBridge.readValues(userDataDir: userDataDir)
        var settings: [String: Any] = [:]
        // 核心会返回其他平台的字段，只导出本机构建可设置的字段；跟设备走的不导出。
        let known = Set(try SettingsBridge.describeFields(userDataDir: userDataDir).filter { !$0.isDeviceOnly }.map(\.key))
        for (key, value) in values where known.contains(key) {
            switch value {
            case .bool(let b): settings[key] = b
            case .number(let n): settings[key] = n
            case .string(let s): settings[key] = s
            }
        }
        let mapping = SettingsBridge.loadEmojiEntries(userDataDir: userDataDir).map {
            ["key": $0.key, "candidates": $0.candidates]
        }
        let appearanceData = try JSONEncoder().encode(AppearanceSettings.load(from: userDataDir))
        let appearance = try JSONSerialization.jsonObject(with: appearanceData)
        let root: [String: Any] = [
            "format": format, "version": version, "platform": platform,
            "settings": settings, "candidate_mapping": mapping, "appearance": appearance,
        ]
        let data = try JSONSerialization.data(withJSONObject: root, options: [.prettyPrinted, .sortedKeys])
        guard data.count <= maxBytes else { throw BackupError.tooLarge }
        return data
    }

    static func read(_ data: Data) throws -> Contents {
        guard data.count <= maxBytes else { throw BackupError.tooLarge }
        guard let root = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
              root["format"] as? String == format,
              (root["version"] as? NSNumber)?.intValue == version,
              let rawSettings = root["settings"] as? [String: Any] else { throw BackupError.invalid }
        var settings: [String: SettingValue] = [:]
        for (key, raw) in rawSettings {
            if let n = raw as? NSNumber {
                settings[key] = CFGetTypeID(n) == CFBooleanGetTypeID() ? .bool(n.boolValue) : .number(n.doubleValue)
            } else if let s = raw as? String {
                settings[key] = .string(s)
            }
        }
        var mapping: [SettingsBridge.EmojiEntry]?
        if let rows = root["candidate_mapping"] as? [[String: Any]] {
            // 不合法的行跳过，不让整份备份作废
            mapping = rows.compactMap { row in
                guard let k = (row["key"] as? String).flatMap(SettingsBridge.normalizeEmojiKey),
                      let v = (row["candidates"] as? String).flatMap(SettingsBridge.normalizeEmojiCandidates) else { return nil }
                return SettingsBridge.EmojiEntry(key: k, candidates: v)
            }
        }
        return Contents(settings: settings, mapping: mapping, appearance: root["appearance"] as? [String: Any],
                        platform: root["platform"] as? String ?? "")
    }

    /// 覆盖本机对应的设置。不认识或超出范围的设置项只跳过这一项（跨版本改了取值范围时）。
    static func apply(_ contents: Contents, userDataDir: URL) throws -> Summary {
        var summary = Summary()
        let fields = try SettingsBridge.describeFields(userDataDir: userDataDir)
        let known = Set(fields.filter { !$0.isDeviceOnly }.map(\.key))
        let before = try SettingsBridge.readValues(userDataDir: userDataDir)
        var changes: [String: SettingValue?] = contents.settings.filter { known.contains($0.key) }
        summary.skippedSettings = contents.settings.count - changes.count
        if !changes.isEmpty {
            do {
                try SettingsBridge.writeChanges(userDataDir: userDataDir, changes: changes)
            } catch SettingsBridgeError.validationFailed(let errors) {
                let rejected = changes.keys.filter { errors[$0] != nil }
                guard !rejected.isEmpty else { throw SettingsBridgeError.validationFailed(errors) }
                rejected.forEach { changes.removeValue(forKey: $0) }
                summary.skippedSettings += rejected.count
                if !changes.isEmpty { try SettingsBridge.writeChanges(userDataDir: userDataDir, changes: changes) }
            }
        }
        summary.settings = changes.count
        let after = try SettingsBridge.readValues(userDataDir: userDataDir)
        summary.fuzzyRulesChanged = fuzzyRules(before, fields) != fuzzyRules(after, fields)

        if let mapping = contents.mapping {
            summary.mapping = try SettingsBridge.saveEmojiEntries(userDataDir: userDataDir, entries: mapping)
        }

        if let patch = contents.appearance {
            if contents.platform == platform {
                // 旧备份缺新加的外观字段时沿用本机的值
                let current = try JSONEncoder().encode(AppearanceSettings.load(from: userDataDir))
                var merged = (try JSONSerialization.jsonObject(with: current) as? [String: Any]) ?? [:]
                merged.merge(patch) { _, new in new }
                let data = try JSONSerialization.data(withJSONObject: merged)
                if let decoded = try? JSONDecoder().decode(AppearanceSettings.self, from: data) {
                    try decoded.save(to: userDataDir)
                    summary.appearance = true
                }
            } else {
                summary.appearanceFromOtherPlatform = true
            }
        }
        return summary
    }

    /// 模糊音拼写规则只在“AI 模糊音增强”打开时生效，双拼的“显示按键字母”只在双拼时生效，规则变了要重新部署
    private static func fuzzyRules(_ values: [String: SettingValue], _ fields: [SettingField]) -> Set<String> {
        let on = { (key: String) in (values[key] ?? fields.first { $0.key == key }?.defaultValue)?.boolValue ?? false }
        var rules: Set<String> = []
        if on(SettingField.fuzzyPreferenceKey) {
            rules.formUnion(fields.filter { $0.isFuzzyPair && on($0.key) }.map(\.key))
        }
        if on(SettingField.shuangpinKey) && on(SettingField.shuangpinRawPreeditKey) {
            rules.insert(SettingField.shuangpinRawPreeditKey)
        }
        return rules
    }
}
