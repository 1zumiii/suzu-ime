// 设置 App 的无窗口自检（--check-settings），供 ctest 调用。
import AppKit
import CryptoKit
import SwiftUI

func runSelfCheck(dirPath: String) -> Int32 {
    let dirURL = URL(fileURLWithPath: dirPath, isDirectory: true)
    do {
        let fields = try SettingsBridge.describeFields()
        guard !fields.isEmpty else {
            fputs("describeFields returned empty\n", stderr)
            return 1
        }
        let before = try SettingsBridge.readValues(userDataDir: dirURL)
        guard before["llm_rerank/max_candidates"] != nil else {
            fputs("readValues missing llm_rerank/max_candidates\n", stderr)
            return 1
        }
        try SettingsBridge.writeChanges(userDataDir: dirURL, changes: [
            "llm_rerank/max_candidates": .number(12),
            "llm_rerank/generate": .bool(false),
            "llm_rerank/unified/fp": .bool(true),
            "suzu_fuzzy/nl": .bool(true),
        ])
        let after = try SettingsBridge.readValues(userDataDir: dirURL)
        guard after["llm_rerank/max_candidates"] == .number(12),
              after["llm_rerank/generate"] == .bool(false),
              after["llm_rerank/unified/fp"] == .bool(true),
              after["suzu_fuzzy/nl"] == .bool(true) else {
            fputs("readback mismatch after write\n", stderr)
            return 1
        }
        let yamlPath = dirURL.appendingPathComponent("suzu_settings.yaml").path
        guard FileManager.default.fileExists(atPath: yamlPath) else {
            fputs("suzu_settings.yaml not created\n", stderr)
            return 1
        }
        // 同时自检外观配置与候选映射读写
        var customAppearance = AppearanceSettings.wechatDefault
        customAppearance.fontSize = 18.5
        customAppearance.highlightBackgroundHex = "#123456"
        try customAppearance.save(to: dirURL)
        let loaded = AppearanceSettings.load(from: dirURL)
        guard loaded.fontSize == 18.5, loaded.highlightBackgroundHex == "#123456" else {
            fputs("appearance roundtrip mismatch\n", stderr)
            return 1
        }
        let savedCount = try SettingsBridge.saveEmojiEntries(userDataDir: dirURL, entries: [
            SettingsBridge.EmojiEntry(key: "Ha Ha", candidates: "😄  🤣"),
            SettingsBridge.EmojiEntry(key: "点赞", candidates: "👍"),
        ])
        let loadedEmoji = SettingsBridge.loadEmojiEntries(userDataDir: dirURL)
        guard savedCount == 2, loadedEmoji.count == 2,
              loadedEmoji[0].key == "haha", loadedEmoji[0].candidates == "😄 🤣" else {
            fputs("emoji roundtrip mismatch\n", stderr)
            return 1
        }
        try ThemeKitSelfCheck.run(in: dirURL)
        try checkModelLibrary(in: dirURL)
        try checkRangeDownloader(in: dirURL)
        try checkDictPackUpdate(in: dirURL)
        try checkSettingsBackup(in: dirURL)
        try checkSkinImport(in: dirURL)
        try checkSkinBackground()
        try checkFrameSlices()
        try checkThemeArchive(in: dirURL)
        try checkDefaultTheme(in: dirURL)
        try MainActor.assumeIsolated {
            try checkAppearanceObservation(in: dirURL)
            try checkMappingSync(in: dirURL)
            try checkStarLayers()
            try checkInputFeatures(in: dirURL)
            try checkInputScheme(in: dirURL)
            try checkLearnedWords()
            try checkReleaseNotes(in: dirURL)
            try checkSettingsMenu()
            try checkPleromaChoices(in: dirURL)
            try checkDictStore(in: dirURL)
            try SceneSelfCheck.run(in: dirURL)
        }
        // 界面文案从 zh-Hans.lproj/Localizable.strings 读取；文件没打进包时这里会拿回占位值
        let probe = Bundle.main.localizedString(forKey: "排序参数已锁定", value: "\u{0}", table: nil)
        guard probe != "\u{0}" else {
            fputs("Localizable.strings missing from the app bundle\n", stderr)
            return 1
        }
        // 自检只读写临时目录，不发部署和外观通知：通知是全局的，会让正在运行的输入法重新部署
        print("SuzuSettings self-check passed: \(fields.count) fields, appearance, mappings, model library and dicts")
        return 0
    } catch {
        fputs("SuzuSettings self-check failed: \(error.localizedDescription)\n", stderr)
        return 1
    }
}

// 只在自检进程内分派合成事件。将退出命令指向探针，不影响已运行的设置和输入法。
@MainActor
private final class QuitProbe: NSObject {
    var received = false
    @objc func terminate(_ sender: Any?) { received = true }
}

@MainActor
private func checkSettingsMenu() throws {
    let app = NSApplication.shared
    let delegate = SettingsAppDelegate()
    delegate.installMainMenu(on: app)
    let items = app.mainMenu?.items.flatMap { $0.submenu?.items ?? [] } ?? []
    func command(_ key: String, _ action: String, _ flags: NSEvent.ModifierFlags = .command) throws -> NSMenuItem {
        guard let item = items.first(where: {
            $0.keyEquivalent == key && $0.keyEquivalentModifierMask == flags && $0.action == NSSelectorFromString(action)
        }) else {
            throw NSError(domain: "SuzuSettings", code: 1, userInfo: [NSLocalizedDescriptionKey: "Missing command: \(action)"])
        }
        return item
    }
    for (key, action) in [("w", "performClose:"), ("m", "performMiniaturize:"), ("h", "hide:"),
                          ("x", "cut:"), ("c", "copy:"), ("v", "paste:"), ("a", "selectAll:"), ("z", "undo:")] {
        _ = try command(key, action)
    }
    _ = try command("z", "redo:", [.command, .shift])
    _ = try command("h", "hideOtherApplications:", [.command, .option])
    _ = try command("f", "toggleFullScreen:", [.command, .control])
    let quit = try command("q", "terminate:")
    let probe = QuitProbe()
    let original = quit.target
    quit.target = probe
    defer { quit.target = original }
    guard original === app, let event = NSEvent.keyEvent(
        with: .keyDown, location: .zero, modifierFlags: .command, timestamp: 0, windowNumber: 0,
        context: nil, characters: "q", charactersIgnoringModifiers: "q", isARepeat: false, keyCode: 12
    ), app.mainMenu?.performKeyEquivalent(with: event) == true, probe.received else {
        throw NSError(domain: "SuzuSettings", code: 1, userInfo: [NSLocalizedDescriptionKey: "⌘Q 未到达退出命令"])
    }
}

