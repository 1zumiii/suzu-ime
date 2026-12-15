import AppKit
import SwiftUI
import UniformTypeIdentifiers

// MARK: - 词库页（ime-151）

struct DictsView: View {
    @ObservedObject var store: DictStore
    @State private var pendingDelete: DictStore.Dict?

    @State private var renaming: DictStore.Dict?
    @State private var details: DictStore.Dict?
    @State private var showingDeletedWords = false

    var body: some View {
        Form {
            Section {
                BuiltinMainRow(store: store)
                ForEach(store.addons) { addon in
                    AddonRow(store: store, addon: addon)
                }
            } header: {
                Text("内置词库")
            } footer: {
                VStack(alignment: .leading, spacing: 4) {
                    if let error = store.packError { ErrorText(error) }
                    if let error = store.addonError { ErrorText(error) }
                }
            }
            Section {
                if store.imported.isEmpty {
                    Text("还没有导入词库。支持 Rime 词库（.dict.yaml）、搜狗细胞词库（.scel）和文本词表（.txt）。")
                        .foregroundStyle(.secondary)
                } else {
                    ForEach(store.imported) { dict in
                        DictRow(store: store, dict: dict,
                                onRename: { renaming = dict },
                                onDetails: { details = dict },
                                onDelete: { pendingDelete = dict })
                    }
                }
            } header: {
                HStack(spacing: 6) {
                    Text("外部词库")
                    ExperimentalBadge()
                    Spacer()
                    importButton
                }
            } footer: {
                VStack(alignment: .leading, spacing: 4) {
                    if let error = store.error { ErrorText(error) }
                    if let summary = store.buildSummary { BuildStatus(store: store, text: summary) }
                }
            }
            Section {
                HStack(spacing: 12) {
                    DictIcon(symbol: "trash.slash")
                    VStack(alignment: .leading, spacing: 2) {
                        Text("小黑屋")
                        Text("查找并恢复通过快捷键删除的用户词条。")
                            .font(.caption)
                            .foregroundStyle(.secondary)
                    }
                    Spacer()
                    Button("查找与恢复") {
                        showingDeletedWords = true
                    }
                    .fixedSize()
                }
            } header: {
                Text("已删除的词")
            }
        }
        .formStyle(.grouped)
        .sheet(isPresented: $showingDeletedWords) {
            DeletedWordsSheet(userDataDir: store.userDataDir)
        }
        .onAppear {
            store.refresh()
            store.refreshPackStatus()
            store.checkPackUpdate(quiet: true)
        }
        .sheet(item: Binding(get: { store.preview }, set: { if $0 == nil { store.cancelPreview() } })) { preview in
            DictImportSheet(store: store, preview: preview)
        }
        .sheet(item: Binding(get: { store.reviewing }, set: { if $0 == nil { store.finishReview() } })) { dict in
            ReadingReviewSheet(store: store, dict: dict)
        }
        .sheet(item: $details) { dict in
            DictDetailsSheet(dict: dict)
        }
        .sheet(item: $renaming) { dict in
            RenameSheet(dict: dict) { name in
                if name != dict.name { store.rename(dict, name) }
            }
        }
        .confirmationDialog(
            "删除词库“\(pendingDelete?.name ?? "")”？",
            isPresented: Binding(get: { pendingDelete != nil }, set: { if !$0 { pendingDelete = nil } }),
            titleVisibility: .visible
        ) {
            Button("删除", role: .destructive) {
                if let dict = pendingDelete { store.delete(dict) }
                pendingDelete = nil
            }
        } message: {
            Text("只想暂时不用时，关闭开关即可。删除后要用需重新导入原文件。")
        }
    }

    private var importButton: some View {
        Button {
            pickFile()
        } label: {
            if store.busy {
                ProgressView().controlSize(.small)
            } else {
                Label("导入词库…", systemImage: "plus")
            }
        }
        .controlSize(.small)
        .disabled(store.busy || store.sharedDataDir == nil)
    }

