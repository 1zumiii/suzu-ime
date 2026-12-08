// 设置 App 的无窗口自检（--check-settings），供 ctest 调用。
import AppKit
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
            "llm_rerank/stage2": .bool(false),
        ])
        let after = try SettingsBridge.readValues(userDataDir: dirURL)
        guard after["llm_rerank/max_candidates"] == .number(12),
              after["llm_rerank/stage2"] == .bool(false) else {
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
        try checkModelLibrary(in: dirURL)
        // 界面文案从 zh-Hans.lproj/Localizable.strings 读取；文件没打进包时这里会拿回占位值
        let probe = Bundle.main.localizedString(forKey: "排序参数已锁定", value: "\u{0}", table: nil)
        guard probe != "\u{0}" else {
            fputs("Localizable.strings missing from the app bundle\n", stderr)
            return 1
        }
        // 自检只读写临时目录，不发部署和外观通知：通知是全局的，会让正在运行的输入法重新部署
        print("SuzuSettings self-check passed: \(fields.count) fields, appearance, mappings and model library")
        return 0
    } catch {
        fputs("SuzuSettings self-check failed: \(error.localizedDescription)\n", stderr)
        return 1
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
    try library.removeGrammar()
    try check(library.grammarSize == nil && !library.grammarEnabled, "grammar model was not removed")

    let picked = isolated.appendingPathComponent("picked.gram")
    try Data(count: 1_048_576).write(to: picked)
    try library.importGrammar(from: picked)
    try check(library.grammarSize == 1_048_576 && fm.fileExists(atPath: picked.path),
              "picked grammar file was not copied")
    let wrong = isolated.appendingPathComponent("picked.txt")
    try Data(count: 1_048_576).write(to: wrong)
    do {
        try library.importGrammar(from: wrong)
        throw CheckFailure(message: "a non-.gram file was accepted as the grammar model")
    } catch ModelLibrary.Failure.grammarFile {}
}