private func checkLearnedWords() throws {
    struct CheckFailure: LocalizedError {
        let message: String
        var errorDescription: String? { message }
    }
    typealias A = LearnedActivityLayout
    let activity: [LearnedDay] = [.init(day: 20261224, count: 5), .init(day: 20261130, count: 1)]
    let bars = A.recentBars(activity, today: 20261224)
    guard bars.count == 30, bars.first?.day == 20261125, bars.last == .init(day: 20261224, count: 5, isToday: true),
          bars.first(where: { $0.day == 20261130 })?.count == 1 else { throw CheckFailure(message: "learning bars are wrong") }
    let grid = A.weekGrid(activity, weeks: 16, today: 20261224)   // 星期四；跨年、跨月照排
    guard grid.weeks == 16, grid.cells.count == 112, grid.cells.contains(.init(day: 20261224, column: 15, row: 3, count: 5, future: false)),
          grid.cells.contains(.init(day: 20261130, column: 12, row: 0, count: 1, future: false)), grid.cells.last?.future == true,
          A.weekGrid(activity, weeks: 16, today: 20270105).cells.contains(.init(day: 20270101, column: 14, row: 4, count: 0, future: false)),
          A.discreteTier(0, max: 5) == 0, A.discreteTier(1, max: 100) == 1, A.discreteTier(5, max: 5) == 4 else {
        throw CheckFailure(message: "learning calendar is wrong")
    }
    var picked = LearnedSelection()
    picked.set(["a", "b"], true)
    picked.set(["a"], false)
    guard picked.contains("b"), !picked.contains("a"), picked.count(total: 9) == 1 else { throw CheckFailure(message: "selection is wrong") }
    picked.setAll(true)
    guard picked.isEverything(in: LearnedFilter(sort: .count)), !picked.isEverything(in: LearnedFilter(query: "a")),
          !picked.isEverything(in: LearnedFilter(range: .recent(7))) else { throw CheckFailure(message: "select everything is wrong") }
    picked.set(["b"], false)
    guard !picked.isEverything(in: LearnedFilter()), picked.contains("z"), !picked.contains("b"), picked.count(total: 9) == 8, picked.marked == ["b"] else {
        throw CheckFailure(message: "select all is wrong")
    }
}

@MainActor
private func checkMappingSync(in parent: URL) throws {
    let dir = parent.appendingPathComponent("mapping-sync")
    _ = try SettingsBridge.saveEmojiEntries(userDataDir: dir, entries: [])
    try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
    let store = SettingsStore(userDataDir: dir, rimeDir: dir.appendingPathComponent("Rime")) { _ in }
    store.emojiEntries = [.init(key: "a", candidates: "甲")]
    let incoming = [SettingsBridge.EmojiEntry(key: "b", candidates: "乙")]
    _ = try SettingsBridge.saveEmojiEntries(userDataDir: dir, entries: incoming)
    store.saveEmoji()
    let blocked = store.emojiErrorText != nil && store.emojiEntries.first?.key == "a"
    store.reloadEmoji()
    guard blocked, store.emojiEntries.first?.key == "b" else {
        throw NSError(domain: "SuzuSettings", code: 1, userInfo: [NSLocalizedDescriptionKey: "旧编辑内容覆盖了同步映射"])
    }
}

@MainActor
private func checkAppearanceObservation(in dir: URL) throws {
    @MainActor final class Probe { var changed = false }
    let store = SettingsStore(userDataDir: dir, rimeDir: dir.appendingPathComponent("Rime")) { _ in }
    var broadcasts = 0
    let subscription = store.objectWillChange.sink { broadcasts += 1 }
    defer { subscription.cancel() }
    let preview = Probe()
    let speed = withObservationTracking {
        store.appearance.backgroundScrollSpeed
    } onChange: {
        MainActor.assumeIsolated { preview.changed = true }
    }
    store.appearance.backgroundScrollSpeed = speed + 1
    guard preview.changed, broadcasts == 0, store.appearance.backgroundScrollSpeed == speed + 1 else {
        throw NSError(domain: "SuzuSettings", code: 1, userInfo: [
            NSLocalizedDescriptionKey: "外观编辑应通知预览，不应刷新整个设置窗口"
        ])
    }
}

@MainActor
private func checkStarLayers() throws {
    let field = BreathingStars.Field(frame: CGRect(x: 0, y: 0, width: 180, height: 180))
    field.layoutSubtreeIfNeeded()
    let failure = NSError(domain: "SuzuSettings", code: 1, userInfo: [
        NSLocalizedDescriptionKey: "星图动画、主题更新或缩放异常"
    ])
    guard let stars = field.layer?.sublayers, stars.count == 4,
          stars.allSatisfy({ star in
              let pulse = star.animation(forKey: "pulse")
              let jump = star.animation(forKey: "jump") as? CAKeyframeAnimation
              return pulse?.duration == 1.6 && jump?.values?.count == 25
                  && jump?.beginTime == pulse?.beginTime && jump?.duration == 80
          }) else { throw failure }
    field.dark = true
    field.setFrameSize(CGSize(width: 90, height: 90))
    field.layoutSubtreeIfNeeded()
    guard let remaining = field.layer?.sublayers, remaining.count == 1,
          stars.contains(remaining[0]), abs((remaining[0].backgroundColor?.alpha ?? 0) - 0.28) < 0.001 else { throw failure }
}