    private func pickFile() {
        let panel = NSOpenPanel()
        panel.title = String(localized: "选择要导入的词库")
        panel.allowedContentTypes = ["yaml", "scel", "txt"].compactMap { UTType(filenameExtension: $0) } + [.plainText]
        panel.allowsMultipleSelection = false
        panel.canChooseDirectories = false
        guard panel.runModal() == .OK, let url = panel.url else { return }
        store.previewFile(url)
    }
}

struct ExperimentalBadge: View {
    var body: some View {
        Text("实验性")
            .font(.caption2.weight(.semibold))
            .foregroundStyle(Color(nsColor: .systemOrange))
            .padding(.horizontal, 6)
            .padding(.vertical, 1)
            .background(Color(nsColor: .systemOrange).opacity(0.14), in: Capsule())
            .accessibilityLabel("实验性功能")
    }
}

private struct ErrorText: View {
    let text: String
    init(_ text: String) { self.text = text }

    var body: some View {
        Label(text, systemImage: "exclamationmark.triangle.fill")
            .foregroundStyle(Color(nsColor: .systemRed))
    }
}

/// 分组底部的编译状态：平时是一行浅色文字，编译中或出错时才突出
private struct BuildStatus: View {
    @ObservedObject var store: DictStore
    let text: String

    var body: some View {
        HStack(spacing: 6) {
            if store.isBuilding {
                ProgressView().controlSize(.mini)
            } else {
                Image(systemName: store.buildNeedsAttention ? "exclamationmark.circle.fill" : "checkmark.circle")
                    .foregroundStyle(store.buildNeedsAttention ? Color(nsColor: .systemOrange) : Color(nsColor: .systemGreen))
            }
            Text(text).foregroundStyle(store.buildNeedsAttention ? .primary : .secondary)
        }
        .help("不含白霜里已有的词；多个词库里重复的词只算一次。")
    }
}

/// 每行左侧的图标
private struct DictIcon: View {
    let symbol: String

    var body: some View {
        Image(systemName: symbol)
            .font(.system(size: 14))
            .foregroundStyle(.secondary)
            .frame(width: 30, height: 30)
            .background(Color.secondary.opacity(0.1), in: RoundedRectangle(cornerRadius: 7))
            .accessibilityHidden(true)
    }
}

private struct RowText: View {
    let title: String
    let detail: String

    var body: some View {
        VStack(alignment: .leading, spacing: 2) {
            Text(title)
            Text(detail).font(.caption).foregroundStyle(.secondary)
        }
    }
}

private struct BuiltinMainRow: View {
    @ObservedObject var store: DictStore

    var body: some View {
        HStack(spacing: 10) {
            DictIcon(symbol: "character.book.closed")
            RowText(title: String(localized: "白霜词库"), detail: detail)
            Spacer(minLength: 8)
            if store.packBusy {
                ProgressView().controlSize(.small)
            } else if store.packUpdate != nil {
                Button { store.updatePack() } label: { Label("更新", systemImage: "arrow.down.circle") }
                    .disabled(store.isBuilding)
                    .help("白霜词库有新版本，下载后重新编译词库")
            } else if store.packStatus != nil {
                Button("检查更新") { store.checkPackUpdate(quiet: false) }
            }
        }
    }

    private var detail: String {
        switch store.packPhase {
        case .checking: return String(localized: "内置主词库 · 始终启用 · 正在检查更新…")
        case .downloading: return String(localized: "正在下载新版词库…")
        case .installing: return String(localized: "正在安装新版词库…")
        case .upToDate: return String(localized: "内置主词库 · 始终启用 · 已是最新版本")
        case .idle: return String(localized: "内置主词库 · 始终启用")
        }
    }
}

private struct AddonRow: View {
    @ObservedObject var store: DictStore
    let addon: DictStore.Addon

