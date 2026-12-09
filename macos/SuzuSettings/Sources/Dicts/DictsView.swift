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
            Section {
                BuiltinMainRow()
                ForEach(store.addons) { addon in
                    AddonRow(store: store, addon: addon)
                }
            } header: {
                Text("内置词库")
            } footer: {
                Text("白霜是主词库，始终启用。萌娘百科和口语句式是附加词库，打开时下载，不用时可以关掉。")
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
            } header: {
                HStack(spacing: 6) {
                    Text("外部词库")
                    ExperimentalBadge()
                }
            } footer: {
                Text("实验性功能：导入的词条可能影响已有候选的排序，遇到问题可以随时关掉或删除。补充：只加入新词，排在已有常用词之后，不改变已有词的顺序。常用：把词库里的词当作常用词，排序会靠前。")
            }
            if let summary = store.buildSummary {
                Section {
                    HStack(spacing: 8) {
                        if store.isBuilding { ProgressView().controlSize(.small) }
                        Text(summary).foregroundStyle(.secondary)
                    }
                } footer: {
                    Text("改动后输入法会重新编译词库，验证通过才生效，失败时保留上一份。")
                }
            }
        }
        .formStyle(.grouped)
        .onAppear { store.refresh() }
        .sheet(item: Binding(get: { store.preview }, set: { if $0 == nil { store.cancelPreview() } })) { preview in
            DictImportSheet(store: store, preview: preview)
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

    private func pickFile() {
        let panel = NSOpenPanel()
        panel.title = String(localized: "选择要导入的词库")
        panel.message = String(localized: "支持 .dict.yaml、.scel 和 .txt。文件会转换后存进 Suzu 的目录，原文件不变。")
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
                Text("主词库 · 随 Suzu 安装").font(.caption).foregroundStyle(.secondary)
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
        return String(localized: "\(size) · \(addon.license) · 打开时下载")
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
            Picker("定位", selection: Binding(get: { dict.mode }, set: { store.setMode(dict, $0) })) {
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

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            Form {
                Section {
                    TextField("名称", text: $name)
                    Picker("定位", selection: $mode) {
                        Text("补充").tag("supplement")
                        Text("常用").tag("common")
                    }
                    .pickerStyle(.segmented)
                } footer: {
                    Text(mode == "common"
                         ? "常用：词库里的词按常用词排序，和内置词库重复的词也会提前。"
                         : "补充：只加入新词，和内置词库重复的词保持原来的位置。")
                }
                Section("读音") {
                    LabeledContent("词条", value: "\(preview.counts.total)")
                    LabeledContent("文件自带读音", value: "\(preview.counts.from_file)")
                    LabeledContent("按内置词库补上读音", value: "\(preview.counts.inferred)")
                    if preview.counts.no_reading > 0 {
                        LabeledContent("补不出读音（不会导入输入法）", value: "\(preview.counts.no_reading)")
                    }
                    if preview.counts.dup_main > 0 {
                        LabeledContent("内置词库已有", value: "\(preview.counts.dup_main)")
                    }
                    if preview.bad_lines > 0 {
                        LabeledContent("无法识别的行", value: "\(preview.bad_lines)")
                    }
                }
                if store.lowMatched > 0 {
                    Section {
                        ForEach(store.lowEntries) { entry in
                            ReadingRow(store: store, entry: entry)
                        }
                        if store.lowMatched > store.lowEntries.count {
                            Text("还有 \(store.lowMatched - store.lowEntries.count) 条未列出。")
                                .foregroundStyle(.secondary)
                        }
                    } header: {
                        Text("拿不准的读音（\(store.lowMatched) 条）")
                    } footer: {
                        Text("这些词里有多音字，读音是推断的。不对的可以直接改，音节用空格隔开。")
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
                Spacer()
                Button("取消") { store.cancelPreview() }
                    .keyboardShortcut(.cancelAction)
                Button("导入") { store.commitPreview(name: name, mode: mode) }
                    .keyboardShortcut(.defaultAction)
                    .buttonStyle(.borderedProminent)
                    .disabled(name.trimmingCharacters(in: .whitespaces).isEmpty)
            }
            .padding(16)
        }
        .frame(width: 520, height: 560)
        .onAppear { name = preview.name }
    }
}

private struct ReadingRow: View {
    @ObservedObject var store: DictStore
    let entry: DictStore.Entry
    @State private var text = ""

    var body: some View {
        HStack(spacing: 12) {
            Text(entry.word).frame(width: 140, alignment: .leading)
            TextField("读音", text: $text)
                .labelsHidden()
                .textFieldStyle(.roundedBorder)
                .onSubmit(apply)
            Text(DictStore.sourceLabel(entry.source))
                .font(.caption)
                .foregroundStyle(.secondary)
                .frame(width: 88, alignment: .trailing)
        }
        .onAppear { text = entry.reading }
    }

    private func apply() {
        let next = text.trimmingCharacters(in: .whitespaces)
        guard !next.isEmpty, next != entry.reading else { return }
        if !store.setReading(entry, to: next) { text = entry.reading }
    }
}

extension DictStore.Preview: Identifiable {
    var id: String { token }
}
