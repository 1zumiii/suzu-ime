import AppKit
import SwiftUI

@MainActor
final class ModelStore: ObservableObject {
    private struct Operation {
        let id = UUID()
        let title: String
        let target: String
        let downloading: Bool
    }

    @Published private var operation: Operation?
    @Published private(set) var progress: Double = 0
    @Published private(set) var cancelling = false
    @Published private(set) var selection: ModelLibrary.Selection = .legacy
    @Published private(set) var hasLegacy = false
    @Published private(set) var legacyModelID: String?
    @Published private(set) var identifyingLegacy = false
    @Published private(set) var hasCurrentFiles = false
    @Published private(set) var cached: Set<String> = []
    @Published private(set) var stored: Set<String> = []
    @Published private(set) var grammarSize: Int64?
    @Published private(set) var grammarEnabled = false
    @Published private(set) var feedback: String?
    @Published private(set) var error: String?
    private var task: Task<Void, Never>?
    private var identifyTask: Task<Void, Never>?

    let models: [CatalogModel]
    let catalogError: String?
    private let library: ModelLibrary
    var userDataDir: URL { library.userDataDir }

    init(userDataDir: URL, rimeDir: URL? = nil) {
        library = ModelLibrary(userDataDir: userDataDir, rimeDir: rimeDir)
        do {
            models = try ModelLibrary.loadCatalog()
            catalogError = nil
        } catch {
            models = []
            catalogError = ModelLibrary.Failure.catalog.errorDescription
        }
        refresh()
    }

    var isBusy: Bool { operation != nil }
    var recommendedModel: CatalogModel? { ModelLibrary.recommended(in: models) }
    static let grammarTarget = "grammar"
    static let combinationTarget = "pleroma-combination"

    /// 用户目录里那份模型（迁移时链接的或手动放入的）对应的名字。按校验值认出目录里的模型，认不出就叫自定义模型。
    var legacyTitle: String {
        if let model = models.first(where: { $0.id == legacyModelID }) { return model.title }
        return identifyingLegacy ? String(localized: "正在识别模型…") : String(localized: "自定义模型")
    }

    /// 用户目录里有一份没认出来的模型。认出来的那份直接算在对应的模型行里。
    var hasCustomLegacy: Bool { hasLegacy && legacyModelID == nil && !identifyingLegacy }

    var activeTitle: String? {
        switch selection {
        case .legacy:
            guard hasLegacy else { return nil }
            return legacyTitle
        case .disabled: return nil
        case .managed(let key): return models.first { $0.directoryName == key }?.title ?? key
        }
    }

    var operationTitle: String? {
        guard let operation else { return nil }
        if cancelling { return String(localized: "正在取消下载") }
        if !operation.downloading { return String(localized: "正在复制\(operation.title)") }
        if progress >= 1 { return String(localized: "正在校验\(operation.title)") }
        return String(localized: "正在下载\(operation.title)")
    }

    var isDownloading: Bool { operation?.downloading == true && progress < 1 }
    var canCancel: Bool { operation?.downloading == true && !cancelling }

    func refresh() {
        selection = library.selection
        hasLegacy = library.legacyFiles.isPresent
        hasCurrentFiles = library.selectedFiles?.isPresent == true
        cached = Set(models.filter { library.hasCached($0) }.map(\.id))
        stored = Set(models.filter { library.containsFiles(for: $0) }.map(\.id))
        grammarSize = library.grammarSize
        grammarEnabled = library.grammarEnabled
        guard hasLegacy else {
            identifyTask?.cancel()
            legacyModelID = nil
            identifyingLegacy = false
            return
        }
        // 校验值要读完整个文件，已认出的结果在文件没变时沿用。
        guard legacyModelID == nil, identifyTask == nil else { return }
        identifyingLegacy = true
        identifyTask = Task { [weak self, library, models] in
            let model = await Task.detached { await library.identifyLegacy(in: models) }.value
            guard !Task.isCancelled, let self else { return }
            self.legacyModelID = model?.id
            self.identifyingLegacy = false
            self.identifyTask = nil
        }
    }

    func isSelected(_ model: CatalogModel) -> Bool {
        selection == .managed(model.directoryName) || (selection == .legacy && hasLegacy && legacyModelID == model.id)
    }

    /// 这个模型已经在本机，不必下载：下载过，或者就是用户目录里那份。
    func isAvailable(_ model: CatalogModel) -> Bool {
        cached.contains(model.id) || (hasLegacy && legacyModelID == model.id)
    }

    func progressTitle(for target: String) -> String? {
        operation?.target == target ? operationTitle : nil
    }

    var grammarInstalled: Bool { grammarSize != nil }
    /// 选择语法模型文件时先打开的目录：鼠须管目录存在就从那里开始。
    var grammarPickerDirectory: URL? {
        guard let rimeDir = library.rimeDir, FileManager.default.fileExists(atPath: rimeDir.path) else { return nil }
        return rimeDir
    }

    func use(_ model: CatalogModel) {
        if legacyModelID == model.id && !cached.contains(model.id) {
            useLegacy()
            return
        }
        let library = library
        start(title: model.title, target: model.id, downloading: !cached.contains(model.id)) { progress in
            try await library.prepare(model, progress: progress)
        } finish: { store in
            store.select(.managed(model.directoryName), message: String(localized: "已切换到 \(model.title)。"))
        }
    }