@MainActor
private func checkInputFeatures(in parent: URL) throws {
    let dir = parent.appendingPathComponent(UUID().uuidString)
    try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
    var notifications: [Bool] = []
    let store = SettingsStore(userDataDir: dir, rimeDir: dir.appendingPathComponent("Rime")) {
        notifications.append($0)
    }
    let failure = NSError(domain: "SuzuSettings", code: 1, userInfo: [
        NSLocalizedDescriptionKey: "输入功能自动保存或部署通知异常"
    ])
    let pairs = store.fields.filter(\.isFuzzyPair)
    guard pairs.count == 3,
          let ai = store.fields.first(where: { $0.key == "llm_rerank/unified/fp" }),
          let emoji = store.fields.first(where: { $0.key == "emoji_defer_filter/min_position" }),
          let rank = store.fields.first(where: { $0.key == "llm_rerank/max_candidates" }) else { throw failure }

    store.setNumber(rank, 14)
    store.setBool(ai, true)
    store.setNumber(emoji, 8)
    for field in pairs { store.setBool(field, true) }
    let saved = try SettingsBridge.readValues(userDataDir: dir)
    guard store.isDirty, saved[rank.key] == rank.defaultValue, saved[ai.key] == .bool(true),
          saved[emoji.key] == .number(8), pairs.allSatisfy({ saved[$0.key] == .bool(true) }),
          notifications == [false, false, true, true, true] else { throw failure }
    store.resetToDefaults()
    // “恢复默认”不动自动保存的开关，只改回排序参数的草稿；放弃草稿后页面应与磁盘一致
    guard !store.isDirty, store.value(for: ai) == .bool(true), store.value(for: rank) == rank.defaultValue else { throw failure }
    store.reload()
    guard !store.isDirty else { throw failure }
    store.setBool(pairs[0], false)
    let restored = try SettingsBridge.readValues(userDataDir: dir)
    guard restored[pairs[0].key] == .bool(false), restored[pairs[1].key] == .bool(true),
          !store.isDirty, notifications.last == true else { throw failure }
    // 关掉增强开关会撤下已勾的音对，要部署；开关关着时改音对只保存
    store.setBool(ai, false)
    guard notifications.last == true else { throw failure }
    store.setBool(pairs[0], true)
    guard notifications.count == 8, notifications.last == false else { throw failure }
    // 桥接层会创建缺失的目录，改用同名普通文件模拟无法保存。
    try FileManager.default.removeItem(at: dir)
    try Data().write(to: dir)
    defer { try? FileManager.default.removeItem(at: dir) }
    store.setBool(ai, true)
    guard store.featureErrorText != nil, store.value(for: ai) == .bool(false),
          notifications.count == 8 else { throw failure }
}

/// 设置页与引导页共用的输入方式：切回双拼时恢复上次的方案，选形码时双拼方案不动，每次点选立即写入
@MainActor
private func checkInputScheme(in parent: URL) throws {
    let dir = parent.appendingPathComponent(UUID().uuidString)
    try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
    let keys = ["suzu.lastShuangpinScheme", "suzu.lastCodeScheme"], before = keys.map { UserDefaults.standard.object(forKey: $0) }
    keys.forEach { UserDefaults.standard.removeObject(forKey: $0) }
    defer { for (key, value) in zip(keys, before) { UserDefaults.standard.set(value, forKey: key) } }
    let tables = dir.appendingPathComponent("tables")
    try FileManager.default.createDirectory(at: tables, withIntermediateDirectories: true)
    try Data("schema:\n  schema_id: selfcheck\n  name: 自检\n".utf8).write(to: tables.appendingPathComponent("selfcheck.schema.yaml"))
    let store = SettingsStore(userDataDir: dir, rimeDir: dir.appendingPathComponent("Rime")) { _ in }
    func check(_ expected: Int) throws {
        guard let field = store.shuangpinField, store.shuangpinScheme(field) == expected,
              try SettingsBridge.readValues(userDataDir: dir)[field.key] == .number(Double(expected)) else {
            throw NSError(domain: "SuzuSettings", code: 1, userInfo: [NSLocalizedDescriptionKey: "拼音方式切换异常，应为 \(expected)"])
        }
    }
    try check(0)
    guard let field = store.shuangpinField else { return }
    store.useShuangpin(field, true); try check(1)
    store.setShuangpinScheme(field, 3); try check(3)
    store.useShuangpin(field, true); try check(3)
    store.useShuangpin(field, false); try check(0)
    store.useShuangpin(field, true); try check(3)
    guard let code = store.codeField, let index = code.values?.firstIndex(of: "selfcheck") else {
        throw NSError(domain: "SuzuSettings", code: 1, userInfo: [NSLocalizedDescriptionKey: "没有列出形码方案"])
    }
    func checkCode(_ mode: InputMode, _ scheme: String) throws {
        guard store.inputMode == mode, try SettingsBridge.readValues(userDataDir: dir)[code.key] == .string(scheme) else {
            throw NSError(domain: "SuzuSettings", code: 1, userInfo: [NSLocalizedDescriptionKey: "形码切换异常，应为 \(scheme)"])
        }
    }
    store.setInputMode(.code); store.setOption(code, index); try checkCode(.code, "selfcheck"); try check(3)
    store.setInputMode(.fullPinyin); try checkCode(.fullPinyin, ""); try check(0)
    store.setInputMode(.code); try checkCode(.code, "selfcheck"); try check(0)
    store.setInputMode(.shuangpin); try checkCode(.shuangpin, ""); try check(3)
}

