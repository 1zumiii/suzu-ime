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
    @Published private(set) var squirrelGrammarSize: Int64?
    @Published private(set) var grammarLinkedToSquirrel = false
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
    /// Mac 的算力足够跑 PG100，统一推荐它（Android 只在支持 i8mm 的设备上推荐 PG100）。
    var recommendedModel: CatalogModel? { models.first { $0.id == "PG100" } ?? models.first }
    static let grammarTarget = "grammar"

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
        squirrelGrammarSize = library.squirrelGrammarSize
        grammarLinkedToSquirrel = library.grammarLinkedToSquirrel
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
    var grammarCanReuseSquirrel: Bool { grammarSize == nil && squirrelGrammarSize != nil }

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

    func importSquirrelGrammar() {
        let library = library
        start(title: String(localized: "万象语法模型"), target: Self.grammarTarget, downloading: false) { _ in
            try library.importSquirrelGrammar()
            try library.setGrammarEnabled(true)
        } finish: { store in
            store.didChangeGrammar(String(localized: "已从鼠须管复制语法模型并启用。"))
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

    private func start(
        title: String,
        target: String,
        downloading: Bool,
        prepare: @escaping @Sendable (@escaping @Sendable (Double) -> Void) async throws -> Void,
        finish: @escaping @MainActor (ModelStore) -> Void
    ) {
        guard !isBusy else { return }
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
            }
        }
    }

    func cancel() {
        guard canCancel else { return }
        cancelling = true
        task?.cancel()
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

// MARK: - 模型页

struct ModelSettingsView: View {
    @ObservedObject var store: ModelStore

    var body: some View {
        Form {
            Section {
                ModelSummaryRow(symbol: "sparkles", title: String(localized: "AI 排序"),
                                value: store.activeTitle ?? String(localized: "未启用"),
                                active: store.activeTitle != nil && store.hasCurrentFiles)
                ModelSummaryRow(symbol: "text.word.spacing", title: String(localized: "语法模型"),
                                value: grammarSummary, active: store.grammarEnabled)
                ModelStatusMessage(store: store)
            }
            Section {
                if let error = store.catalogError {
                    Label(error, systemImage: "exclamationmark.triangle")
                        .foregroundStyle(Color(nsColor: .systemRed))
                }
                ForEach(store.models) { model in
                    CatalogModelRow(store: store, model: model)
                }
                if store.hasCustomLegacy {
                    CustomModelRow(store: store)
                }
            } header: {
                Text("AI 排序模型")
            } footer: {
                Text("按上文给候选重新排序。下载的模型留在本机，切换时不用重新下载。")
            }
            Section {
                GrammarModelRow(store: store)
            } header: {
                Text("语法模型")
            } footer: {
                Text("帮助 Rime 把整句拼音组成更通顺的句子，可以和 AI 排序同时启用。")
            }
        }
        .formStyle(.grouped)
        .onAppear { store.refresh() }
    }

    private var grammarSummary: String {
        guard store.grammarInstalled else { return String(localized: "未安装") }
        return store.grammarEnabled ? String(localized: "万象 LTS，已启用") : String(localized: "已停用")
    }
}

/// 页面顶部的状态行。状态同时用图标和文字表示，不只靠颜色。
struct ModelSummaryRow: View {
    let symbol: String
    let title: String
    let value: String
    let active: Bool

    var body: some View {
        HStack(spacing: 12) {
            Image(systemName: symbol)
                .font(.system(size: 13, weight: .medium))
                .foregroundStyle(Color.accentColor)
                .frame(width: 28, height: 28)
                .background(Color.accentColor.opacity(0.12), in: RoundedRectangle(cornerRadius: 7))
                .accessibilityHidden(true)
            Text(title)
            Spacer(minLength: 12)
            Label(value, systemImage: active ? "checkmark.circle.fill" : "minus.circle")
                .foregroundStyle(active ? Color(nsColor: .systemGreen) : .secondary)
                .labelStyle(TrailingIconLabelStyle())
        }
        .accessibilityElement(children: .combine)
    }
}

private struct TrailingIconLabelStyle: LabelStyle {
    func makeBody(configuration: Configuration) -> some View {
        HStack(spacing: 6) {
            configuration.title.foregroundStyle(.primary)
            configuration.icon
        }
    }
}

/// 一行模型：名称、大小与状态、右侧操作；正在下载或复制时在行内显示进度。
private struct ModelRowLayout<Trailing: View>: View {
    @ObservedObject var store: ModelStore
    let target: String
    let title: String
    var badge: String?
    let detail: String
    @ViewBuilder let trailing: () -> Trailing

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            HStack(spacing: 12) {
                VStack(alignment: .leading, spacing: 3) {
                    HStack(spacing: 6) {
                        Text(title).font(.body.weight(.medium))
                        if let badge {
                            Text(badge)
                                .font(.caption.weight(.medium))
                                .foregroundStyle(Color.accentColor)
                                .padding(.horizontal, 6)
                                .padding(.vertical, 1)
                                .background(Color.accentColor.opacity(0.12), in: Capsule())
                        }
                    }
                    Text(detail)
                        .font(.callout)
                        .foregroundStyle(.secondary)
                        .monospacedDigit()
                        .fixedSize(horizontal: false, vertical: true)
                }
                Spacer(minLength: 12)
                if store.progressTitle(for: target) == nil {
                    trailing()
                }
            }
            if let title = store.progressTitle(for: target) {
                ModelProgressView(store: store, title: title)
            }
        }
        .padding(.vertical, 4)
    }
}

