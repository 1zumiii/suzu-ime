import AppKit
import SwiftUI
import UniformTypeIdentifiers

enum UpdatePhase: Equatable {
    case idle
    case checking
    case upToDate
    case available(GitHubReleaseInfo)
    case downloading(release: GitHubReleaseInfo, received: Int64, total: Int64)
    case readyToInstall(release: GitHubReleaseInfo, fileURL: URL)
    case failed(String)
}

@MainActor
final class SettingsStore: ObservableObject {
    @Published var fields: [SettingField] = []
    @Published var values: [String: SettingValue] = [:]
    @Published var savedValues: [String: SettingValue] = [:]
    @Published var statusText: String?
    @Published var errorText: String?
    @Published var shortcutErrorText: String?
    @Published var featureErrorText: String?
    private let notifyFeatureChange: (Bool) -> Void
    @Published var isDirty: Bool = false

    // 外观编辑只刷新读取此值的 SwiftUI 视图，不广播给整个设置窗口。
    @Observable fileprivate final class AppearanceDraft {
        var value: AppearanceSettings
        init(_ value: AppearanceSettings) { self.value = value }
    }
    private let draft: AppearanceDraft
    var appearance: AppearanceSettings {
        get { draft.value }
        set {
            draft.value = newValue
            // 一步步的修改走 updateAppearance；直接赋值的都是换图片、导入、应用画廊外观这类整体替换
            if !editingAppearance { loadedStudio?.appearanceReplaced() }
        }
    }
    private var editingAppearance = false
    private var loadedStudio: SceneStudio?
    /// 方寸绘境的编辑状态，第一次打开外观页时建立
    var studio: SceneStudio {
        if let loadedStudio { return loadedStudio }
        let s = SceneStudio(store: self)
        loadedStudio = s
        return s
    }
    /// 外观相关操作的最近一条提示。显示交给 AppToast；不为 nil 也表示刚才的保存出了问题（SkinStore 据此回滚）
    @Published var appearanceToast: String?

    func notice(_ text: String, _ style: AppToast.Style) {
        appearanceToast = text
        AppToast.shared.show(text, style)
    }
    @Published var skinBackground: CGImage?      // 设置页预览用的背景图与挂件（见 SkinStore.swift）
    @Published var skinWidget: SkinAnimation?
    @Published var skinFrame: SkinFrame.Pieces = [:]     // 图片边框的八块（见 SkinStore.swift）
    @Published var skinBusy = false
    @Published var themeBusy = false
    @Published private(set) var isRebuildingIndex = false
    private var rebuildTimeoutTask: Task<Void, Never>?
    @Published var previousAppearance: AppearanceSettings?
    var previousCanvas: PreviousCanvas?
    /// 主题库。画布存盘后告诉它，由它存回“我的主题”，见 ThemeAutosave
    weak var themes: ThemeLibraryStore?
    /// 最近一次套用的主题，恢复之后清空
    var appliedTheme: AppliedTheme?

    @Published var emojiEntries: [SettingsBridge.EmojiEntry] = []
    private var savedEmojiEntries: [SettingsBridge.EmojiEntry] = []
    @Published var emojiStatusText: String?
    @Published var emojiErrorText: String?
    @Published var emojiDirty: Bool = false

    @Published var statusInfo: SettingsBridge.StatusInfo

    @Published var updateState: UpdateState
    @Published var updatePhase: UpdatePhase = .idle
    /// 更新弹窗：手动检查发现新版时自动弹出，自动检查只在“关于”页提示
    @Published var showUpdateSheet = false
    /// 最近一次在弹窗里操作的版本：下载出错后弹窗仍显示这个版本的说明，并在底部给出原因与重试
    @Published var lastUpdateRelease: GitHubReleaseInfo?

    /// 更新弹窗展示的版本。出错时沿用 lastUpdateRelease，不让弹窗变成空白
    var updateSheetRelease: GitHubReleaseInfo? {
        switch updatePhase {
        case .available(let r): return r
        case .downloading(let r, _, _): return r
        case .readyToInstall(let r, _): return r
        default: return lastUpdateRelease
        }
    }
    /// 预览数据（--preview-update）：不写更新状态，不下载
    @Published var updatePreviewNote: String?
    private(set) var isUpdatePreview = false

