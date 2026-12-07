import AppKit
import SwiftUI

final class SettingsStore: ObservableObject {
    @Published var fields: [SettingField] = []
    @Published var values: [String: SettingValue] = [:]
    @Published var savedValues: [String: SettingValue] = [:]
    @Published var statusText: String?
    @Published var errorText: String?
    @Published var shortcutErrorText: String?
    @Published var isDirty: Bool = false

    @Published var appearance: AppearanceSettings
    @Published var appearanceToast: String?

    @Published var emojiEntries: [SettingsBridge.EmojiEntry] = []
    @Published var emojiStatusText: String?
    @Published var emojiErrorText: String?
    @Published var emojiDirty: Bool = false

    @Published var statusInfo: SettingsBridge.StatusInfo
    @Published var statusActionNote: String?

    @Published var inspection: SquirrelInspection
    @Published var migrationOptions = SquirrelMigrationOptions()
    @Published var migrationReport: SquirrelMigrationReport?

    let userDataDir: URL
    let rimeDir: URL
    let availableFonts: [String]
    private var saveWorkItem: DispatchWorkItem?

    init(
        userDataDir: URL = SettingsBridge.defaultUserDataDir,
        rimeDir: URL = SquirrelMigrator.defaultRimeDir
    ) {
        self.userDataDir = userDataDir
        self.rimeDir = rimeDir
        self.appearance = AppearanceSettings.load(from: userDataDir)
        self.emojiEntries = SettingsBridge.loadEmojiEntries(userDataDir: userDataDir)
        self.statusInfo = SettingsBridge.inspectStatus(userDataDir: userDataDir)
        self.inspection = SquirrelMigrator.inspect(rimeDir: rimeDir, suzuDir: userDataDir)
        self.availableFonts = Self.detectCommonFonts()
        reload()
    }

    private static func detectCommonFonts() -> [String] {
        let installed = Set(NSFontManager.shared.availableFontFamilies)
        let preferred = [
            "PingFang SC",
            "Hiragino Sans GB",
            "STHeiti",
            "Heiti SC",
            "Songti SC",
            "Kaiti SC",
            "Yuanti SC",
            "LXGW WenKai",
            "LXGW WenKai Screen",
            "MiSans",
            "HarmonyOS Sans SC",
            "Noto Sans CJK SC",
            "SF Pro",
            "Helvetica Neue",
            "Open Sans",
        ]
        return preferred.filter { installed.contains($0) }
    }

    var groupedFields: [(group: String, items: [SettingField])] { grouped(safe: false) }
    var safeGroupedFields: [(group: String, items: [SettingField])] { grouped(safe: true) }

    private func grouped(safe: Bool) -> [(group: String, items: [SettingField])] {
        var order: [String] = []
        var map: [String: [SettingField]] = [:]
        for f in fields where f.isSafe == safe && f.type != .key {
            if map[f.group] == nil { order.append(f.group) }
            map[f.group, default: []].append(f)
        }
        return order.map { ($0, map[$0] ?? []) }
    }

    func reload() {
        errorText = nil
        do {
            let desc = try SettingsBridge.describeFields()
            let cur = try SettingsBridge.readValues(userDataDir: userDataDir)
            fields = desc
            values = cur
            savedValues = cur
            isDirty = false
        } catch {
            errorText = error.localizedDescription
        }
    }

    func updateAppearance(_ mutate: (inout AppearanceSettings) -> Void) {
        mutate(&appearance)
        scheduleAppearanceSave()
    }

    func applyPreset(_ preset: AppearanceSettings) {
        appearance = preset
        saveAppearanceImmediately()
    }

    func copyAppearanceJSON() {
        let pb = NSPasteboard.general
        pb.clearContents()
        pb.setString(appearance.prettyJSON(), forType: .string)
        appearanceToast = String(localized: "已复制当前外观参数 JSON")
    }