    var body: some View {
        let dict = store.installed(addon)
        let loading = store.downloading.contains(addon.id)
        HStack(spacing: 10) {
            DictIcon(symbol: "book")
            RowText(title: addon.title, detail: detail(dict, loading: loading))
            Spacer(minLength: 8)
            if loading { ProgressView().controlSize(.small) }
            Toggle("启用", isOn: Binding(get: { loading || (dict?.enabled ?? false) },
                                         set: { store.setAddonEnabled(addon, $0) }))
                .labelsHidden()
                .toggleStyle(.switch)
                .disabled(loading || store.isBuilding)
                .accessibilityLabel(addon.title)
        }
        .help(addon.source)
    }

    private func detail(_ dict: DictStore.Dict?, loading: Bool) -> String {
        if loading { return String(localized: "正在下载…") }
        if let dict { return String(localized: "\(dict.counts.total.formatted()) 条 · \(addon.license)") }
        let size = ByteCountFormatter.string(fromByteCount: Int64(addon.size), countStyle: .file)
        return String(localized: "\(size) · \(addon.license) · 启用时下载")
    }
}

private struct DictRow: View {
    @ObservedObject var store: DictStore
    let dict: DictStore.Dict
    let onRename: () -> Void
    let onDetails: () -> Void
    let onDelete: () -> Void

    var body: some View {
        HStack(spacing: 10) {
            DictIcon(symbol: dict.format == "txt" ? "doc.text" : "book")
            RowText(title: dict.name, detail: detail)
            Spacer(minLength: 8)
            Picker("排序策略", selection: Binding(get: { dict.mode }, set: { store.setMode(dict, $0) })) {
                Text("补充").tag("supplement")
                Text("常用").tag("common")
            }
            .labelsHidden()
            .pickerStyle(.menu)
            .buttonStyle(.borderless)
            .fixedSize()
            .help("排序策略")
            .disabled(store.isBuilding)
            Toggle("启用", isOn: Binding(get: { dict.enabled }, set: { store.setEnabled(dict, $0) }))
                .labelsHidden()
                .toggleStyle(.switch)
                .disabled(store.isBuilding)
                .accessibilityLabel(dict.name)
            Menu {
                if dict.pendingReview > 0 {
                    Button("校对读音（\(dict.pendingReview.formatted()) 条待确认）") { store.startReview(dict) }
                }
                Button("重命名…", action: onRename)
                Button("词库详情…", action: onDetails)
                Divider()
                Button("删除词库…", role: .destructive, action: onDelete)
            } label: {
                Image(systemName: "ellipsis")
            }
            .menuStyle(.borderlessButton)
            .menuIndicator(.hidden)
            .fixedSize()
            .help("更多操作")
            .accessibilityLabel("更多操作")
            .disabled(store.isBuilding)
        }
    }

    private var detail: String {
        var text = String(localized: "\(DictStore.formatLabel(dict.format)) · \(dict.counts.total.formatted()) 条")
        if dict.pendingReview > 0 { text += String(localized: " · \(dict.pendingReview.formatted()) 条待确认") }
        return text
    }
}

/// 重命名：不用系统提示框，那里的输入框打开就会抢焦点
private struct RenameSheet: View {
    let dict: DictStore.Dict
    let commit: (String) -> Void
    @State private var name = ""
    @Environment(\.dismiss) private var dismiss

    private var trimmed: String { name.trimmingCharacters(in: .whitespaces) }

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            Text("重命名词库").font(.headline)
            TextField("词库名称", text: $name)
                .textFieldStyle(.roundedBorder)
                .onSubmit(apply)
            HStack {
                Spacer()
                Button("取消") { dismiss() }
                    .keyboardShortcut(.cancelAction)
                Button("重命名", action: apply)
                    .keyboardShortcut(.defaultAction)
                    .disabled(trimmed.isEmpty)
            }
        }
        .padding(20)
        .frame(width: 340)
        .background(NoInitialFocus(trigger: dict.id))
        .onAppear { name = dict.name }
    }

    private func apply() {
        guard !trimmed.isEmpty else { return }
        commit(trimmed)
        dismiss()
    }
}

