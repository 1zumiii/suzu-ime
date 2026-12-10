import AppKit
import SwiftUI
import UniformTypeIdentifiers

// MARK: - 模型页

/// 推理模式：单个模型，或两个模型按权重组合（Syzygy）
enum InferenceMode: Hashable {
    case single, syzygy
}

struct ModelSettingsView: View {
    private struct PendingDownload {
        let combination: PleromaCombination
        let models: [PleromaModel]
    }

    @ObservedObject var store: ModelStore
    @ObservedObject var pleroma: PleromaStore
    @State private var showsManager = false
    @State private var pendingDownload: PendingDownload?

    var body: some View {
        Form {
            Section {
                Toggle("启用 AI 排序", isOn: Binding(get: { aiEnabled }, set: { setAI($0) }))
                    .disabled(store.isBusy)
                HStack {
                    Text("推理模式")
                    Spacer(minLength: 12)
                    InferenceModeSwitch(
                        mode: Binding(get: { mode }, set: { setMode($0) }),
                        disabled: !aiEnabled || store.isBusy
                    )
                }
                ModelStatusMessage(store: store)
                if let title = store.progressTitle(for: ModelStore.combinationTarget) {
                    ModelProgressView(store: store, title: title, stopsDownload: true)
                }
                if let error = pleroma.error {
                    Label(error, systemImage: "exclamationmark.triangle")
                        .foregroundStyle(Color(nsColor: .systemRed))
                }
            } header: {
                Text("AI 排序")
            }
            if mode == .syzygy {
                SyzygySection(store: pleroma, choose: chooseCombination)
                    .disabled(store.isBusy)
            } else {
                Section {
                    if let error = store.catalogError {
                        Label(error, systemImage: "exclamationmark.triangle")
                            .foregroundStyle(Color(nsColor: .systemRed))
                    }
                    ForEach(store.models) { model in
                        SingleCatalogRow(store: store, pleroma: pleroma, model: model,
                                         shared: pleroma.models.first { $0.matches(model) && $0.available })
                    }
                    ForEach(librarySingles) { model in
                        SingleLibraryRow(pleroma: pleroma, model: model, busy: store.isBusy)
                    }
                    if store.hasCustomLegacy {
                        CustomModelRow(store: store)
                    }
                } header: {
                    Text("AI 排序模型")
                } footer: {
                    Text("根据设备性能与输入需求选择模型。")
                }
            }
            Section {
                GrammarModelRow(store: store)
            } header: {
                Text("语法模型")
            } footer: {
                Text("改善整句组词效果，可与任意 AI 推理模式同时使用。")
            }
            Section {
                Button {
                    showsManager = true
                } label: {
                    HStack(spacing: 10) {
                        Image(systemName: "list.bullet.rectangle")
                            .foregroundStyle(Color.accentColor)
                            .frame(width: 20)
                        Text("管理已下载的模型")
                            .foregroundStyle(.primary)
                        Spacer()
                        Image(systemName: "chevron.right")
                            .font(.caption.weight(.semibold))
                            .foregroundStyle(.secondary)
                    }
                    .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
            } header: {
                Text("存储")
            }
        }
        .formStyle(.grouped)
        .onAppear {
            store.refresh()
            pleroma.startWatching()
        }
        .onDisappear { pleroma.stopWatching() }
        .onChange(of: store.cached) { _, _ in pleroma.refresh() }
        .onChange(of: store.isBusy) { _, busy in
            if !busy { pleroma.refresh() }
        }
        .sheet(isPresented: $showsManager) {
            ModelManagerSheet(store: store, pleroma: pleroma) { showsManager = false }
        }
        .alert("下载并使用模型？", isPresented: Binding(
            get: { pendingDownload != nil },
            set: { if !$0 { pendingDownload = nil } }
        ), presenting: pendingDownload) { pending in
            Button("下载并使用") {
                store.downloadForCombination(pending.models, in: pleroma, use: pending.combination)
            }
            Button("取消", role: .cancel) {}
        } message: { pending in
            let titles = pending.models.map(\.pickerTitle).joined(separator: "、")
            let bytes = pending.models.reduce(0) { $0 + $1.size + $1.vocab_size }
            let size = ByteCountFormatter.string(fromByteCount: bytes, countStyle: .file)
            Text("需要下载 \(titles)（约 \(size)）。下载完成后自动切换。")
        }
    }

    /// 共用的模型已经由上面的单模型列表显示。
    private var librarySingles: [PleromaModel] {
        pleroma.availableModels.filter { model in
            model.isGeneralist && model.owned && !store.models.contains { model.matches($0) }
        }
    }

    private var aiEnabled: Bool { pleroma.enabled || store.activeTitle != nil }

    private var mode: InferenceMode {
        if pleroma.enabled { return pleroma.mode == "fused" ? .syzygy : .single }
        if store.activeTitle != nil { return .single }
        return pleroma.mode == "fused" ? .syzygy : .single   // AI 关闭时显示上次的模式
    }

    private func setAI(_ on: Bool) {
        guard on else {
            pleroma.turnOff()
            store.disable()
            return
        }
        if pleroma.mode == "fused", let combination = pleroma.combination {
            chooseCombination(combination)
        } else if !pleroma.resumeSingle() {
            useDefaultCatalogModel()
        }
    }

    private func setMode(_ next: InferenceMode) {
        guard next != mode else { return }
        switch next {
        case .syzygy:
            if let combination = pleroma.combination { chooseCombination(combination) }
        case .single:
            if !pleroma.resumeSingle(), store.activeTitle == nil { useDefaultCatalogModel() }
        }
    }

    private func chooseCombination(_ combination: PleromaCombination) {
        guard !store.isBusy else { return }
        let missing = pleroma.missingModels(for: combination)
        if missing.isEmpty {
            pleroma.apply(combination)
        } else if missing.allSatisfy(\.canDownload) {
            pendingDownload = PendingDownload(combination: combination, models: missing)
        }
    }

    /// 没有选中的下载模型时：优先已在本机的推荐模型，其次任一已在本机的模型，都没有就下载推荐模型
    private func useDefaultCatalogModel() {
        if store.hasLegacy && store.legacyModelID == nil {
            store.useLegacy()
            return
        }
        let local = store.models.filter { store.isAvailable($0) }
        if let rec = store.recommendedModel, local.contains(where: { $0.id == rec.id }) {
            store.use(rec)
        } else if let first = local.first {
            store.use(first)
        } else if let rec = store.recommendedModel ?? store.models.first {
            store.use(rec)
        }
    }
}

/// 单模型列表里的一行下载模型：已选中时打勾，在本机时“使用”，否则“下载”。
private struct SingleCatalogRow: View {
    @ObservedObject var store: ModelStore
    @ObservedObject var pleroma: PleromaStore
    let model: CatalogModel
    let shared: PleromaModel?

