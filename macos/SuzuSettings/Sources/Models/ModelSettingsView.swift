import AppKit
import SwiftUI
import UniformTypeIdentifiers

// MARK: - 模型页

struct ModelSettingsView: View {
    @ObservedObject var store: ModelStore
    @StateObject private var pleroma = PleromaStore()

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
            PleromaSection(store: pleroma)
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