/// 更新说明：解析 v1.8.0 原文的各类块，应用内截掉“下载”一节；预览数据不下载、不写更新状态
@MainActor
private func checkReleaseNotes(in parent: URL) throws {
    func fail(_ step: String) -> NSError {
        NSError(domain: "SuzuSettings", code: 1, userInfo: [NSLocalizedDescriptionKey: "更新说明解析异常：\(step)"])
    }
    let full = ReleaseNotes.parse(ReleaseNotes.sample)
    let trimmed = ReleaseNotes.parse(ReleaseNotes.trimmedForApp(ReleaseNotes.sample))
    let headings = trimmed.compactMap { if case .heading(2, let t) = $0 { return t } else { return nil } }
    guard headings == ["新增", "性能优化", "改进", "修复", "使用与升级说明"] else { throw fail("标题 \(headings)") }
    let lists = trimmed.compactMap { if case .list(false, let items) = $0 { return items } else { return nil } }
    guard lists.map(\.count) == [6, 4, 9], lists[0][0].hasPrefix("**GPU 加速（实验性）**") else { throw fail("列表 \(lists.map(\.count))") }
    let quoteBlocks = ReleaseNotes.parse("> **提示**\n>\n> 内容")
    guard quoteBlocks.count == 1, case .quote(let inner) = quoteBlocks[0], inner.count == 2 else {
        throw fail("引用")
    }
    let trimmedTables = trimmed.filter { if case .table = $0 { return true } else { return false } }
    guard trimmedTables.count == 1, !trimmed.contains(.rule),
          !headings.contains("下载") else {
        throw fail("应用内未截掉下载一节")
    }
    let fullTables = full.filter { if case .table = $0 { return true } else { return false } }
    guard fullTables.count == 2, let table = fullTables.last,
          case .table(let header, let rows) = table, header == ["平台", "版本", "安装包"], rows.count == 3,
          rows.allSatisfy({ $0.count == 3 }), full.contains(.rule) else { throw fail("表格") }
    let link = ReleaseNotes.inline("请参阅 [README](https://github.com/1zumiii/suzu-ime) 与 ![图](https://example.com/a.png)")
    guard link.runs.contains(where: { $0.link?.absoluteString == "https://github.com/1zumiii/suzu-ime" }),
          !link.runs.contains(where: { $0.link?.host == "example.com" }),
          String(link.characters).hasSuffix("与 图") else { throw fail("行内链接与图片") }
    let ordered = ReleaseNotes.parse("1. 甲\n2. 乙\n\n```\nx = 1\n```")
    guard ordered == [.list(ordered: true, items: ["甲", "乙"]), .code("x = 1")] else { throw fail("有序列表与代码块") }
    try checkReleaseNotesImages()

    let dir = parent.appendingPathComponent("update-preview-\(UUID().uuidString)")
    try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
    defer { try? FileManager.default.removeItem(at: dir) }
    let store = SettingsStore(userDataDir: dir, rimeDir: dir.appendingPathComponent("Rime")) { _ in }
    store.showUpdatePreview()
    guard store.showUpdateSheet, case .available(let rel) = store.updatePhase, rel.version > AppUpdater.currentVersion else {
        throw fail("预览弹窗")
    }
    store.downloadAndInstallUpdate(rel)
    guard store.updatePreviewNote != nil, case .available = store.updatePhase,
          !FileManager.default.fileExists(atPath: dir.appendingPathComponent(UpdateState.fileName).path) else {
        throw fail("预览不应下载或写状态")
    }
    // 下载出错后弹窗仍显示原版本，不变成空白
    store.lastUpdateRelease = rel
    store.updatePhase = .failed("x")
    guard store.updateSheetRelease == rel else { throw fail("出错后弹窗应保留版本说明") }
}

/// 把更新弹窗的内容离屏画成图片，供开发时核对排版（--render-update-preview <png>）
@MainActor
func renderUpdatePreview(to path: String) -> Int32 {
    _ = NSApplication.shared
    let dir = FileManager.default.temporaryDirectory.appendingPathComponent("suzu-update-render-\(UUID().uuidString)")
    defer { try? FileManager.default.removeItem(at: dir) }
    let store = SettingsStore(userDataDir: dir, rimeDir: dir.appendingPathComponent("Rime")) { _ in }
    store.showUpdatePreview()
    guard case .available(let rel) = store.updatePhase else { return 1 }
    let sheet = UpdateSheet(store: store, release: rel)
    let page = VStack(spacing: 0) {
        sheet.header
        Divider()
        // 文件名以 -full.png 结尾时不截掉“下载”一节，用来核对表格
        (path.hasSuffix("-full.png") ? ReleaseNotesView(blocks: ReleaseNotes.parse(rel.notes)) : ReleaseNotesView(markdown: rel.notes))
            .padding(.horizontal, 24).padding(.vertical, 16)
        Divider()
        sheet.footer
    }
    .frame(width: 620)
    .background(Color(nsColor: .windowBackgroundColor))
    let renderer = ImageRenderer(content: page)
    renderer.scale = 2
    guard let image = renderer.nsImage, let tiff = image.tiffRepresentation,
          let png = NSBitmapImageRep(data: tiff)?.representation(using: .png, properties: [:]) else { return 1 }
    do { try png.write(to: URL(fileURLWithPath: path)) } catch { return 1 }
    return 0
}