    @Published var inspection: SquirrelInspection
    @Published var migrationOptions = SquirrelMigrationOptions()
    @Published var migrationReport: SquirrelMigrationReport?

    let userDataDir: URL
    let rimeDir: URL
    let availableFonts: [String]
    private var saveWorkItem: DispatchWorkItem?
    private var updateTask: Task<Void, Never>?

    init(
        userDataDir: URL = SettingsBridge.defaultUserDataDir,
        rimeDir: URL = SquirrelMigrator.defaultRimeDir,
        notifyFeatureChange: @escaping (Bool) -> Void = { pairsChanged in
            if pairsChanged { SettingsBridge.notifyDeploy(fuzzyPairsChanged: true) }
            else { SettingsBridge.notifySettingsChanged() }
        }
    ) {
        self.notifyFeatureChange = notifyFeatureChange
        self.userDataDir = userDataDir
        self.rimeDir = rimeDir
        NetworkRoutes.shared.bind(userDataDir: userDataDir)
        let loadedAppearance = AppearanceSettings.load(from: userDataDir)
        self.draft = AppearanceDraft(loadedAppearance)
        let mappings = SettingsBridge.loadEmojiEntries(userDataDir: userDataDir)
        self.emojiEntries = mappings
        self.savedEmojiEntries = mappings
        self.statusInfo = SettingsBridge.inspectStatus(userDataDir: userDataDir)
        let loadedUpdate = UpdateState.load(from: userDataDir)
        self.updateState = loadedUpdate
        if let avail = AppUpdater.hasAvailableUpdate(state: loadedUpdate) {
            self.updatePhase = .available(avail)
        }
        self.inspection = SquirrelMigrator.inspect(rimeDir: rimeDir, suzuDir: userDataDir)
        self.availableFonts = Self.detectCommonFonts()
        reloadSkinPreview()
        reload()
    }

    private static func detectCommonFonts() -> [String] {
        PixelFonts.register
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
            "Fusion Pixel 10px Prop zh-Hans",
            "Fusion Pixel 12px Prop zh-Hans",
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
            let desc = try SettingsBridge.describeFields(userDataDir: userDataDir)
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
        var next = appearance
        mutate(&next)
        guard next != appearance else { return }
        editAppearance(next)
        loadedStudio?.noteEdit()
        scheduleAppearanceSave()
    }

    private func editAppearance(_ next: AppearanceSettings) {
        editingAppearance = true
        defer { editingAppearance = false }
        appearance = next
    }

    /// 撤销和重做：换回某一步的外观，不再记成新的一步
    func restoreAppearance(_ next: AppearanceSettings) {
        editAppearance(next)
        reloadSkinPreview()
        scheduleAppearanceSave()
    }

    /// 显示或隐藏装饰图片。配色、排版和场景不变，图片和参数也都保留
    func setDecorationsEnabled(_ on: Bool) {
        updateAppearance { $0.decorationsEnabled = on }
        reloadSkinPreview()
    }

