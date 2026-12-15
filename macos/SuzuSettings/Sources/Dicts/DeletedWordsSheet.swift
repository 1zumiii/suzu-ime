import SwiftUI

// MARK: - 已删除的用户词条恢复（ime-199）

struct DeletedWordEntry: Decodable, Identifiable, Sendable {
    let dict: String
    let code: String
    let raw_code: String
    let text: String
    let readonly: Bool

    var id: String { "\(dict)\t\(raw_code)\t\(text)" }
}

private struct DeletedWordsListResponse: Decodable, Sendable {
    let entries: [DeletedWordEntry]
    let total: Int
    let all_total: Int
    let offset: Int
    let limit: Int
    let readonly: Bool
    let any_readonly: Bool
}

private struct DeletedWordRestoreResponse: Decodable, Sendable {
    let restored: Bool
    let already_restored: Bool?
    let readonly: Bool?
    let error: String?
}

private struct ErrorBody: Decodable, Sendable {
    let error: String?
}

@MainActor
final class DeletedWordsStore: ObservableObject {
    @Published var entries: [DeletedWordEntry] = []
    @Published var total: Int = 0
    @Published var allTotal: Int = 0
    @Published var isReadonly: Bool = false
    @Published var anyReadonly: Bool = false
    @Published var loading: Bool = false
    @Published var busyID: String?
    @Published var error: String?
    @Published var statusMessage: String?

    private let userDataDir: URL
    private let pageSize: Int32 = 100
    private var currentQuery: String = ""
    private var requestID: UInt64 = 0

    func queryChanged(_ query: String) {
        requestID &+= 1
        currentQuery = query
        loading = true
        entries.removeAll()
        total = 0
        error = nil
    }

    var hasMore: Bool { entries.count < total }

    init(userDataDir: URL) {
        self.userDataDir = userDataDir
    }

    func load(query: String, append: Bool = false) {
        if append && (loading || busyID != nil || query != currentQuery || !hasMore) { return }
        requestID &+= 1
        let request = requestID
        if !append {
            currentQuery = query
            error = nil
        }
        let offset = Int32(append ? entries.count : 0)
        let dir = userDataDir
        let limit = pageSize
        loading = true
        Task.detached(priority: .userInitiated) {
            let req = UserDictControlIPC.Request(
                action: "user_dict.deleted.list",
                query: query,
                offset: offset,
                limit: limit
            )
            let result = UserDictControlIPC.send(request: req, userDataDir: dir)
            await MainActor.run { [weak self] in
                guard let self else { return }
                guard request == self.requestID else { return }
                self.loading = false
                switch result {
                case .failure(let err):
                    self.error = err.localizedDescription
                case .success(let resp):
                    guard resp.status == 0 else {
                        let msg = (try? JSONDecoder().decode(ErrorBody.self, from: Data(resp.json.utf8)))?.error
                        self.error = msg ?? "读取已删除词条失败（错误码 \(resp.status)）"
                        return
                    }
                    guard let decoded = try? JSONDecoder().decode(DeletedWordsListResponse.self, from: Data(resp.json.utf8)) else {
                        self.error = "读取已删除词条失败：返回数据格式异常"
                        return
                    }
                    self.error = nil
                    self.total = decoded.total
                    self.allTotal = decoded.all_total
                    self.isReadonly = decoded.readonly
                    self.anyReadonly = decoded.any_readonly || decoded.readonly
                    if append {
                        self.entries.append(contentsOf: decoded.entries)
                    } else {
                        self.entries = decoded.entries
                    }
                }
            }
        }
    }

    func restore(_ entry: DeletedWordEntry) {
        guard busyID == nil else { return }
        busyID = entry.id
        error = nil
        statusMessage = nil
        let dir = userDataDir
        let rawCode = entry.raw_code.isEmpty ? entry.code : entry.raw_code
        Task.detached(priority: .userInitiated) {
            let req = UserDictControlIPC.Request(
                action: "user_dict.deleted.restore",
                dict: entry.dict,
                raw_code: rawCode,
                text: entry.text
            )
            let result = UserDictControlIPC.send(request: req, userDataDir: dir)
            await MainActor.run { [weak self] in
                guard let self else { return }
                self.busyID = nil
                switch result {
                case .failure(let err):
                    self.error = err.localizedDescription
                case .success(let resp):
                    let decoded = try? JSONDecoder().decode(DeletedWordRestoreResponse.self, from: Data(resp.json.utf8))
                    if resp.status != 0 || decoded?.restored != true {
                        if decoded?.readonly == true { self.anyReadonly = true }
                        self.error = decoded?.error ?? "恢复词条失败（错误码 \(resp.status)）"
                        return
                    }
                    if decoded?.already_restored == true {
                        self.statusMessage = "“\(entry.text)”已处于恢复状态。"
                    } else {
                        self.statusMessage = "已恢复“\(entry.text)”（\(entry.code)）。"
                    }
                    self.load(query: self.currentQuery, append: false)
                }
            }
        }
    }
}

