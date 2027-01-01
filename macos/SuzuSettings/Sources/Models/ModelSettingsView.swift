import AppKit
import SwiftUI

// MARK: - 模型页

/// 推理模式：原初（Arche，一个模型）、交织（Syzygy，两个模型）、汇流（Henosis，两个模型加精排）
enum InferenceMode: Hashable {
    case single, syzygy, henosis
}

struct ModelSettingsView: View {
    private struct PendingDownload {
        let combination: PleromaCombination
        let models: [PleromaModel]
    }

    @ObservedObject var store: ModelStore
    @ObservedObject var pleroma: PleromaStore
    @ObservedObject var voice: VoiceStore
    @State private var showsManager = false
    @State private var pendingDownload: PendingDownload?
    /// 切到了交织或汇流，但组合的模型还没下载、没有启用：页面先停在这一档，由卡片上的蒙版提示下载
    @State private var previewMode: InferenceMode?
    @Environment(\.colorScheme) private var scheme

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 16) {
                // 仅在有下载进度、状态消息或错误时显示提示卡（启用 AI 排序开关已移至页眉右侧）
                if combinationProgress != nil
                    || pleroma.error != nil
                    || pleroma.loadFailed
                    || store.error != nil
                    || store.feedback != nil {
                    VStack(alignment: .leading, spacing: 8) {
                        ModelStatusMessage(store: store)
                        if let title = combinationProgress {
                            ModelProgressView(store: store, title: title, stopsDownload: true)
                        }
                        // 平时不显示加载状态（在“高级与诊断”里看），加载失败才提示
                        if let error = pleroma.error ?? (pleroma.loadFailed ? pleroma.statusText : nil) {
                            Label(error, systemImage: "exclamationmark.triangle")
                                .font(.caption)
                                .foregroundStyle(Color(nsColor: .systemRed))
                        }
                    }
                    .padding(.horizontal, 16)
                    .padding(.vertical, 12)
                    .background(surfaceCard)
                }

                // 推理模式：原初 / 交织 / 汇流
                InferenceDepthBar(
                    mode: Binding(get: { mode }, set: { setMode($0) }),
                    disabled: !aiEnabled || store.isBusy
                )

                // 主演进星卡（三态原地平滑生长）
                ContinuumInferenceCard(
                    tier: mode,
                    store: store,
                    pleroma: pleroma,
                    librarySingles: librarySingles,
                    chooseCombination: chooseCombination,
                    ennoiaReady: pleroma.refine && pleroma.statusOK,
                    missing: missing,
                    downloading: downloadingMissing,
                    downloadMissing: downloadMissing
                )
                .opacity(aiEnabled ? 1 : 0.55)
                .disabled(!aiEnabled || (store.isBusy && downloadingMissing == nil))

                if store.grammarInstalled {
                    VStack(alignment: .leading, spacing: 8) {
                        Text("语法模型")
                            .font(.caption.weight(.medium))
                            .foregroundStyle(.secondary)
                            .padding(.horizontal, 4)
                        GrammarModelRow(store: store)
                            .padding(.horizontal, 14)
                            .padding(.vertical, 10)
                            .background(surfaceCard)
                    }
                }

                if VoiceStore.available {
                    VStack(alignment: .leading, spacing: 8) {
                        Text("语音输入")
                            .font(.caption.weight(.medium))
                            .foregroundStyle(.secondary)
                            .padding(.horizontal, 4)
                        VoiceModelCard(store: voice)
                            .padding(.horizontal, 14)
                            .padding(.vertical, 10)
                            .background(surfaceCard)
                    }
                }

                // 底部存储入口
                VStack(alignment: .leading, spacing: 8) {
                    Text("存储")
                        .font(.caption.weight(.medium))
                        .foregroundStyle(.secondary)
                        .padding(.horizontal, 4)
                    Button {
                        showsManager = true
                    } label: {
                        HStack(spacing: 10) {
                            Image(systemName: "list.bullet.rectangle")
                                .font(.system(size: 13))
                                .foregroundStyle(HenosisPalette.purple)
                                .frame(width: 24, height: 24)
                                .background(HenosisPalette.purple.opacity(0.15), in: RoundedRectangle(cornerRadius: 6))
                            Text("管理已下载的模型")
                                .font(.system(size: 13))
                                .foregroundStyle(.primary)
                            if !installedSummary.isEmpty {
                                Text("· \(installedSummary)")
                                    .font(.caption)
                                    .foregroundStyle(.secondary)
                                    .lineLimit(1)
                            }
                            Spacer()
                            Image(systemName: "chevron.right")
                                .font(.caption.weight(.semibold))
                                .foregroundStyle(.secondary)
                        }
                        .padding(.horizontal, 14)
                        .padding(.vertical, 11)
                        .background(surfaceCard)
                        .contentShape(RoundedRectangle(cornerRadius: 12))
                    }
                    .buttonStyle(.plain)
                }
            }
            .settingsColumn()
            .padding(.top, 18)
            .padding(.bottom, 24)
        }
        .onAppear {
            store.refresh()
            pleroma.startWatching()
        }
        .onDisappear { pleroma.stopWatching() }
        .onChange(of: pleroma.isSyzygy) { _, active in
            if active { previewMode = nil }
        }
        .onChange(of: store.cached) { _, _ in pleroma.refresh() }
        .onChange(of: store.isBusy) { _, busy in
            if !busy { pleroma.refresh(); voice.refresh() }
        }
        .sheet(isPresented: $showsManager) {
            ModelManagerSheet(store: store, pleroma: pleroma, voice: voice) { showsManager = false }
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

    private var surfaceCard: some View {
        RoundedRectangle(cornerRadius: 12)
            .fill(scheme == .dark ? Color.white.opacity(0.04) : Color.white.opacity(0.82))
            .overlay(
                RoundedRectangle(cornerRadius: 12)
                    .strokeBorder(
                        scheme == .dark ? Color.white.opacity(0.08) : Color.black.opacity(0.07),
                        lineWidth: 0.75
                    )
            )
    }

    private var installedSummary: String {
        var names: [String] = []
        for m in pleroma.availableModels {
            if !names.contains(m.shortTitle) { names.append(m.shortTitle) }
        }
        if let refiner = pleroma.refiner, refiner.available { names.append(refiner.shortTitle) }
        return names.joined(separator: "、")
    }

    /// 当前模式还没下载的模型
    private var missing: [PleromaModel] {
        guard mode != .single, let combination = pleroma.combination else { return [] }
        return pleroma.downloadList(for: combination, henosis: mode == .henosis)
    }

    private var downloadingMissing: Double? {
        let targets = missing.map { "pleroma/\($0.id)" }
        guard !targets.isEmpty else { return nil }
        return (targets + [ModelStore.combinationTarget]).contains { store.progressTitle(for: $0) != nil } ? store.progress : nil
    }

    /// 组合的下载进度。卡片盖着蒙版时已经显示在蒙版上
    private var combinationProgress: String? {
        downloadingMissing == nil ? store.progressTitle(for: ModelStore.combinationTarget) : nil
    }

    private func downloadMissing() {
        guard !store.isBusy, missing.allSatisfy(\.canDownload), let combination = pleroma.combination else { return }
        let henosis = mode == .henosis
        pleroma.wantsHenosis = henosis
        // 两个模型已在用、只差 Ennoia：下载完打开精排即可。否则下载完启用整个组合
        if pleroma.isSyzygy, missing.count == 1, let refiner = pleroma.refiner, missing[0].id == refiner.id {
            store.download(refiner, in: pleroma)
        } else {
            store.downloadForCombination(missing, in: pleroma, use: henosis ? pleroma.tuned(combination) : combination)
        }
    }

    /// 共用的模型已经由上面的单模型列表显示。
    private var librarySingles: [PleromaModel] {
        pleroma.availableModels.filter { model in
            model.isGeneralist && model.owned && !store.models.contains { model.matches($0) }
        }
    }

    private var aiEnabled: Bool { InferenceStatus(store: store, pleroma: pleroma).enabled }
    private var activeMode: InferenceMode { InferenceStatus(store: store, pleroma: pleroma).mode }
    private var mode: InferenceMode { previewMode ?? activeMode }

    private func setMode(_ next: InferenceMode) {
        guard next != mode else { return }
        switch next {
        case .henosis:
            pleroma.wantsHenosis = true
            // 汇流不能调配比，进来时回到默认值
            if let combination = pleroma.combination { enter(.henosis, with: pleroma.tuned(combination)) }
        case .syzygy:
            pleroma.wantsHenosis = false
            if let combination = pleroma.combination { enter(.syzygy, with: combination) }
        case .single:
            previewMode = nil
            guard activeMode != .single else { return }
            if !pleroma.resumeSingle(), store.activeTitle == nil { store.useDefault() }
        }
    }

    /// 模型齐了就启用，没下载就先停在这一档，卡片上提示下载
    private func enter(_ next: InferenceMode, with combination: PleromaCombination) {
        guard !store.isBusy else { return }
        if case .download = pleroma.choose(combination), !pleroma.isSyzygy { previewMode = next }
    }

    private func chooseCombination(_ combination: PleromaCombination) {
        guard !store.isBusy else { return }
        if case .download = pleroma.choose(combination) {
            pendingDownload = PendingDownload(combination: combination,
                                              models: pleroma.downloadList(for: combination).filter(\.canDownload))
        }
    }

}