    var body: some View {
        let selected = (!pleroma.enabled && store.isSelected(model))
            || (pleroma.isLibrarySingle && shared?.id == pleroma.idSingle)
        let inCatalog = store.isAvailable(model)
        let available = inCatalog || shared != nil
        ModelRowLayout(store: store, target: model.id, title: model.title,
                       badge: model.id == store.recommendedModel?.id ? String(localized: "推荐") : nil,
                       detail: available ? "\(model.sizeText) · \(String(localized: "已下载"))"
                                         : "\(model.sizeText) · \(String(localized: "未下载"))") {
            if selected {
                SelectedMark()
            } else {
                Button(available ? "使用" : "下载") {
                    if !inCatalog, let shared {
                        pleroma.useSingle(shared.id)
                    } else {
                        pleroma.yieldToCatalog()
                        store.use(model)
                    }
                }
                .disabled(store.isBusy)
            }
        }
    }
}

/// 单模型列表里的一行模型库通才
private struct SingleLibraryRow: View {
    @ObservedObject var pleroma: PleromaStore
    let model: PleromaModel
    let busy: Bool

    var body: some View {
        HStack(spacing: 12) {
            VStack(alignment: .leading, spacing: 3) {
                Text(model.title).font(.body.weight(.medium))
                Text(model.note.isEmpty ? String(localized: "已下载") : "\(model.note) · \(String(localized: "已下载"))")
                    .font(.callout)
                    .foregroundStyle(.secondary)
            }
            Spacer(minLength: 12)
            if pleroma.isLibrarySingle && pleroma.idSingle == model.id {
                SelectedMark()
            } else {
                Button("使用") { pleroma.useSingle(model.id) }
                    .disabled(busy)
            }
        }
        .padding(.vertical, 4)
    }
}

struct SelectedMark: View {
    var body: some View {
        Label("已选中", systemImage: "checkmark")
            .foregroundStyle(Color(nsColor: .systemGreen))
            .labelStyle(.titleAndIcon)
    }
}

// MARK: - 模型管理

struct ModelManagerSheet: View {
    @ObservedObject var store: ModelStore
    @ObservedObject var pleroma: PleromaStore
    let done: () -> Void

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            VStack(alignment: .leading, spacing: 4) {
                Text("模型管理")
                    .font(.title2.weight(.semibold))
                    .foregroundStyle(.primary)
                Text("模型文件独立于当前推理模式管理。")
                    .font(.subheadline)
                    .foregroundStyle(.secondary)
            }
            .padding([.horizontal, .top], 24)
            .padding(.bottom, 8)
            Form {
                Section("AI 排序模型") {
                    ForEach(store.models) { model in
                        ManagerCatalogRow(store: store, pleroma: pleroma, model: model,
                                          shared: pleroma.models.first { $0.matches(model) })
                    }
                }
                Section("联合推理模型") {
                    ForEach(pleroma.models.filter { model in !store.models.contains { model.matches($0) } }) { model in
                        ManagerLibraryRow(store: store, pleroma: pleroma, model: model)
                    }
                }
                ModelStatusMessage(store: store)
                if let error = pleroma.error {
                    Label(error, systemImage: "exclamationmark.triangle")
                        .foregroundStyle(.red)
                }
            }
            .formStyle(.grouped)
            HStack {
                Button("打开模型库文件夹") { pleroma.revealLibrary() }
                Spacer()
                Button("完成", action: done)
                    .keyboardShortcut(.defaultAction)
            }
            .padding([.horizontal, .bottom], 24)
            .padding(.top, 4)
        }
        .frame(width: 560, height: 600)
    }

}