    func scheduleAppearanceSave() {
        saveWorkItem?.cancel()
        let item = DispatchWorkItem { [weak self] in
            self?.saveAppearanceImmediately()
        }
        saveWorkItem = item
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.08, execute: item)
    }

    /// 打包或另存外观前，把还没写进文件的改动写完
    func flushPendingAppearance() { if saveWorkItem != nil { saveAppearanceImmediately() } }

    @discardableResult
    func saveAppearanceImmediately() -> Bool {
        saveWorkItem?.cancel()
        saveWorkItem = nil
        do {
            try loadedStudio?.flushScenes()
            try appearance.save(to: userDataDir)
            loadedStudio?.finishSave()
            AppearanceSettings.notifyChanged(in: userDataDir)
            if appearanceToast != nil { appearanceToast = nil }
            themes?.canvasSaved()
            return true
        } catch {
            notice(String(localized: "保存外观失败：\(error.localizedDescription)"), .error)
            return false
        }
    }

    func value(for field: SettingField) -> SettingValue {
        values[field.key] ?? field.defaultValue
    }

    /// 依赖的设置不满足时置灰（值保留）：增强英文识别只在混输模式为“大小写”时生效
    func isGated(_ field: SettingField) -> Bool {
        guard field.key == SettingField.mixedAmbiguousKey,
              let mode = fields.first(where: { $0.key == SettingField.mixedModeKey }) else { return false }
        return Int(value(for: mode).doubleValue.rounded()) != SettingField.mixedModeBoth
    }

    func setBool(_ field: SettingField, _ newValue: Bool) {
        setValue(.bool(newValue), for: field)
    }

    func setNumber(_ field: SettingField, _ newValue: Double) {
        let clamped: Double
        if let lo = field.min, let hi = field.max {
            clamped = min(max(newValue, lo), hi)
        } else {
            clamped = newValue
        }
        let normalized = field.type == .int || field.type == .choice
            ? clamped.rounded() : (clamped * 1_000_000).rounded() / 1_000_000
        setValue(.number(normalized), for: field)
    }

    /// 下拉框选中的那一项
    func optionIndex(_ field: SettingField) -> Int {
        if let values = field.values { return values.firstIndex(of: value(for: field).stringValue) ?? 0 }
        return min(max(Int(value(for: field).doubleValue.rounded()), 0), max((field.options ?? []).count - 1, 0))
    }

    /// 当前这一项的说明，没有单独写时用字段的说明
    func optionHelp(_ field: SettingField) -> String {
        let i = optionIndex(field)
        guard let helps = field.optionHelp, helps.indices.contains(i) else { return field.helpText }
        return helps[i]
    }

    func setOption(_ field: SettingField, _ index: Int) {
        guard let values = field.values else { return setNumber(field, Double(index)) }
        if values.indices.contains(index) { setValue(.string(values[index]), for: field) }
    }

    private func setValue(_ value: SettingValue, for field: SettingField) {
        guard self.value(for: field) != value else { return }
        if field.isSafe {
            // 输入功能逐项写入，避免一并提交“AI 与排序”页的草稿。
            let drafts = draftKeys()
            do {
                try SettingsBridge.writeChanges(userDataDir: userDataDir, changes: [field.key: value])
                savedValues[field.key] = value
                featureErrorText = nil
                notifyFeatureChange(changesSpellingRules(field))
            } catch {
                featureErrorText = error.localizedDescription
                return
            }
            // 切换 AI 模糊音增强时，核心会把预设扣分 3↔2 一并改写，读回实际值
            syncSavedValues(keepingDrafts: drafts)
        }
        values[field.key] = value
        updateDirty()
    }

    /// “AI 与排序”页尚未保存的编辑
    private func draftKeys() -> Set<String> {
        Set(fields.filter { $0.type != .key && values[$0.key] != savedValues[$0.key] }.map(\.key))
    }

    /// 写入成功后按核心读回的实际值更新已保存基线；未保存的编辑保留，其余项显示实际值，
    /// 避免页面显示旧值，或下次保存时因基线过期而漏写、回写。
    private func syncSavedValues(keepingDrafts drafts: Set<String>) {
        guard let actual = try? SettingsBridge.readValues(userDataDir: userDataDir) else { return }
        for f in fields where f.type != .key {
            guard let v = actual[f.key] else { continue }
            if !drafts.contains(f.key) { values[f.key] = v }
            savedValues[f.key] = v
        }
    }

    /// 音对只在 AI 模糊音增强打开时写入拼写规则（input-core settings），规则变了才需要重新部署。
    /// 双拼时切换“显示按键字母”会换编码显示规则，同样要重新部署；全拼时只保存。
    private func changesSpellingRules(_ field: SettingField) -> Bool {
        let on = { (key: String) in self.fields.first { $0.key == key }.map { self.value(for: $0).boolValue } ?? false }
        if field.isFuzzyPair { return on(SettingField.fuzzyPreferenceKey) }
        if field.key == SettingField.fuzzyPreferenceKey { return fields.contains { $0.isFuzzyPair && on($0.key) } }
        if field.key == SettingField.shuangpinRawPreeditKey { return on(SettingField.shuangpinKey) }
        return false
    }

    func resetToDefaults() {
        for f in fields where !f.isSafe && f.type != .key {
            values[f.key] = f.defaultValue
        }
        updateDirty()
    }

    func shortcutValue(for key: String, fallback: String) -> String {
        if case .string(let v)? = values[key] { return v }   // 空字符串是用户清空了
        return shortcutDefault(for: key, fallback: fallback)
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
        for f in fields where !f.isSafe && f.type != .key {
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
            syncSavedValues(keepingDrafts: [])
            updateDirty()
            notifyFeatureChange(false)
            statusText = String(localized: "已保存，立即生效")
            AppToast.shared.show(statusText ?? "", .success)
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
        savedEmojiEntries = emojiEntries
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
        let current = SettingsBridge.loadEmojiEntries(userDataDir: userDataDir)
        guard savedEmojiEntries.elementsEqual(current, by: { $0.key == $1.key && $0.candidates == $1.candidates }) else {
            emojiDirty = true
            emojiErrorText = String(localized: "候选映射已在其他地方更新。请先保留本次修改，再从更多操作中重新读取。")
            return
        }
        do {
            let count = try SettingsBridge.saveEmojiEntries(userDataDir: userDataDir, entries: emojiEntries)
            reloadEmoji()
            emojiStatusText = String(localized: "已保存 \(count) 条映射，几秒内生效")
            AppToast.shared.show(emojiStatusText ?? "", .success)
            refreshStatus()
        } catch {
            emojiErrorText = error.localizedDescription
        }
    }

    // MARK: - 设置备份

    func exportSettings() {
        let panel = NSSavePanel()
        panel.nameFieldStringValue = SettingsBackup.suggestedFileName
        panel.allowedContentTypes = [.json]
        guard panel.runModal() == .OK, let url = panel.url else { return }
        do {
            try SettingsBackup.export(userDataDir: userDataDir).write(to: url, options: .atomic)
            AppToast.shared.show(String(localized: "已导出设置"), .success)
        } catch {
            AppToast.shared.show(String(localized: "无法导出设置：\(error.localizedDescription)"), .error)
        }
    }

    func importSettings() {
        let panel = NSOpenPanel()
        panel.allowedContentTypes = [.json]
        panel.allowsMultipleSelection = false
        guard panel.runModal() == .OK, let url = panel.url else { return }
        let contents: SettingsBackup.Contents
        do {
            contents = try SettingsBackup.read(Data(contentsOf: url))
        } catch {
            AppToast.shared.show((error as? SettingsBackup.BackupError)?.errorDescription
                ?? String(localized: "无法读取这份 Suzu 设置备份"), .error)
            return
        }
        let alert = NSAlert()
        alert.messageText = String(localized: "导入设置")
        alert.informativeText = String(localized: "将覆盖本机的设置、候选映射和外观。")
        alert.addButton(withTitle: String(localized: "导入"))
        alert.addButton(withTitle: String(localized: "取消"))
        guard alert.runModal() == .alertFirstButtonReturn else { return }
        do {
            themes?.saveCard()
            let summary = try SettingsBackup.apply(contents, userDataDir: userDataDir)
            reload()
            reloadEmoji()
            appearance = AppearanceSettings.load(from: userDataDir)
            AppearanceSettings.notifyChanged(in: userDataDir)
            reloadSkinPreview()
            themes?.identify()
            if summary.fuzzyRulesChanged { SettingsBridge.notifyDeploy(fuzzyPairsChanged: true) }
            else { SettingsBridge.notifySettingsChanged() }
            refreshStatus()
            var note = String(localized: "已导入设置")
            if summary.skippedSettings > 0 { note += String(localized: "，\(summary.skippedSettings) 项本版本不支持，已跳过") }
            if summary.appearanceFromOtherPlatform { note += String(localized: "。外观来自 Windows，未导入") }
            AppToast.shared.show(note, .success)
        } catch {
            AppToast.shared.show(String(localized: "无法导入设置：\(error.localizedDescription)"), .error)
        }
    }

    func refreshStatus() {
        statusInfo = SettingsBridge.inspectStatus(userDataDir: userDataDir)
        reloadUpdateState()
    }

    var availableUpdate: GitHubReleaseInfo? {
        AppUpdater.hasAvailableUpdate(state: updateState)
    }

    func reloadUpdateState() {
        let loaded = UpdateState.load(from: userDataDir)
        updateState = loaded
        if isUpdatePreview { return }
        if case .downloading = updatePhase { return }
        if case .readyToInstall = updatePhase { return }
        if case .checking = updatePhase { return }
        if let avail = AppUpdater.hasAvailableUpdate(state: loaded) {
            updatePhase = .available(avail)
        }
    }

    func setAutoCheckUpdates(_ enabled: Bool) {
        updateState.autoCheckEnabled = enabled
        updateState.save(to: userDataDir)
        AppUpdater.postStateChanged()
    }

    /// 打开设置时顺手静默检查（距上次检查满 1 小时才联网），查到新版本只在应用内提示，不主动弹窗。
    func checkForUpdatesQuietlyIfDue() {
        guard !isUpdatePreview else { return }
        if case .checking = updatePhase { return }
        if case .downloading = updatePhase { return }
        if case .readyToInstall = updatePhase { return }
        let dir = userDataDir
        let st = UpdateState.load(from: dir)
        guard AppUpdater.shouldAutoCheck(state: st, now: Date(), interval: AppUpdater.settingsLaunchCheckInterval) else { return }
        let current = AppUpdater.currentVersion
        Task { [weak self] in
            do {
                let latest = try await AppUpdater.fetchLatestRelease(currentVersion: current)
                guard let self else { return }
                var next = UpdateState.load(from: dir)
                next.lastCheckedAt = Date()
                next.cachedLatest = latest
                next.save(to: dir)
                self.updateState = next
                AppUpdater.postStateChanged()
                if let avail = AppUpdater.hasAvailableUpdate(state: next, current: current),
                   !self.isUpdatePreview {
                    switch self.updatePhase {
                    case .checking, .downloading, .readyToInstall:
                        break
                    default:
                        self.updatePhase = .available(avail)
                    }
                }
            } catch {
                // 静默检查失败不打扰用户
            }
        }
    }

    func checkForUpdates() {
        updateTask?.cancel()
        updatePhase = .checking
        let dir = userDataDir
        let current = AppUpdater.currentVersion
        updateTask = Task { [weak self] in
            do {
                let latest = try await AppUpdater.fetchLatestRelease(currentVersion: current)
                guard let self, !Task.isCancelled else { return }
                var st = UpdateState.load(from: dir)
                st.lastCheckedAt = Date()
                st.cachedLatest = latest
                // 手动检查时，如果发现了用户之前跳过的同一版本之外的新版，自动清除旧跳过标记
                if let latest, st.skippedVersion != latest.version.description {
                    st.skippedVersion = nil
                }
                st.save(to: dir)
                self.updateState = st
                AppUpdater.postStateChanged()

                if let latest, latest.version > current {
                    self.updatePhase = .available(latest)
                    self.showUpdateSheet = true
                } else {
                    self.updatePhase = .upToDate
                }
            } catch is CancellationError {
                return
            } catch {
                guard let self else { return }
                self.updatePhase = .failed(error.localizedDescription)
            }
        }
    }

    func downloadAndInstallUpdate(_ release: GitHubReleaseInfo) {
        if isUpdatePreview {
            updatePreviewNote = String(localized: "这是预览数据，不会下载或安装。")
            return
        }
        updateTask?.cancel()
        lastUpdateRelease = release
        updatePhase = .downloading(release: release, received: 0, total: release.assetSize)
        updateTask = Task { [weak self] in
            guard let store = self else { return }
            do {
                let fileURL = try await AppUpdater.downloadPackage(release: release) { [weak store] received, total in
                    Task { @MainActor in
                        guard let store else { return }
                        if case .downloading = store.updatePhase {
                            store.updatePhase = .downloading(release: release, received: received, total: total)
                        }
                    }
                }
                guard !Task.isCancelled else { return }
                if await store.handOffToUpdater(package: fileURL, version: release.version.description) { return }
                store.updatePhase = .readyToInstall(release: release, fileURL: fileURL)
                NSWorkspace.shared.open(fileURL)
            } catch {
                // 用户取消下载时 URLSession 抛的是 URLError.cancelled；状态已由 cancelUpdateDownload 恢复，不能再写成失败
                if Task.isCancelled || error is CancellationError || (error as? URLError)?.code == .cancelled { return }
                store.updatePhase = .failed(error.localizedDescription)
            }
        }
    }

    /// 装在用户目录时交给独立的更新程序装回原位置，本应用退出，装完由它重新打开。
    /// 装在 /Library（要管理员授权）、开发构建，或更新程序启动不了时返回 false，改用系统安装器。
    private func handOffToUpdater(package: URL, version: String) async -> Bool {
        let app = UpdateHandoff.suzuApp(containing: Bundle.main.bundleURL)
        guard UpdateHandoff.isInstalledForCurrentUser(app) else { return false }
        do {
            let caches = FileManager.default.urls(for: .cachesDirectory, in: .userDomainMask)[0]
            let updater = try UpdateHandoff.stageUpdater(from: app, caches: caches)
            let config = NSWorkspace.OpenConfiguration()
            config.activates = true
            config.arguments = UpdateHandoff.Request(package: package, app: app, version: version).arguments
            _ = try await NSWorkspace.shared.openApplication(at: updater, configuration: config)
        } catch {
            return false
        }
        // 更新弹窗还开着，默认会拦住退出
        NSApp.windows.forEach { $0.preventsApplicationTerminationWhenModal = false }
        NSApp.terminate(nil)
        return true
    }

    /// 用内置的发布说明展示更新弹窗，供查看界面；不改更新状态文件
    func showUpdatePreview() {
        isUpdatePreview = true
        updatePreviewNote = nil
        updatePhase = .available(ReleaseNotes.previewRelease())
        showUpdateSheet = true
    }

    func cancelUpdateDownload() {
        updateTask?.cancel()
        updateTask = nil
        if let avail = availableUpdate {
            updatePhase = .available(avail)
        } else {
            updatePhase = .idle
        }
    }

    func skipAvailableUpdate(_ release: GitHubReleaseInfo) {
        if isUpdatePreview {
            isUpdatePreview = false
            updatePreviewNote = nil
            updatePhase = .idle
            return
        }
        updateState.skippedVersion = release.version.description
        updateState.save(to: userDataDir)
        updatePhase = .idle
        AppUpdater.postStateChanged()
    }

    func triggerSyncFromStatus() {
        SettingsBridge.notifySync()
        AppToast.shared.show(String(localized: "已通知输入法同步用户数据"), .success)
    }

    func triggerRebuildIndex() {
        guard !isRebuildingIndex else { return }
        let source = Bundle.main.object(forInfoDictionaryKey: "SuzuInputSourceID") as? String
        let id = source.map { String($0.dropLast(".Hans".count)) } ?? "izumiii.suzu.inputmethod.Suzu"
        guard !NSRunningApplication.runningApplications(withBundleIdentifier: id).isEmpty else {
            AppToast.shared.show("请先切换到 Suzu 输入法", .error)
            return
        }
        isRebuildingIndex = true
        rebuildTimeoutTask?.cancel()
        rebuildTimeoutTask = Task { [weak self] in
            try? await Task.sleep(for: .seconds(60))
            guard !Task.isCancelled else { return }
            self?.isRebuildingIndex = false
        }
        SettingsBridge.notifyDeploy(rebuildIndex: true)
    }

    func finishIndexRebuild(failed: Bool) {
        let wasRebuilding = isRebuildingIndex
        rebuildTimeoutTask?.cancel()
        rebuildTimeoutTask = nil
        isRebuildingIndex = false
        if failed {
            AppToast.shared.show(wasRebuilding ? "词库索引重建失败，请检查日志" : "更改未生效，请检查日志", .error)
        } else if wasRebuilding {
            AppToast.shared.show("词库索引已重建", .success)
        }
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