    /// 只下载到本机，不切换（模型管理页用）
    func download(_ model: CatalogModel) {
        guard !cached.contains(model.id) else { return }
        let library = library
        start(title: model.title, target: model.id, downloading: true) { progress in
            try await library.prepare(model, progress: progress)
        } finish: { store in
            store.feedback = String(localized: "已下载 \(model.title)。")
        }
    }

    func downloadGrammar() {
        let library = library
        start(title: String(localized: "万象语法模型"), target: Self.grammarTarget, downloading: true) { progress in
            try await library.prepareGrammar(progress: progress)
        } finish: { store in
            store.didChangeGrammar(String(localized: "已下载并启用语法模型。"))
        }
    }

    func setGrammarEnabled(_ enabled: Bool) {
        guard !isBusy else { return }
        grammarChange(enabled ? String(localized: "已启用语法模型。") : String(localized: "已停用语法模型。")) {
            try library.setGrammarEnabled(enabled)
        }
    }

    func removeGrammar() {
        guard !isBusy else { return }
        grammarChange(String(localized: "已删除语法模型。")) {
            try library.removeGrammar()
        }
    }

    func importGrammar(from url: URL) {
        let library = library
        start(title: String(localized: "万象语法模型"), target: Self.grammarTarget, downloading: false) { _ in
            try library.importGrammar(from: url)
            try library.setGrammarEnabled(true)
        } finish: { store in
            store.didChangeGrammar(String(localized: "已复制并启用语法模型。"))
        }
    }

    private func grammarChange(_ message: String, action: () throws -> Void) {
        error = nil
        feedback = nil
        do {
            try action()
            didChangeGrammar(message)
        } catch {
            self.error = error.localizedDescription
        }
    }

    private func didChangeGrammar(_ message: String) {
        refresh()
        SettingsBridge.notifyDeploy()
        feedback = message
    }

    @discardableResult
    private func start(
        title: String,
        target: String,
        downloading: Bool,
        prepare: @escaping @Sendable (@escaping @Sendable (Double) -> Void) async throws -> Void,
        finish: @escaping @MainActor (ModelStore) -> Void,
        failed: (@MainActor (ModelStore) -> Void)? = nil
    ) -> Bool {
        guard !isBusy else { return false }
        let next = Operation(title: title, target: target, downloading: downloading)
        operation = next
        progress = 0
        error = nil
        feedback = nil
        task = Task { [weak self] in
            defer {
                self?.operation = nil
                self?.task = nil
                self?.cancelling = false
                self?.refresh()
            }
            do {
                try await prepare { [weak self] fraction in
                    Task { @MainActor in
                        guard let self, self.operation?.id == next.id else { return }
                        self.progress = max(self.progress, fraction)
                    }
                }
                try Task.checkCancellation()
                if let self { finish(self) }
            } catch {
                if Task.isCancelled {
                    self?.feedback = String(localized: "已取消下载。")
                } else {
                    self?.error = String(localized: "\(title)下载失败。\(error.localizedDescription)")
                }
                if let self { failed?(self) }
            }
        }
        return true
    }

    func cancel() {
        guard canCancel else { return }
        cancelling = true
        task?.cancel()
    }

    func download(_ model: PleromaModel, in pleroma: PleromaStore) {
        let downloads = pleroma.downloads
        start(title: model.title, target: "pleroma/\(model.id)", downloading: true) { progress in
            try await downloads.install(model, progress: progress)
        } finish: { _ in
            pleroma.refresh()
        }
    }

    /// 只负责下载和进度；下载结束后由 PleromaStore 决定是否启用（期间改过选择就不启用）
    func downloadForCombination(_ models: [PleromaModel], in pleroma: PleromaStore, use combination: PleromaCombination) {
        let downloads = pleroma.downloads
        let title = models.map(\.pickerTitle).joined(separator: "、")
        let started = start(title: title, target: Self.combinationTarget, downloading: true) { progress in
            try await downloads.install(models, progress: progress)
        } finish: { _ in
            pleroma.downloadFinished(for: combination, succeeded: true)
        } failed: { _ in
            pleroma.downloadFinished(for: combination, succeeded: false)
        }
        if started { pleroma.expectDownload(for: combination) }
    }

    func disable() {
        guard !isBusy else { return }
        select(.disabled, message: String(localized: "已停用 AI 排序。"))
    }

    func useLegacy() {
        guard !isBusy else { return }
        select(.legacy, message: String(localized: "已切换到 \(legacyTitle)。"))
    }

    func remove(_ model: CatalogModel) {
        guard !isBusy else { return }
        feedback = nil
        error = nil
        do {
            try library.remove(model)
            feedback = String(localized: "已删除 \(model.title) 的本地文件。")
            refresh()
        } catch {
            self.error = error.localizedDescription
        }
    }

    private func select(_ selection: ModelLibrary.Selection, message: String) {
        feedback = nil
        error = nil
        do {
            try library.select(selection)
            refresh()
            SettingsBridge.notifyDeploy()
            feedback = message
        } catch {
            self.error = error.localizedDescription
        }
    }
}