@MainActor
private func checkPleromaChoices(in parent: URL) throws {
    let user = parent.appendingPathComponent("pleroma-choices-\(UUID().uuidString)")
    let store = PleromaStore(userDataDir: user)
    store.refresh()
    let oldModels = try ModelLibrary.loadCatalog()
    let shared = store.models.filter { model in oldModels.contains { model.matches($0) } }
    guard Set(shared.map(\.id)) == Set(["pg100", "pg200"]),
          store.models.count == 7, store.presets.count == 5,
          let pair = store.combination, store.currentPreset?.id == "general",
          pair.a == "pg200", pair.b == "sophia", abs(pair.weightA - 0.4) < 0.005,
          store.missingModels(for: pair).map(\.id) == ["pg200", "sophia"],
          pair.replacing(.partner, with: "pg200").a == "sophia",
          !FileManager.default.fileExists(atPath: user.path) else {
        throw NSError(domain: "SuzuSettingsSelfCheck", code: 1,
                      userInfo: [NSLocalizedDescriptionKey: "Pleroma catalog choices, default pair or model deduplication differ"])
    }
    // 组合启用规则：缺资产时等用户确认下载；下载结束时只有等待的仍是这个组合才启用。
    // 以下路径都不应写入选择（用户目录保持不存在）
    let revised = PleromaCombination(a: pair.a, b: pair.b, weightA: 0.7)
    let missingIDs = ["pg200", "sophia"]
    let planned = store.plan(for: pair) == .download(missingIDs) && store.choose(pair) == .download(missingIDs)
    store.expectDownload(for: pair)
    store.downloadFinished(for: revised, succeeded: true)
    let keptForOther = store.awaitingDownload == pair
    store.supersedePendingDownload()
    store.downloadFinished(for: pair, succeeded: true)
    store.expectDownload(for: pair)
    store.downloadFinished(for: pair, succeeded: false)
    guard planned, keptForOther, store.awaitingDownload == nil, store.error == nil,
          !FileManager.default.fileExists(atPath: user.path) else {
        throw NSError(domain: "SuzuSettingsSelfCheck", code: 1,
                      userInfo: [NSLocalizedDescriptionKey: "Pleroma combination wrote a stale or unconfirmed choice"])
    }
}

func checkModelLibrary(in parent: URL) throws {
    struct CheckFailure: LocalizedError {
        let message: String
        var errorDescription: String? { message }
    }
    func check(_ condition: Bool, _ message: String) throws {
        guard condition else { throw CheckFailure(message: message) }
    }

    let fm = FileManager.default
    let isolated = parent.appendingPathComponent("model-check-\(UUID().uuidString)", isDirectory: true)
    try fm.createDirectory(at: isolated, withIntermediateDirectories: true)
    defer { try? fm.removeItem(at: isolated) }
    let userDataDir = isolated.appendingPathComponent("Suzu", isDirectory: true)
    let library = ModelLibrary(userDataDir: userDataDir)
    let catalog = try ModelLibrary.loadCatalog()
    let model = catalog[0]
    let selection = ModelLibrary.Selection.managed(model.directoryName)
    let legacyDir = isolated.appendingPathComponent("Rime", isDirectory: true)
    try fm.createDirectory(at: userDataDir, withIntermediateDirectories: true)
    try fm.createDirectory(at: legacyDir, withIntermediateDirectories: true)
    let legacy = ModelLibrary.Files(directory: legacyDir)
    let weights = Data("GGUF".utf8)
    let vocab = Data("词\n".utf8)
    try weights.write(to: legacy.weights)
    try vocab.write(to: legacy.vocab)
    try fm.createSymbolicLink(at: library.legacyFiles.weights, withDestinationURL: legacy.weights)
    try fm.createSymbolicLink(at: library.legacyFiles.vocab, withDestinationURL: legacy.vocab)
    try check(library.selection == .legacy && library.legacyFiles.isPresent, "legacy model pair not detected")
    try check(SettingsBridge.inspectStatus(userDataDir: userDataDir).modelIsSymlink, "legacy link not detected")

    let managedDir = library.root.appendingPathComponent(model.directoryName, isDirectory: true)
    try fm.createDirectory(at: managedDir, withIntermediateDirectories: true)
    let managed = ModelLibrary.Files(directory: managedDir)
    try weights.write(to: managed.weights)
    do {
        try library.select(selection)
        throw CheckFailure(message: "partial model replaced the current pair")
    } catch ModelLibrary.Failure.missing {}
    try check(library.selection == .legacy, "failed switch changed the selection")

    try vocab.write(to: managed.vocab)
    try library.select(selection)
    let status = SettingsBridge.inspectStatus(userDataDir: userDataDir)
    try check(library.selectedFiles?.weights == managed.weights && library.selectedFiles?.vocab == managed.vocab,
              "managed model and vocabulary did not resolve together")
    try check(status.modelExists && status.vocabExists && !status.modelIsSymlink, "diagnostics missed the selected pair")
    do {
        try library.remove(model)
        throw CheckFailure(message: "current model was deleted")
    } catch ModelLibrary.Failure.inUse {}

    try library.select(.disabled)
    try check(library.selectedFiles == nil && !SettingsBridge.inspectStatus(userDataDir: userDataDir).modelExists,
              "disabled model still visible as selected")
    try library.remove(model)
    try check(!library.containsFiles(for: model), "inactive model was not removed")

    try library.select(.legacy)
    let originalWeights = try Data(contentsOf: legacy.weights)
    let originalVocab = try Data(contentsOf: legacy.vocab)
    try check(library.legacyFiles.isPresent && originalWeights == weights && originalVocab == vocab,
              "model management modified the legacy files")

    let grammar = userDataDir.appendingPathComponent("wanxiang-lts-zh-hans.gram")
    try Data("fixture".utf8).write(to: grammar)
    try check(library.grammarEnabled, "existing grammar model was not recognized")
    try library.setGrammarEnabled(false)
    try check(!library.grammarEnabled && fm.fileExists(atPath: grammar.path),
              "disabling grammar removed the model file")
    try library.setGrammarEnabled(true)
    try check(library.grammarEnabled, "grammar model could not be enabled again")
    try library.setGrammarEnabled(false)
    try library.removeGrammar()
    try check(library.grammarSize == nil && !fm.fileExists(atPath: userDataDir.appendingPathComponent("suzu_grammar.yaml").path),
              "grammar model was not removed")
}

