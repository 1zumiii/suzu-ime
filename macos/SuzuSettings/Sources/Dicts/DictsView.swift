import AppKit
import SwiftUI
import UniformTypeIdentifiers

// MARK: - 词库页（ime-151）

struct DictsView: View {
    @ObservedObject var store: DictStore
    @State private var pendingDelete: DictStore.Dict?

    var body: some View {
        Form {
            if let error = store.error {
                Section {
                    Label(error, systemImage: "exclamationmark.triangle")
                        .foregroundStyle(Color(nsColor: .systemRed))
                }
            }
            Section("内置词库") {
                BuiltinMainRow()
                ForEach(store.addons) { addon in
                    AddonRow(store: store, addon: addon)
                }
            }
            Section {
                if store.imported.isEmpty {
                    Text("还没有导入词库。支持 Rime 词库（.dict.yaml）、搜狗细胞词库（.scel）和文本词表（.txt）。")
                        .foregroundStyle(.secondary)
                } else {
                    ForEach(store.imported) { dict in
                        DictRow(store: store, dict: dict) { pendingDelete = dict }
                    }
                }
                HStack {
                    Spacer()
                    importButton
                }
            } header: {
                HStack(spacing: 6) {
                    Text("外部词库")
                    ExperimentalBadge()
                }
            }
            if let summary = store.buildSummary {
                Section {
                    HStack(spacing: 8) {
                        if store.isBuilding { ProgressView().controlSize(.small) }
                        Text(summary).foregroundStyle(.secondary)
                    }
                } footer: {
                    Text("词库变更将在编译成功后生效，编译失败时保留原有词库。")
                }
            }
        }
        .formStyle(.grouped)
        .onAppear { store.refresh() }
        .sheet(item: Binding(get: { store.preview }, set: { if $0 == nil { store.cancelPreview() } })) { preview in
            DictImportSheet(store: store, preview: preview)
        }
        .sheet(item: Binding(get: { store.reviewing }, set: { if $0 == nil { store.finishReview() } })) { dict in
            ReadingReviewSheet(store: store, dict: dict)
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
                Text("导入词库…")
            }
        }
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

private struct ExperimentalBadge: View {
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

private struct BuiltinMainRow: View {
    var body: some View {
        HStack(spacing: 12) {
            VStack(alignment: .leading, spacing: 3) {
                Text("白霜词库").font(.body.weight(.medium))
                Text("内置主词库").font(.caption).foregroundStyle(.secondary)
            }
            Spacer(minLength: 8)
            Label("始终启用", systemImage: "lock.fill")
                .font(.caption)
                .foregroundStyle(.secondary)
        }
        .padding(.vertical, 2)
    }
}

private struct AddonRow: View {
    @ObservedObject var store: DictStore
    let addon: DictStore.Addon

    var body: some View {
        let dict = store.installed(addon)
        let loading = store.downloading.contains(addon.id)
        HStack(spacing: 12) {
            VStack(alignment: .leading, spacing: 3) {
                Text(addon.title).font(.body.weight(.medium))
                Text(detail(dict, loading: loading)).font(.caption).foregroundStyle(.secondary)
            }
            Spacer(minLength: 8)
            if loading { ProgressView().controlSize(.small) }
            Toggle("启用", isOn: Binding(get: { loading || (dict?.enabled ?? false) },
                                         set: { store.setAddonEnabled(addon, $0) }))
                .labelsHidden()
                .toggleStyle(.switch)
                .disabled(loading || store.isBuilding)
                .accessibilityLabel(addon.title)
        }
        .padding(.vertical, 2)
        .help(addon.source)
    }

    private func detail(_ dict: DictStore.Dict?, loading: Bool) -> String {
        if loading { return String(localized: "正在下载…") }
        if let dict { return String(localized: "\(dict.counts.total) 条 · \(addon.license)") }
        let size = ByteCountFormatter.string(fromByteCount: Int64(addon.size), countStyle: .file)
        return String(localized: "\(size) · \(addon.license) · 启用时下载")
    }
}

private struct DictRow: View {
    @ObservedObject var store: DictStore
    let dict: DictStore.Dict
    let onDelete: () -> Void

    var body: some View {
        HStack(alignment: .center, spacing: 12) {
            VStack(alignment: .leading, spacing: 3) {
                Text(dict.name).font(.body.weight(.medium))
                Text(detail).font(.caption).foregroundStyle(.secondary)
            }
            Spacer(minLength: 8)
            if dict.pendingReview > 0 {
                Button("\(dict.pendingReview) 条待读音确认") { store.startReview(dict) }
                    .buttonStyle(.link)
                    .disabled(store.isBuilding)
            }
            Picker("排序策略", selection: Binding(get: { dict.mode }, set: { store.setMode(dict, $0) })) {
                Text("补充").tag("supplement")
                Text("常用").tag("common")
            }
            .labelsHidden()
            .pickerStyle(.segmented)
            .fixedSize()
            .disabled(store.isBuilding)
            Toggle("启用", isOn: Binding(get: { dict.enabled }, set: { store.setEnabled(dict, $0) }))
                .labelsHidden()
                .toggleStyle(.switch)
                .disabled(store.isBuilding)
            Button(action: onDelete) {
                Image(systemName: "trash").foregroundStyle(.secondary)
            }
            .buttonStyle(.borderless)
            .help("删除词库")
            .accessibilityLabel("删除词库")
            .disabled(store.isBuilding)
        }
        .padding(.vertical, 2)
    }

    private var detail: String {
        let format = DictStore.formatLabel(dict.format)
        var parts = [String(localized: "\(format) · \(dict.counts.total) 条")]
        if dict.counts.no_reading > 0 { parts.append(String(localized: "\(dict.counts.no_reading) 条没有读音")) }
        if dict.imported_at > 0 {
            let date = Date(timeIntervalSince1970: TimeInterval(dict.imported_at))
            parts.append(String(localized: "导入于 \(date.formatted(date: .abbreviated, time: .omitted))"))
        }
        return parts.joined(separator: " · ")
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
                        LabeledContent("待读音确认", value: "\(counts.low_confidence.formatted()) 条")
                    }
                    if counts.no_reading > 0 {
                        LabeledContent("无法补全读音", value: "\(counts.no_reading.formatted()) 条，不导入")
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