/// 单模型列表里的一行下载模型：已选中时打勾，在本机时“使用”，否则“下载”。
struct SingleCatalogRow: View {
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
    @ObservedObject var voice: VoiceStore
    let done: () -> Void

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            VStack(alignment: .leading, spacing: 4) {
                Text("模型管理")
                    .font(.title2.weight(.semibold))
                    .foregroundStyle(.primary)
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
                Section("组合与精排模型") {
                    ForEach(pleroma.models.filter { model in !store.models.contains { model.matches($0) } }) { model in
                        ManagerLibraryRow(store: store, pleroma: pleroma, model: model)
                    }
                    if let refiner = pleroma.refiner {
                        ManagerLibraryRow(store: store, pleroma: pleroma, model: refiner)
                    }
                }
                if voice.hasFiles {
                    Section("语音模型") { VoiceManagerRow(store: voice) }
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
                .foregroundStyle(.tint)
                .frame(width: 28, height: 28)
                .background(.tint.opacity(0.12), in: RoundedRectangle(cornerRadius: 7))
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
struct ModelRowLayout<Trailing: View>: View {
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
                                .foregroundStyle(.tint)
                                .padding(.horizontal, 6)
                                .padding(.vertical, 1)
                                .background(.tint.opacity(0.12), in: Capsule())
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

struct CustomModelRow: View {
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

/// 万象语法模型已不提供下载，只在装了的时候显示：先用黄色卡片提示可以移除，选了保留才显示开关。
struct GrammarModelRow: View {
    @ObservedObject var store: ModelStore
    /// 引导页的卡片不是表单行，自己留边距、画底色
    var inForm = true
    @Environment(\.colorScheme) private var colorScheme
    @AppStorage("models.keepsGrammar") private var keeps = false
    @State private var confirmsRemoval = false

    var body: some View {
        if inForm {
            // 表单行不支持自定底色，画一块铺满整张卡片的：10 是分组表单行的内边距
            row.background(RoundedRectangle(cornerRadius: 12, style: .continuous).fill(notice).padding(-10))
        } else {
            row.padding(.horizontal, 16).padding(.vertical, 10)
                .background(notice, in: UnevenRoundedRectangle(bottomLeadingRadius: 12, bottomTrailingRadius: 12))
        }
    }

    private var notice: Color { keeps ? .clear : Color.yellow.opacity(colorScheme == .dark ? 0.16 : 0.24) }

    private var row: some View {
        ModelRowLayout(store: store, target: ModelStore.grammarTarget, title: String(localized: "万象 LTS 简体中文"), detail: detail) {
            HStack(spacing: 8) {
                if keeps {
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
                    .controlSize(.mini)
                    .labelsHidden()
                } else {
                    Group {
                        Button("保留") { keeps = true }
                        Button("移除") { store.removeGrammar() }
                    }
                    .tint(colorScheme == .dark ? .yellow : Color(red: 0.55, green: 0.38, blue: 0))
                }
            }
            .disabled(store.isBusy)
        }
        .confirmationDialog("删除语法模型？", isPresented: $confirmsRemoval, titleVisibility: .visible) {
            Button("删除", role: .destructive) { store.removeGrammar() }
        } message: {
            Text("Suzu 不再提供这个模型的下载。")
        }
    }

    private var detail: String {
        let size = ByteCountFormatter.string(fromByteCount: store.grammarSize ?? 0, countStyle: .file)
        let state = store.grammarEnabled ? String(localized: "\(size) · 已启用") : String(localized: "\(size) · 已停用")
        return keeps ? state : state + "\n" + String(localized: "经过实验发现，万象对于 Suzu 来说已无收益，可安全移除。")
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