/// 假的下载服务器：按 Range 返回 206，可以让指定起点的一段第一次只发一半就断开，也可以不支持 Range。
private final class FakeRangeServer: URLProtocol {
    nonisolated(unsafe) static var payload = Data()
    nonisolated(unsafe) static var supportsRange = true
    nonisolated(unsafe) static var dropOnce: Set<Int64> = []
    nonisolated(unsafe) static var requests = 0
    static let lock = NSLock()

    override class func canInit(with request: URLRequest) -> Bool { request.url?.host == "range.test" }
    override class func canonicalRequest(for request: URLRequest) -> URLRequest { request }
    override func stopLoading() {}

    override func startLoading() {
        let url = request.url!
        let (payload, supportsRange) = Self.lock.withLock { () -> (Data, Bool) in
            Self.requests += 1
            return (Self.payload, Self.supportsRange)
        }
        let size = Int64(payload.count)
        guard supportsRange, let header = request.value(forHTTPHeaderField: "Range"),
              let bounds = Self.parse(header, size: size) else {
            client?.urlProtocol(self, didReceive: HTTPURLResponse(url: url, statusCode: 200, httpVersion: nil,
                headerFields: ["Content-Length": "\(size)"])!, cacheStoragePolicy: .notAllowed)
            client?.urlProtocol(self, didLoad: payload)
            client?.urlProtocolDidFinishLoading(self)
            return
        }
        let body = payload.subdata(in: Int(bounds.start)..<Int(bounds.end + 1))
        client?.urlProtocol(self, didReceive: HTTPURLResponse(url: url, statusCode: 206, httpVersion: nil, headerFields: [
            "Content-Range": "bytes \(bounds.start)-\(bounds.end)/\(size)",
            "Content-Length": "\(body.count)",
        ])!, cacheStoragePolicy: .notAllowed)
        let drop = Self.lock.withLock { Self.dropOnce.remove(bounds.start) != nil }
        if drop {
            client?.urlProtocol(self, didLoad: body.prefix(body.count / 2))
            client?.urlProtocol(self, didFailWithError: URLError(.networkConnectionLost))
            return
        }
        client?.urlProtocol(self, didLoad: body)
        client?.urlProtocolDidFinishLoading(self)
    }

    private static func parse(_ header: String, size: Int64) -> (start: Int64, end: Int64)? {
        guard header.hasPrefix("bytes=") else { return nil }
        let parts = header.dropFirst(6).split(separator: "-")
        guard parts.count == 2, let start = Int64(parts[0]), let end = Int64(parts[1]), start <= end, end < size else {
            return nil
        }
        return (start, end)
    }
}

/// 分段下载的离线自检：拼接正确、断线后续传、服务器不支持 Range 时让调用方退回单连接。
func checkRangeDownloader(in parent: URL) throws {
    struct CheckFailure: LocalizedError {
        let message: String
        var errorDescription: String? { message }
    }
    final class Box: @unchecked Sendable {
        var result: Result<Bool, Error> = .success(false)
        var lastReport: Int64 = 0
    }
    let configuration = URLSessionConfiguration.ephemeral
    configuration.protocolClasses = [FakeRangeServer.self]
    let size = 20 * 1_048_576
    var payload = Data(count: size)
    payload.withUnsafeMutableBytes { buffer in
        for index in stride(from: 0, to: size, by: 4096) { buffer[index] = UInt8(truncatingIfNeeded: index / 4096 &* 31) }
    }
    let destination = parent.appendingPathComponent("range-check-\(UUID().uuidString).bin")
    defer { try? FileManager.default.removeItem(at: destination) }

    func run(supportsRange: Bool, dropOnce: Set<Int64>) -> Box {
        FakeRangeServer.lock.withLock {
            FakeRangeServer.payload = payload
            FakeRangeServer.supportsRange = supportsRange
            FakeRangeServer.dropOnce = dropOnce
            FakeRangeServer.requests = 0
        }
        let box = Box()
        let done = DispatchSemaphore(value: 0)
        let downloader = RangeDownloader(url: URL(string: "https://range.test/model.gguf")!, size: Int64(size),
                                         configuration: configuration) { box.lastReport = max(box.lastReport, $0) }
        Task.detached {
            do { box.result = .success(try await downloader.run(to: destination)) } catch { box.result = .failure(error) }
            done.signal()
        }
        done.wait()
        return box
    }

    guard RangeDownloader.shouldSegment(size: Int64(size)) else { throw CheckFailure(message: "20 MB file not segmented") }
    let per = Int64(size) / 5
    let plain = run(supportsRange: true, dropOnce: [])
    guard case .success(true) = plain.result, try Data(contentsOf: destination) == payload,
          plain.lastReport == Int64(size) else {
        throw CheckFailure(message: "segmented download did not reassemble the file: \(plain.result)")
    }
    let resumed = run(supportsRange: true, dropOnce: [0, per * 2])
    let resumedRequests = FakeRangeServer.lock.withLock { FakeRangeServer.requests }
    guard case .success(true) = resumed.result, try Data(contentsOf: destination) == payload, resumedRequests == 7 else {
        throw CheckFailure(message: "interrupted segments were not resumed: \(resumed.result), \(resumedRequests) requests")
    }
    let unsupported = run(supportsRange: false, dropOnce: [])
    guard case .success(false) = unsupported.result, !FileManager.default.fileExists(atPath: destination.path) else {
        throw CheckFailure(message: "server without Range support did not fall back: \(unsupported.result)")
    }
}

