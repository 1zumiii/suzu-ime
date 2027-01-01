import SwiftUI

/// 开启、加入或修改 WebDAV 设置
struct OfflineSetupSheet: View {
    enum Mode: Equatable {
        case create, join, edit
        case offered(OfflineStore.Received)  // 另一台设备经蓝牙发来的
    }

    @ObservedObject var store: OfflineStore
    @State var mode: Mode
    @Environment(\.dismiss) private var dismiss
    @State private var draft = OfflineDraft()
    @State private var pasted = ""
    @State private var problem: String?
    @State private var note: String?
    @State private var working = false
    @State private var found = false
    @State private var checked: String?      // 已经找过的地址，免得每次都重新找
    @State private var job: Task<Void, Never>?
    @FocusState private var editsServer: Bool

    private var adapter: RemoteAdapter? { RemoteAdapter.all.first { $0.id == draft.service } }
    private var preset: String { adapter?.field("url")?.preset ?? "" }
    private var invite: OfflineInvite? { OfflineInvite.parse(pasted) }
    private var code: String {
        if case .offered(let v) = mode { return v.offer.code }
        return invite?.code ?? ""
    }
    private var hasPassword: Bool { store.actions.hasPassword(for: draft, saved: store.service) && !store.needsPassword }

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            Text(title).font(.pageTitle2.weight(.semibold)).padding([.horizontal, .top], 24)
            Form {
                if mode == .join {
                    Section {
                        TextField("加入信息", text: $pasted, prompt: Text("粘贴加入信息或同步码"))
                            .onChange(of: pasted) { fill() }
                    } footer: {
                        if !pasted.isEmpty, invite == nil {
                            Text("没有认出来，请检查是否复制完整").foregroundStyle(.orange)
                        } else {
                            Text("在已开启的设备上点“复制加入信息”")
                        }
                    }
                }
                if mode != .join || invite != nil { server }
            }
            .formStyle(.grouped)
            .scrollDisabled(true)
            .fixedSize(horizontal: false, vertical: true)
            .disabled(working)
            if mode != .edit {
                Text("本机已有的词频、最近用词、小黑屋和候选映射会加密上传，并与其他设备合并，包括从蓝牙收到的内容。")
                    .font(.pageCaption)
                    .foregroundStyle(.secondary)
                    .fixedSize(horizontal: false, vertical: true)
                    .padding(.horizontal, 24)
            }
            HStack(spacing: 10) {
                Button("测试连接") { submit(testing: true) }
                    .disabled(working || (mode == .join && invite == nil))
                result
                Spacer(minLength: 0)
                Button("取消") {
                    job?.cancel()
                    store.cancel()
                    dismiss()
                }
                .keyboardShortcut(.cancelAction)
                Button(action) { submit() }
                    .keyboardShortcut(.defaultAction)
                    .disabled(working || (mode == .join && invite == nil))
            }
            .padding(24)
        }
        .frame(width: 480)
        .onAppear(perform: load)
        .alert("这里已经有 Suzu 同步，要加入吗？", isPresented: $found) {
            Button("加入已有同步") { mode = .join }
            Button("仍然新建") { submit(evenIfFound: true) }
            Button("取消", role: .cancel) {}
        } message: {
            Text("加入时要粘贴另一台设备上的加入信息。仍然新建的话，两边的内容不会互相同步。")
        }
    }

    /// 固定在按钮右侧，出现和消失时窗口大小不变
    private var result: some View {
        HStack(spacing: 6) {
            if working {
                ProgressView().controlSize(.small)
                Text("正在检查…").foregroundStyle(.secondary)
            } else if let problem {
                Image(systemName: "exclamationmark.triangle").foregroundStyle(.orange)
                Text(problem).foregroundStyle(.orange).help(problem)
            } else if let note {
                Image(systemName: "checkmark.circle").foregroundStyle(.green)
                Text(note).foregroundStyle(.secondary)
            }
        }
        .font(.pageCallout)
        .lineLimit(2)
        .minimumScaleFactor(0.85)
        .frame(height: 34)
    }

    @ViewBuilder
    private var server: some View {
        Section {
            if RemoteAdapter.all.count > 1 {   // 只有一种时不用选
                Picker("服务", selection: $draft.service) {
                    ForEach(RemoteAdapter.all) { Text(verbatim: $0.name).tag($0.id) }
                }
                .onChange(of: draft.service) { old, _ in
                    let before = RemoteAdapter.all.first { $0.id == old }?.field("url")?.preset ?? ""
                    if !preset.isEmpty || draft.address == before { draft.address = preset }
                }
            }
            if preset.isEmpty || draft.address != preset {   // 地址固定的服务不必显示
                address
            }
            if draft.offersHTTP {
                Toggle(isOn: $draft.allowsHTTP) {
                    VStack(alignment: .leading, spacing: 2) {
                        Text("允许不加密的连接")
                        Text("同一网络里的人可能看到 WebDAV 密码，词库内容仍是加密的").font(.pageCaption).foregroundStyle(.secondary)
                    }
                }
            }
            TextField(label("account", String(localized: "账号")), text: $draft.account)
            SecureField(label("password", String(localized: "密码")), text: $draft.password,
                        prompt: hasPassword ? Text("不修改时留空") : nil)
        } footer: {
            VStack(alignment: .leading, spacing: 4) {
                if let root = draft.remote.root, let shown = root.absoluteString.removingPercentEncoding {
                    Text("文件会存在 \(shown)").textSelection(.enabled)
                }
                if let help = adapter?.field("password")?.help_url, let url = URL(string: help), !help.isEmpty {
                    Link("如何获取应用密码", destination: url)
                }
            }
        }
    }

    /// 服务器和端口在同一行，端口只占一小格
    private var address: some View {
        LabeledContent(label("url", String(localized: "地址"))) {
            HStack(spacing: 6) {
                TextField("服务器", text: $draft.server, prompt: Text(verbatim: "https://"))
                    .focused($editsServer)
                    .onChange(of: draft.server) { old, now in
                        let clean = RemoteAddress.clean(now)
                        if clean != now { draft.server = clean }
                        else if now.count > old.count + 1 { splitPort() }   // 粘贴的整段网址。手打时等离开这一栏再拆
                    }
                    .onChange(of: editsServer) { if !editsServer { splitPort() } }
                Text(verbatim: ":").foregroundStyle(.secondary)
                TextField("端口", text: $draft.port, prompt: Text("默认"))
                    .frame(width: 58)
                    .onChange(of: draft.port) {
                        let digits = String(draft.port.filter { ("0"..."9").contains($0) }.prefix(5))
                        if digits != draft.port { draft.port = digits }
                    }
            }
            .labelsHidden()
        }
        .onChange(of: draft.address) {
            guard draft.address != checked else { return }   // 自动补全的，不是用户改的
            note = nil
            problem = RemoteAddress.check("a", port: draft.port) == .port ? String(localized: "端口要在 1 到 65535 之间") : nil
        }
    }

    private func splitPort() {
        if !RemoteAddress.split(draft.server).port.isEmpty { draft.address = draft.server }
    }

    private var title: String {
        switch mode {
        case .create: String(localized: "开启 WebDAV 同步")
        case .join: String(localized: "加入 WebDAV 同步")
        case .edit: String(localized: "修改设置")
        case .offered(let v): String(localized: "使用“\(v.from)”的 WebDAV 同步")
        }
    }

    private var action: String {
        switch mode {
        case .create: String(localized: "开启")
        case .join, .offered: String(localized: "加入")
        case .edit: String(localized: "保存")
        }
    }

    private func label(_ kind: String, _ fallback: String) -> String {
        adapter?.field(kind).map { Bundle.main.localizedString(forKey: $0.label, value: $0.label, table: nil) } ?? fallback
    }

    /// 已有设置时先填上；重新加入时密码不用再填
    private func load() {
        if case .offered(let v) = mode {
            draft = v.offer.draft
        } else if let s = store.service {
            draft = OfflineDraft(service: s.service, address: s.address, account: s.account, allowsHTTP: s.allowsHTTP)
        } else {
            draft.service = RemoteAdapter.all.first?.id ?? ""
            draft.address = preset
        }
        checked = draft.address
    }

    private func fill() {
        problem = nil
        guard let v = invite, !v.address.isEmpty else { return }
        if draft.address != v.address { draft.allowsHTTP = false }   // 每台设备各自确认
        if RemoteAdapter.all.contains(where: { $0.id == v.service }) { draft.service = v.service }
        draft.address = v.address
        draft.account = v.account
        checked = v.address
    }

    private func submit(evenIfFound: Bool = false, testing: Bool = false) {
        note = nil
        problem = draft.problem(hasPassword: hasPassword, beforeFinding: true)
        guard problem == nil else { return }
        working = true
        job = Task {
            defer { working = false }
            if checked != draft.address, RemoteFinder.needed(draft.address) {
                let typed = draft, actions = store.actions
                let found = await Task.detached(priority: .userInitiated) { actions.locate(typed) }.value
                guard !Task.isCancelled else { return }   // 点了取消，不再接着登录
                checked = found.draft.address
                draft.address = found.draft.address
                problem = found.problem
                guard problem == nil else { return }
            }
            problem = draft.problem(hasPassword: hasPassword)
            guard problem == nil else { return }
            if testing {
                problem = await store.test(draft)
                if problem == nil { note = String(localized: "连接正常") }
                return
            }
            let kind: OfflineActions.Setup = switch mode {
            case .create: .create(evenIfFound: evenIfFound)
            case .join, .offered: .join(code: code)
            case .edit: .edit
            }
            switch await store.set(up: draft, kind) {
            case .done: dismiss()
            case .found: found = true
            case .failed(let why): problem = why
            }
        }
    }
}