private struct DictDetailsSheet: View {
    let dict: DictStore.Dict
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            Text(dict.name).font(.title3.weight(.semibold))
                .padding(.horizontal, 20)
                .padding(.top, 18)
            Form {
                Section {
                    LabeledContent("格式", value: DictStore.formatLabel(dict.format))
                    LabeledContent("来源文件", value: dict.source)
                    if dict.imported_at > 0 {
                        LabeledContent("导入时间", value: Date(timeIntervalSince1970: TimeInterval(dict.imported_at))
                            .formatted(date: .long, time: .shortened))
                    }
                    LabeledContent("排序策略", value: dict.mode == "common" ? String(localized: "常用") : String(localized: "补充"))
                }
                Section("词条分析") {
                    LabeledContent("词条总数", value: dict.counts.total.formatted())
                    LabeledContent("已确定读音", value: dict.counts.certain.formatted())
                    if dict.counts.low_confidence > 0 {
                        LabeledContent(dict.pending == "skip" ? "待读音确认（未导入）" : "待读音确认（按推断读音导入）",
                                       value: dict.counts.low_confidence.formatted())
                    }
                    if dict.counts.no_reading > 0 {
                        LabeledContent("无法补全读音（不导入）", value: dict.counts.no_reading.formatted())
                    }
                }
            }
            .formStyle(.grouped)
            Divider()
            HStack {
                Spacer()
                Button("完成") { dismiss() }
                    .keyboardShortcut(.defaultAction)
            }
            .padding(16)
        }
        .frame(width: 440, height: 420)
    }
}

// MARK: - 导入确认

private struct DictImportSheet: View {
    @ObservedObject var store: DictStore
    let preview: DictStore.Preview
    @State private var name = ""
    @State private var mode = "supplement"
    @State private var pending = "skip"

    private var counts: DictStore.Counts { preview.counts }
    private var willImport: Int { pending == "include" ? counts.certain + counts.low_confidence : counts.certain }

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            VStack(alignment: .leading, spacing: 4) {
                Text("导入词库").font(.title3.weight(.semibold))
                Text(store.previewFileName).font(.callout).foregroundStyle(.secondary).lineLimit(1).truncationMode(.middle)
            }
            .padding(.horizontal, 20)
            .padding(.top, 18)
            Form {
                Section {
                    TextField("词库名称", text: $name)
                    Picker("排序策略", selection: $mode) {
                        Text("补充").tag("supplement")
                        Text("常用").tag("common")
                    }
                    .pickerStyle(.segmented)
                } footer: {
                    Text(mode == "common" ? "按常用词排序，与内置词库重复的词也会靠前。" : "只加入新词，不改变内置词库已有词的顺序。")
                }
                Section("词条分析") {
                    LabeledContent("词条总数", value: counts.total.formatted())
                    LabeledContent("已确定读音", value: counts.certain.formatted())
                    if counts.low_confidence > 0 {
                        LabeledContent("待读音确认", value: counts.low_confidence.formatted())
                    }
                    if counts.no_reading > 0 {
                        LabeledContent("无法补全读音（不导入）", value: counts.no_reading.formatted())
                    }
                }
                if counts.low_confidence > 0 {
                    Section("读音处理") {
                        Picker("读音处理", selection: $pending) {
                            option("跳过待确认词条", "仅导入读音已确定的词条。").tag("skip")
                            option("使用自动推断的读音", "导入全部词条，部分读音可能不准确。").tag("include")
                            option("手动校对读音", "先导入读音已确定的词条，再逐条校对其余词条。").tag("review")
                        }
                        .pickerStyle(.radioGroup)
                        .labelsHidden()
                    }
                }
                if let error = store.error {
                    Section {
                        Label(error, systemImage: "exclamationmark.triangle")
                            .foregroundStyle(Color(nsColor: .systemRed))
                    }
                }
            }
            .formStyle(.grouped)
            Divider()
            HStack {
                Text("将导入 \(willImport.formatted()) 条词条").foregroundStyle(.secondary)
                Spacer()
                Button("取消") { store.cancelPreview() }
                    .keyboardShortcut(.cancelAction)
                Button("导入") { store.commitPreview(name: name, mode: mode, pending: pending) }
                    .keyboardShortcut(.defaultAction)
                    .buttonStyle(.borderedProminent)
                    .disabled(name.trimmingCharacters(in: .whitespaces).isEmpty || willImport == 0)
            }
            .padding(16)
        }
        .frame(width: 500, height: counts.low_confidence > 0 ? 580 : 440)
        .background(NoInitialFocus(trigger: preview.token))
        .onAppear { name = preview.name }
    }

    private func option(_ title: LocalizedStringKey, _ detail: LocalizedStringKey) -> some View {
        VStack(alignment: .leading, spacing: 2) {
            Text(title)
            Text(detail).font(.caption).foregroundStyle(.secondary)
        }
        .padding(.vertical, 2)
    }
}