/// 主词库更新的离线自检：本地造一个词库包 ZIP，走下载校验、解压和核心安装，确认用户目录里的下载版本生效。
func checkDictPackUpdate(in parent: URL) throws {
    struct CheckFailure: LocalizedError {
        let message: String
        var errorDescription: String? { "dict pack: \(message)" }
    }
    let fm = FileManager.default
    let root = parent.appendingPathComponent("dict-pack-check", isDirectory: true)
    try? fm.removeItem(at: root)
    defer { try? fm.removeItem(at: root) }
    let shared = root.appendingPathComponent("shared"), user = root.appendingPathComponent("user")
    let src = root.appendingPathComponent("src"), staging = root.appendingPathComponent("staging")
    for dir in [shared, user, src.appendingPathComponent("cn_dicts_frost")] {
        try fm.createDirectory(at: dir, withIntermediateDirectories: true)
    }
    let bundled = String(repeating: "a", count: 40), newer = String(repeating: "b", count: 40)
    try "pack\tfrost\ncommit\t\(bundled)\n".write(to: shared.appendingPathComponent("dict_pack.lock"), atomically: true, encoding: .utf8)
    try "patch:\n  schema/name: 白霜\n".write(to: shared.appendingPathComponent("suzu_pack.yaml"), atomically: true, encoding: .utf8)
    let pack = src.appendingPathComponent("cn_dicts_frost")
    try "---\nname: suzu\nimport_tables:\n  - cn_dicts_frost/base\n...\n".write(to: pack.appendingPathComponent("pack.main.yaml"), atomically: true, encoding: .utf8)
    try "pack\tfrost\ncommit\t\(newer)\n".write(to: pack.appendingPathComponent("pack.lock"), atomically: true, encoding: .utf8)
    try "---\nname: base\n...\n你好\tni hao\t1\n".write(to: pack.appendingPathComponent("base.dict.yaml"), atomically: true, encoding: .utf8)
    let zip = root.appendingPathComponent("frost.zip")
    let ditto = Process()
    ditto.executableURL = URL(fileURLWithPath: "/usr/bin/ditto")
    ditto.arguments = ["-c", "-k", src.path, zip.path]
    try ditto.run()
    ditto.waitUntilExit()
    let data = try Data(contentsOf: zip)
    let sha = SHA256.hash(data: data).map { String(format: "%02x", $0) }.joined()

    final class Box: @unchecked Sendable { var result: Result<URL, Error> = .failure(CocoaError(.fileNoSuchFile)) }
    func download(_ remote: DictStore.RemotePack) -> Result<URL, Error> {
        let box = Box(), done = DispatchSemaphore(value: 0)
        Task.detached {
            do { box.result = .success(try await DictStore.downloadPack(remote, into: staging)) } catch { box.result = .failure(error) }
            done.signal()
        }
        done.wait()
        return box.result
    }
    // 校验不过的不解压
    let repo = "https://github.com/gaboolic/rime-frost.git"
    guard DictStore.githubSlug(repo) == "gaboolic/rime-frost", DictStore.githubSlug("https://github.com/a/../b.git") == nil,
          DictStore.githubSlug("https://example.com/a/b.git") == nil else { throw CheckFailure(message: "repo slug") }
    let corrupt = DictStore.RemotePack(id: "frost", repo: repo, commit: newer, url: zip.absoluteString, sha256: String(repeating: "0", count: 64), size: data.count)
    guard case .failure = download(corrupt) else { throw CheckFailure(message: "bad checksum accepted") }
    try? fm.removeItem(at: staging)
    let remote = DictStore.RemotePack(id: "frost", repo: repo, commit: newer, url: zip.absoluteString, sha256: sha, size: data.count)
    let dir = try download(remote).get()
    let (status, json) = DictStore.raw { out in
        user.path.withCString { u in shared.path.withCString { s in dir.path.withCString { d in
            suzu_dict_pack_install_json(u, s, d, &out)
        } } }
    }
    guard status == SUZU_OK, json.contains("\"downloaded\":true"), json.contains(newer) else {
        throw CheckFailure(message: "install failed: \(status.rawValue) \(json)")
    }
    let main = try String(contentsOf: user.appendingPathComponent("rime_ice.dict.yaml"), encoding: .utf8)
    let patch = try String(contentsOf: user.appendingPathComponent("suzu_pack.yaml"), encoding: .utf8)
    guard main.hasPrefix("---\nname: rime_ice\n"), patch.contains("lexicon_dir: cn_dicts_frost"),
          fm.fileExists(atPath: user.appendingPathComponent("cn_dicts_frost/base.dict.yaml").path) else {
        throw CheckFailure(message: "installed files are wrong")
    }
}