struct CatalogModelRow: View {
    @ObservedObject var store: ModelStore
    let model: CatalogModel
    @State private var confirmsRemoval = false

    var body: some View {
        let selected = store.isSelected(model)
        let available = store.isAvailable(model)
        let stored = store.stored.contains(model.id)
        ModelRowLayout(store: store, target: model.id, title: model.title,
                       badge: model.id == store.recommendedModel?.id ? String(localized: "推荐") : nil,
                       detail: detail(selected: selected, available: available, stored: stored)) {
            HStack(spacing: 8) {
                if stored && !selected {
                    Button {
                        confirmsRemoval = true
                    } label: {
                        Image(systemName: "trash")
                    }
                    .buttonStyle(.borderless)
                    .help("删除本地文件")
                    .accessibilityLabel("删除 \(model.title)")
                }
                if selected {
                    Button("停用") { store.disable() }
                } else {
                    Button(available ? "使用" : "下载") { store.use(model) }
                }
            }
            .disabled(store.isBusy)
        }
        .confirmationDialog("删除 \(model.title)？", isPresented: $confirmsRemoval, titleVisibility: .visible) {
            Button("删除", role: .destructive) { store.remove(model) }
        } message: {
            Text("再次使用时需要重新下载。")
        }
    }

    private func detail(selected: Bool, available: Bool, stored: Bool) -> String {
        let state: String
        if selected { state = String(localized: "正在使用") }
        else if available { state = String(localized: "已在本机") }
        else if stored { state = String(localized: "文件不完整，请重新下载") }
        else { state = String(localized: "未下载") }
        return "\(model.sizeText) · \(state)"
    }
}

/// 用户目录里放了一份认不出的模型（不在可下载列表中）。
private struct CustomModelRow: View {
    @ObservedObject var store: ModelStore

    var body: some View {
        let selected = store.selection == .legacy
        ModelRowLayout(store: store, target: "custom", title: String(localized: "自定义模型"),
                       detail: selected ? String(localized: "Suzu 目录中的 suzu.gguf · 正在使用") : String(localized: "Suzu 目录中的 suzu.gguf")) {
            Button(selected ? "停用" : "使用") {
                selected ? store.disable() : store.useLegacy()
            }
            .disabled(store.isBusy)
        }
    }
}

struct GrammarModelRow: View {
    @ObservedObject var store: ModelStore
    @State private var confirmsRemoval = false

    var body: some View {
        ModelRowLayout(store: store, target: ModelStore.grammarTarget, title: String(localized: "万象 LTS 简体中文"), detail: detail) {
            HStack(spacing: 8) {
                if store.grammarInstalled {
                    Button {
                        confirmsRemoval = true
                    } label: {
                        Image(systemName: "trash")
                    }
                    .buttonStyle(.borderless)
                    .help("删除本地文件")
                    .accessibilityLabel("删除语法模型")
                    Toggle("启用语法模型", isOn: Binding(
                        get: { store.grammarEnabled },
                        set: { store.setGrammarEnabled($0) }
                    ))
                    .toggleStyle(.switch)
                    .labelsHidden()
                } else {
                    if store.grammarCanReuseSquirrel {
                        Button("从鼠须管复制") { store.importSquirrelGrammar() }
                    }
                    Button("下载") { store.downloadGrammar() }
                }
            }
            .disabled(store.isBusy)
        }
        .confirmationDialog("删除语法模型？", isPresented: $confirmsRemoval, titleVisibility: .visible) {
            Button("删除", role: .destructive) { store.removeGrammar() }
        } message: {
            Text("只想暂时不用时，关闭开关即可。删除后再次使用需要重新下载。")
        }
    }

    private var detail: String {
        if let size = store.grammarSize {
            let text = ByteCountFormatter.string(fromByteCount: size, countStyle: .file)
            return store.grammarEnabled ? String(localized: "\(text) · 已启用") : String(localized: "\(text) · 已停用")
        }
        if let size = store.squirrelGrammarSize {
            let text = ByteCountFormatter.string(fromByteCount: size, countStyle: .file)
            return String(localized: "鼠须管目录中已有这个模型（\(text)），可以直接复制")
        }
        let text = ByteCountFormatter.string(fromByteCount: ModelLibrary.grammarApproxSize, countStyle: .file)
        return String(localized: "约 \(text) · 未下载")
    }
}

struct ModelProgressView: View {
    @ObservedObject var store: ModelStore
    let title: String

    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            HStack {
                Text(title).font(.callout)
                Spacer()
                if store.isDownloading && !store.cancelling {
                    Text(store.progress.formatted(.percent.precision(.fractionLength(0))))
                        .font(.callout)
                        .monospacedDigit()
                        .foregroundStyle(.secondary)
                }
                if store.canCancel {
                    Button("取消") { store.cancel() }
                        .controlSize(.small)
                }
            }
            if store.isDownloading && !store.cancelling {
                ProgressView(value: store.progress)
                    .accessibilityLabel(title)
            } else {
                ProgressView()
                    .progressViewStyle(.linear)
                    .accessibilityLabel(title)
            }
        }
    }
}

/// 最近一次操作的结果。出错时说明原因，成功时简短确认。
struct ModelStatusMessage: View {
    @ObservedObject var store: ModelStore

    var body: some View {
        if let error = store.error {
            Label(error, systemImage: "exclamationmark.triangle")
                .foregroundStyle(Color(nsColor: .systemRed))
                .textSelection(.enabled)
                .fixedSize(horizontal: false, vertical: true)
        } else if let feedback = store.feedback {
            Label(feedback, systemImage: "checkmark.circle")
                .foregroundStyle(.secondary)
        }
    }
}