    private func scheduleAppearanceSave() {
        saveWorkItem?.cancel()
        let item = DispatchWorkItem { [weak self] in
            self?.saveAppearanceImmediately()
        }
        saveWorkItem = item
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.08, execute: item)
    }

    private func saveAppearanceImmediately() {
        saveWorkItem?.cancel()
        do {
            try appearance.save(to: userDataDir)
            AppearanceSettings.notifyChanged()
            appearanceToast = nil
        } catch {
            appearanceToast = String(localized: "保存外观失败：\(error.localizedDescription)")
        }
    }

    func value(for field: SettingField) -> SettingValue {
        values[field.key] ?? field.defaultValue
    }

    func setBool(_ field: SettingField, _ newValue: Bool) {
        values[field.key] = .bool(newValue)
        updateDirty()
    }

    func setNumber(_ field: SettingField, _ newValue: Double) {
        let clamped: Double
        if let lo = field.min, let hi = field.max {
            clamped = min(max(newValue, lo), hi)
        } else {
            clamped = newValue
        }
        let normalized = field.type == .int ? clamped.rounded() : (clamped * 1_000_000).rounded() / 1_000_000
        values[field.key] = .number(normalized)
        updateDirty()
    }

    func resetToDefaults() {
        for f in fields where f.type != .key {
            values[f.key] = f.defaultValue
        }
        updateDirty()
    }

    func shortcutValue(for key: String, fallback: String) -> String {
        if let v = values[key]?.stringValue, !v.isEmpty { return v }
        if let f = fields.first(where: { $0.key == key }) {
            let d = f.defaultValue.stringValue
            if !d.isEmpty { return d }
        }
        return fallback
    }

    func shortcutDefault(for key: String, fallback: String) -> String {
        if let f = fields.first(where: { $0.key == key }) {
            let d = f.defaultValue.stringValue
            if !d.isEmpty { return d }
        }
        return fallback
    }

    func saveShortcut(_ key: String, value newValue: String) {
        shortcutErrorText = nil
        let val = SettingValue.string(newValue)
        do {
            try SettingsBridge.writeChanges(userDataDir: userDataDir, changes: [key: val])
            values[key] = val
            savedValues[key] = val
            SettingsBridge.notifySettingsChanged()
        } catch {
            shortcutErrorText = error.localizedDescription
        }
    }

    func save() {
        errorText = nil
        statusText = nil
        var changes: [String: SettingValue?] = [:]
        for f in fields {
            let cur = value(for: f)
            if savedValues[f.key] != cur {
                // 恢复到默认值时也显式写入，以覆盖上次部署编译进 build 方案的旧值，无需重新部署。
                changes[f.key] = cur
            }
        }
        do {
            if !changes.isEmpty {
                try SettingsBridge.writeChanges(userDataDir: userDataDir, changes: changes)
            }
            savedValues = values
            isDirty = false
            SettingsBridge.notifySettingsChanged()
            statusText = String(localized: "已保存，立即生效")
        } catch {
            errorText = error.localizedDescription
        }
    }

    func refreshInspection() {
        inspection = SquirrelMigrator.inspect(rimeDir: rimeDir, suzuDir: userDataDir)
        statusInfo = SettingsBridge.inspectStatus(userDataDir: userDataDir)
    }

    func reloadEmoji() {
        emojiEntries = SettingsBridge.loadEmojiEntries(userDataDir: userDataDir)
        emojiDirty = false
        emojiErrorText = nil
        emojiStatusText = nil
    }

    func addEmojiRow() {
        emojiEntries.append(SettingsBridge.EmojiEntry())
        emojiDirty = true
        emojiStatusText = nil
    }

    func removeEmojiRow(id: UUID) {
        emojiEntries.removeAll { $0.id == id }
        emojiDirty = true
        emojiStatusText = nil
    }

    func saveEmoji() {
        emojiErrorText = nil
        emojiStatusText = nil
        do {
            let count = try SettingsBridge.saveEmojiEntries(userDataDir: userDataDir, entries: emojiEntries)
            emojiEntries = SettingsBridge.loadEmojiEntries(userDataDir: userDataDir)
            emojiDirty = false
            emojiStatusText = String(localized: "已保存 \(count) 条映射，几秒内生效")
            refreshStatus()
        } catch {
            emojiErrorText = error.localizedDescription
        }
    }

    func refreshStatus() {
        statusInfo = SettingsBridge.inspectStatus(userDataDir: userDataDir)
    }

    func triggerDeployFromStatus() {
        SettingsBridge.notifyDeploy()
        statusActionNote = String(localized: "已通知输入法重新部署")
    }

    func triggerSyncFromStatus() {
        SettingsBridge.notifySync()
        statusActionNote = String(localized: "已通知输入法同步用户数据")
    }

    func runMigration() {
        let report = SquirrelMigrator.migrate(rimeDir: rimeDir, suzuDir: userDataDir, options: migrationOptions)
        migrationReport = report
        refreshInspection()
        if report.succeeded && !report.migrated.isEmpty {
            SettingsBridge.notifyDeploy()
        }
    }

    private func updateDirty() {
        isDirty = values != savedValues
        if isDirty { statusText = nil }
    }
}