/// 设置备份：导出后在另一个目录导入，只用临时目录，不发通知。
func checkSettingsBackup(in parent: URL) throws {
    struct CheckFailure: LocalizedError {
        let message: String
        var errorDescription: String? { "settings backup: \(message)" }
    }
    func check(_ condition: Bool, _ message: String) throws {
        if !condition { throw CheckFailure(message: message) }
    }
    let fm = FileManager.default
    let home = parent.appendingPathComponent("backup-home", isDirectory: true)
    let office = parent.appendingPathComponent("backup-office", isDirectory: true)
    try? fm.removeItem(at: home)
    try? fm.removeItem(at: office)
    defer { try? fm.removeItem(at: home); try? fm.removeItem(at: office) }
    try fm.createDirectory(at: home, withIntermediateDirectories: true)
    try fm.createDirectory(at: office, withIntermediateDirectories: true)

    try SettingsBridge.writeChanges(userDataDir: home, changes: [
        "recent_boost_filter/idx": .number(4), "llm_rerank/unified/fp": .bool(true), "suzu_fuzzy/nl": .bool(true),
    ])
    _ = try SettingsBridge.saveEmojiEntries(userDataDir: home, entries: [.init(key: "xiao", candidates: "😄 😆")])
    var look = AppearanceSettings.suzuDefault
    look.fontSize = 21
    try look.save(to: home)
    let data = try SettingsBackup.export(userDataDir: home)

    // 换一台：已有的映射被覆盖，外观、设置跟过去，模糊音规则变化要求重新部署
    _ = try SettingsBridge.saveEmojiEntries(userDataDir: office, entries: [.init(key: "old", candidates: "旧")])
    let summary = try SettingsBackup.apply(SettingsBackup.read(data), userDataDir: office)
    let values = try SettingsBridge.readValues(userDataDir: office)
    try check(values["recent_boost_filter/idx"] == .number(4), "backup setting not restored")
    try check(summary.skippedSettings == 0 && summary.fuzzyRulesChanged && summary.appearance && summary.mapping == 1,
              "backup summary \(summary)")
    let mapping = SettingsBridge.loadEmojiEntries(userDataDir: office)
    try check(mapping.map(\.key) == ["xiao"] && mapping.first?.candidates == "😄 😆", "backup mapping \(mapping)")
    try check(AppearanceSettings.load(from: office).fontSize == 21, "backup appearance not restored")

    // 超出范围、未知的项和另一平台的外观跳过，不让整份作废
    var root = try JSONSerialization.jsonObject(with: data) as! [String: Any]
    var settings = root["settings"] as! [String: Any]
    settings["recent_boost_filter/idx"] = 99
    settings["llm_rerank/max_candidates"] = 7
    settings["no/such_key"] = true
    root["settings"] = settings
    root["platform"] = "windows"
    root["appearance"] = ["font_size": 30]
    let mixed = try SettingsBackup.apply(
        SettingsBackup.read(JSONSerialization.data(withJSONObject: root)), userDataDir: office)
    let after = try SettingsBridge.readValues(userDataDir: office)
    try check(after["llm_rerank/max_candidates"] == .number(7) && after["recent_boost_filter/idx"] == .number(4),
              "partial backup values \(after)")
    try check(mixed.skippedSettings == 2 && mixed.appearanceFromOtherPlatform && !mixed.appearance, "partial summary \(mixed)")
    try check(AppearanceSettings.load(from: office).fontSize == 21, "foreign appearance imported")

    var rejected = false
    do { _ = try SettingsBackup.read(Data("{\"format\":\"other\"}".utf8)) } catch { rejected = true }
    try check(rejected, "foreign file accepted as backup")
}

/// 词库页的存储层：导入文本词表、改读音、启停、删除。只用临时目录，不发部署通知。
@MainActor
func checkDictStore(in parent: URL) throws {
    struct Failure: LocalizedError {
        let errorDescription: String?
    }
    func check(_ condition: Bool, _ message: String) throws {
        if !condition { throw Failure(errorDescription: "dicts: \(message)") }
    }
    let fm = FileManager.default
    let userDataDir = parent.appendingPathComponent("dicts-user", isDirectory: true)
    try? fm.removeItem(at: userDataDir)
    try fm.createDirectory(at: userDataDir, withIntermediateDirectories: true)
    guard let shared = DictStore.locateSharedData() else {
        throw Failure(errorDescription: "dicts: SharedSupport with cn_dicts not found next to the settings app")
    }
    let file = userDataDir.appendingPathComponent("测试词表.txt")
    try "星宫荔枝\txing gong li zhi\n野兽先辈\n重庆火锅\n还乐\n".write(to: file, atomically: true, encoding: .utf8)

    let store = DictStore(userDataDir: userDataDir, sharedDataDir: shared)
    try check(Set(store.addons.map(\.id)) == ["moegirl", "colloquial"], "addon catalog \(store.addons.map(\.id))")
    try check(store.addons.allSatisfy { $0.sha256.count == 64 && $0.size > 0 && $0.url.hasPrefix("https://") }, "addon catalog fields")
    store.notifiesInputMethod = false
    try check(store.dicts.isEmpty && store.error == nil, "fresh directory is not empty")
    store.applyPreview(DictStore.runPreview(user: userDataDir.path, shared: shared.path, path: file.path))
    guard let preview = store.preview else { throw Failure(errorDescription: "dicts: preview failed: \(store.error ?? "-")") }
    try check(preview.counts.total == 4 && preview.counts.from_file == 1, "preview counts \(preview.counts)")
    try check(preview.counts.low_confidence == 1 && preview.counts.certain == 3, "pending counts \(preview.counts)")
    try check(preview.name == "测试词表", "preview name \(preview.name)")

    // 手动校对：先导入已确定的，随后打开校对；非法读音被拒，回车确认后从列表移除
    store.commitPreview(name: "自检词库", mode: "supplement", pending: "review")
    try check(store.preview == nil && store.error == nil, "commit failed: \(store.error ?? "-")")
    try check(store.dicts.count == 1 && store.dicts[0].enabled && store.dicts[0].name == "自检词库", "list after commit")
    try check(store.dicts[0].pendingReview == 1 && store.reviewing?.id == store.dicts[0].id, "review not opened")
    try check(store.reviewEntries.map(\.word) == ["还乐"], "review entries \(store.reviewEntries.map(\.word))")
    let low = store.reviewEntries[0]
    try check(!store.setReading(low, to: "qqqq"), "invalid reading accepted")
    try check(store.setReading(low, to: "huan le"), "valid reading rejected: \(store.error ?? "-")")
    try check(store.reviewEntries.isEmpty && store.reviewMatched == 0, "fixed entry still listed")
    store.finishReview()
    try check(store.reviewing == nil && store.dicts[0].pendingReview == 0, "review not finished")
    try check(store.imported.count == 1 && store.addons.allSatisfy { store.installed($0) == nil }, "imported filter")
    try check((store.build?.next_entries ?? 0) > 0 && store.build?.state == "waiting", "build after commit \(String(describing: store.build))")

    let dict = store.dicts[0]
    store.setMode(dict, "common")
    try check(store.dicts.first?.mode == "common", "mode not changed")
    store.setEnabled(dict, false)
    try check(store.dicts.first?.enabled == false && store.build?.next_entries == 0, "disable not applied")
    store.delete(dict)
    try check(store.dicts.isEmpty && store.error == nil, "delete failed")
    try? fm.removeItem(at: userDataDir)
}