struct DeletedWordsSheet: View {
    @Environment(\.dismiss) private var dismiss
    @Environment(\.syzygyActive) private var syzygyActive
    @StateObject private var store: DeletedWordsStore
    @State private var query: String = ""
    @State private var debounceTask: Task<Void, Never>?

    init(userDataDir: URL) {
        _store = StateObject(wrappedValue: DeletedWordsStore(userDataDir: userDataDir))
    }

    private var tint: Color {
        syzygyActive ? SyzygyTheme.accent : Color.accentColor
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            // 顶部栏：左侧淡色圆角图标 + 标题/条数，右侧带放大镜搜索框 + 刷新按钮
            HStack(spacing: 12) {
                Image(systemName: "trash")
                    .font(.system(size: 16, weight: .medium))
                    .foregroundStyle(tint)
                    .frame(width: 36, height: 36)
                    .background(tint.opacity(0.12), in: RoundedRectangle(cornerRadius: 10))
                    .accessibilityHidden(true)

                VStack(alignment: .leading, spacing: 2) {
                    Text("已删除的词")
                        .font(.headline)
                    Text(subtitleText)
                        .font(.caption)
                        .foregroundStyle(.secondary)
                }

                Spacer(minLength: 12)

                HStack(spacing: 6) {
                    Image(systemName: "magnifyingglass")
                        .font(.system(size: 12))
                        .foregroundStyle(.secondary)
                    TextField("搜索词条或拼音", text: $query)
                        .textFieldStyle(.plain)
                        .onSubmit {
                            debounceTask?.cancel()
                            store.load(query: query, append: false)
                        }
                        .onChange(of: query) { _, newValue in
                            debounceTask?.cancel()
                            store.queryChanged(newValue)
                            debounceTask = Task {
                                try? await Task.sleep(for: .milliseconds(180))
                                if !Task.isCancelled {
                                    store.load(query: newValue, append: false)
                                }
                            }
                        }
                    if !query.isEmpty {
                        Button {
                            query = ""
                            debounceTask?.cancel()
                            store.load(query: "", append: false)
                        } label: {
                            Image(systemName: "xmark.circle.fill")
                                .font(.system(size: 12))
                                .foregroundStyle(.tertiary)
                        }
                        .buttonStyle(.plain)
                        .help("清空搜索")
                    }
                }
                .padding(.horizontal, 10)
                .padding(.vertical, 6)
                .frame(width: 220)
                .background(
                    RoundedRectangle(cornerRadius: 8)
                        .fill(Color(nsColor: .textBackgroundColor))
                )
                .overlay(
                    RoundedRectangle(cornerRadius: 8)
                        .stroke(Color(nsColor: .separatorColor).opacity(0.65), lineWidth: 1)
                )

                Button {
                    store.load(query: query, append: false)
                } label: {
                    Image(systemName: "arrow.clockwise")
                        .font(.system(size: 13, weight: .medium))
                        .foregroundStyle(tint)
                        .frame(width: 30, height: 30)
                        .background(tint.opacity(0.12), in: RoundedRectangle(cornerRadius: 8))
                }
                .buttonStyle(.plain)
                .help("刷新列表")
                .disabled(store.loading)
            }

            if store.isReadonly || store.anyReadonly {
                Label(
                    store.isReadonly
                        ? "当前用户词库为只读，仅可查看，无法恢复词条。"
                        : "部分用户词库为只读，对应词条暂不可恢复。",
                    systemImage: "exclamationmark.triangle.fill"
                )
                .font(.caption)
                .foregroundStyle(Color(nsColor: .systemOrange))
            }

            // 中间表格卡片区：表头 + 干净的数据行，不出现原生 List 的空灰条
            VStack(spacing: 0) {
                HStack(spacing: 12) {
                    Text("词条")
                        .frame(maxWidth: .infinity, alignment: .leading)
                    Text("拼音")
                        .frame(width: 150, alignment: .leading)
                    Text("方案")
                        .frame(width: 96, alignment: .leading)
                    Text("恢复")
                        .foregroundStyle(tint)
                        .frame(width: 64, alignment: .center)
                }
                .font(.caption.weight(.medium))
                .foregroundStyle(.secondary)
                .padding(.horizontal, 14)
                .padding(.vertical, 9)
                .background(tint.opacity(0.06))

                Divider()

                Group {
                    if store.loading && store.entries.isEmpty {
                        ProgressView("正在读取已删除词条…")
                            .frame(maxWidth: .infinity, maxHeight: .infinity)
                    } else if store.entries.isEmpty && store.error == nil {
                        Text(store.allTotal == 0 ? "没有可恢复的已删除词条。" : "没有找到匹配的词条。")
                            .foregroundStyle(.secondary)
                            .frame(maxWidth: .infinity, maxHeight: .infinity)
                    } else {
                        ScrollView {
                            LazyVStack(spacing: 0) {
                                ForEach(store.entries) { entry in
                                    let disabled = store.isReadonly || entry.readonly || store.busyID != nil
                                    HStack(spacing: 12) {
                                        Text(entry.text)
                                            .fontWeight(.medium)
                                            .lineLimit(1)
                                            .frame(maxWidth: .infinity, alignment: .leading)
                                        Text(entry.code)
                                            .foregroundStyle(.secondary)
                                            .lineLimit(1)
                                            .frame(width: 150, alignment: .leading)
                                        Text(entry.dict)
                                            .foregroundStyle(.secondary)
                                            .lineLimit(1)
                                            .frame(width: 96, alignment: .leading)
                                        Button {
                                            store.restore(entry)
                                        } label: {
                                            Text("恢复")
                                                .font(.caption.weight(.medium))
                                                .foregroundStyle(disabled ? Color.secondary : tint)
                                                .padding(.horizontal, 12)
                                                .padding(.vertical, 4)
                                                .background(
                                                    (disabled ? Color.secondary.opacity(0.12) : tint.opacity(0.12)),
                                                    in: RoundedRectangle(cornerRadius: 6)
                                                )
                                        }
                                        .buttonStyle(.plain)
                                        .frame(width: 64, alignment: .center)
                                        .disabled(disabled)
                                        .help((store.isReadonly || entry.readonly) ? "词库为只读，无法恢复" : "恢复该词条")
                                    }
                                    .padding(.horizontal, 14)
                                    .padding(.vertical, 9)

                                    Divider()
                                        .padding(.leading, 14)
                                }

                                if store.hasMore {
                                    Button("加载更多") {
                                        store.load(query: query, append: true)
                                    }
                                    .buttonStyle(.link)
                                    .disabled(store.loading || store.busyID != nil)
                                    .padding(.vertical, 10)
                                }
                            }
                        }
                    }
                }
                .frame(maxWidth: .infinity, maxHeight: .infinity)
            }
            .frame(minHeight: 300)
            .background(
                RoundedRectangle(cornerRadius: 10)
                    .fill(Color(nsColor: .controlBackgroundColor))
            )
            .clipShape(RoundedRectangle(cornerRadius: 10))
            .overlay(
                RoundedRectangle(cornerRadius: 10)
                    .stroke(Color(nsColor: .separatorColor).opacity(0.55), lineWidth: 1)
            )

            if let status = store.statusMessage {
                Label(status, systemImage: "checkmark.circle.fill")
                    .font(.caption)
                    .foregroundStyle(Color(nsColor: .systemGreen))
            }
            if let error = store.error {
                Label(error, systemImage: "exclamationmark.triangle.fill")
                    .font(.caption)
                    .foregroundStyle(Color(nsColor: .systemRed))
            }

            HStack(spacing: 8) {
                Label("恢复后词条会重新参与候选与学习，顺序按后续使用自然调整。", systemImage: "info.circle")
                    .font(.caption)
                    .foregroundStyle(.secondary)
                Spacer()
                Button("关闭") { dismiss() }
                    .keyboardShortcut(.cancelAction)
            }
        }
        .padding(20)
        .frame(width: 620, height: 480)
        .background(NoInitialFocus(trigger: true))
        .onAppear {
            store.load(query: "", append: false)
        }
        .onDisappear {
            debounceTask?.cancel()
        }
    }

    private var subtitleText: String {
        if store.allTotal == 0 { return "共 0 条" }
        if query.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty {
            return "共 \(store.allTotal) 条"
        }
        return "匹配 \(store.total) / \(store.allTotal) 条"
    }
}