// MARK: - 读音校对

private struct ReadingReviewSheet: View {
    @ObservedObject var store: DictStore
    let dict: DictStore.Dict
    @State private var query = ""

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            HStack(alignment: .firstTextBaseline) {
                VStack(alignment: .leading, spacing: 4) {
                    Text("校对读音").font(.title3.weight(.semibold))
                    Text("\(dict.name) · 待读音确认 \(store.reviewMatched.formatted()) 条")
                        .font(.callout).foregroundStyle(.secondary)
                }
                Spacer()
                TextField("搜索词或拼音", text: $query)
                    .textFieldStyle(.roundedBorder)
                    .frame(width: 180)
                    .onSubmit { store.loadReview(query: query, append: false) }
                    .onChange(of: query) { _, q in if q.isEmpty { store.loadReview(query: "", append: false) } }
            }
            .padding(.horizontal, 20)
            .padding(.vertical, 16)
            Divider()
            List {
                ForEach(store.reviewEntries) { entry in
                    ReadingRow(store: store, entry: entry)
                }
                if store.reviewEntries.count < store.reviewMatched {
                    Button("加载更多") { store.loadReview(query: query, append: true) }
                        .buttonStyle(.link)
                }
                if store.reviewEntries.isEmpty {
                    Text(query.isEmpty ? "没有待确认的读音。" : "没有找到匹配的词条。").foregroundStyle(.secondary)
                }
            }
            .listStyle(.inset)
            if let error = store.error {
                Label(error, systemImage: "exclamationmark.triangle")
                    .foregroundStyle(Color(nsColor: .systemRed))
                    .padding(.horizontal, 20)
                    .padding(.top, 8)
            }
            Divider()
            HStack {
                Text("修改读音后按回车确认，音节之间用空格分隔。").font(.caption).foregroundStyle(.secondary)
                Spacer()
                Button("全部使用推断读音") { store.acceptAllPending(dict) }
                    .disabled(store.reviewMatched == 0)
                Button("完成") { store.finishReview() }
                    .keyboardShortcut(.defaultAction)
                    .buttonStyle(.borderedProminent)
            }
            .padding(16)
        }
        .frame(width: 560, height: 520)
    }
}

private struct ReadingRow: View {
    @ObservedObject var store: DictStore
    let entry: DictStore.Entry
    @State private var text = ""

    var body: some View {
        HStack(spacing: 12) {
            Text(entry.word).frame(width: 160, alignment: .leading)
            TextField("读音", text: $text)
                .labelsHidden()
                .textFieldStyle(.roundedBorder)
                .onSubmit(apply)
            Text(DictStore.sourceLabel(entry.source))
                .font(.caption)
                .foregroundStyle(.secondary)
                .frame(width: 64, alignment: .trailing)
        }
        .onAppear { text = entry.reading }
    }

    /// 回车确认：原样回车也算确认推断的读音
    private func apply() {
        let next = text.trimmingCharacters(in: .whitespaces)
        guard !next.isEmpty else { text = entry.reading; return }
        if !store.setReading(entry, to: next) { text = entry.reading }
    }
}

extension DictStore.Preview: Identifiable {
    var id: String { token }
}

extension DictStore.Dict: Hashable {
    func hash(into h: inout Hasher) { h.combine(id) }
}