private struct ManagerCatalogRow: View {
    @ObservedObject var store: ModelStore
    @ObservedObject var pleroma: PleromaStore
    let model: CatalogModel
    let shared: PleromaModel?
    @State private var confirmsRemoval = false

    var body: some View {
        let selected = (!pleroma.enabled && store.isSelected(model)) || (shared.map { pleroma.uses($0.id) } ?? false)
        let available = store.isAvailable(model) || shared?.available == true
        let stored = store.stored.contains(model.id)
        let libraryTarget = shared.map { "pleroma/\($0.id)" }
        let target = libraryTarget.flatMap { store.progressTitle(for: $0) == nil ? nil : $0 } ?? model.id
        ModelRowLayout(store: store, target: target, title: model.title,
                       detail: "\(model.sizeText) · \(available ? String(localized: "已下载") : String(localized: "未下载"))") {
            Group {
                if selected {
                    Button("已选中") {}.disabled(true)
                } else if stored || (shared?.available == true && shared?.owned == true) {
                    Button("删除") { confirmsRemoval = true }
                } else if !available {
                    if let shared, shared.canDownload {
                        Button(pleroma.downloads.hasPartial(shared) ? "继续下载" : "下载") {
                            store.download(shared, in: pleroma)
                        }
                    } else {
                        Button("下载") { store.download(model) }
                    }
                }
            }
            .disabled(store.isBusy)
        }
        .confirmationDialog("删除 \(model.title)？", isPresented: $confirmsRemoval, titleVisibility: .visible) {
            Button("删除", role: .destructive) {
                if !stored, let shared {
                    pleroma.remove(shared)
                } else {
                    store.remove(model)
                    pleroma.refresh()
                }
            }
        } message: {
            Text("再次使用时需要重新下载。")
        }
    }
}

private struct ManagerLibraryRow: View {
    @ObservedObject var store: ModelStore
    @ObservedObject var pleroma: PleromaStore
    let model: PleromaModel
    @State private var confirmsRemoval = false

    var body: some View {
        ModelRowLayout(store: store, target: "pleroma/\(model.id)", title: model.title, detail: detail) {
            Group {
                if model.available {
                    if model.owned && !inUse {
                        Button("删除") { confirmsRemoval = true }
                    }
                } else if model.canDownload {
                    Button(pleroma.downloads.hasPartial(model) ? "继续下载" : "下载") {
                        store.download(model, in: pleroma)
                    }
                }
            }
            .disabled(store.isBusy)
        }
        .confirmationDialog("删除 \(model.title)？", isPresented: $confirmsRemoval, titleVisibility: .visible) {
            Button("删除", role: .destructive) { pleroma.remove(model) }
        } message: {
            Text("再次使用时需要重新下载。")
        }
    }

    private var inUse: Bool {
        pleroma.uses(model.id)
    }

    private var detail: String {
        let state: String
        if inUse { state = String(localized: "正在使用") }
        else if model.available && !model.owned { state = String(localized: "共用 AI 排序模型的文件") }
        else if model.available { state = String(localized: "已下载") }
        else { state = String(localized: "未下载") }
        return model.note.isEmpty ? state : "\(model.note) · \(state)"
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
                ModelProgressView(store: store, title: title, stopsDownload: target.hasPrefix("pleroma/"))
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
                    Button("从文件选择…") { pickGrammarFile() }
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

    /// 已有万象语法模型文件（比如鼠须管目录里那份）时，选中它复制进来，不必重新下载。
    private func pickGrammarFile() {
        let panel = NSOpenPanel()
        panel.title = String(localized: "选择万象语法模型")
        panel.message = String(localized: "选择 wanxiang-lts-zh-hans.gram。文件会复制到 Suzu 的目录，原文件不变。")
        panel.allowedContentTypes = [UTType(filenameExtension: "gram") ?? .data]
        panel.allowsMultipleSelection = false
        panel.canChooseDirectories = false
        panel.directoryURL = store.grammarPickerDirectory
        guard panel.runModal() == .OK, let url = panel.url else { return }
        store.importGrammar(from: url)
    }

    private var detail: String {
        if let size = store.grammarSize {
            let text = ByteCountFormatter.string(fromByteCount: size, countStyle: .file)
            return store.grammarEnabled ? String(localized: "\(text) · 已启用") : String(localized: "\(text) · 已停用")
        }
        let text = ByteCountFormatter.string(fromByteCount: ModelLibrary.grammarApproxSize, countStyle: .file)
        return String(localized: "约 \(text) · 未下载")
    }
}

struct ModelProgressView: View {
    @ObservedObject var store: ModelStore
    let title: String
    var stopsDownload = false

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
                    Button(stopsDownload ? "停止" : "取消") { store.cancel() }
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
