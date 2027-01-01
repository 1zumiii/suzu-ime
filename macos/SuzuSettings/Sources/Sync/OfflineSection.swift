import SwiftUI

/// 同步页里的 WebDAV 同步（ime-303）
struct OfflineSection: View {
    @ObservedObject var store: OfflineStore
    @State private var sheet: Sheet?
    @State private var asking: Ask?
    @State private var showsParts: Bool
    @State private var showsDevices: Bool

    init(store: OfflineStore, open: Bool = false) {
        self.store = store
        _showsParts = State(initialValue: open)
        _showsDevices = State(initialValue: open)
    }

    enum Sheet: Identifiable, Equatable {
        case create, join, edit, code
        case offered(OfflineStore.Received)
        var id: String { "\(self)".prefix { $0 != "(" }.description }
    }

    /// 要用户确认的操作
    enum Ask: Equatable {
        case rotate, cleanOld, leave
        case remove(OfflineState.Device)
        case lose(OfflineStore.Blocked)
    }

    var body: some View {
        Section {
            if let s = store.state {
                if s.joined {
                    joined(s)
                } else {
                    start
                }
            } else {
                Text("正在读取…").foregroundStyle(.secondary)
            }
        } header: {
            Text("WebDAV 同步")
        }
        .onAppear { store.appear() }
        .onDisappear { store.disappear() }
        .onChange(of: store.blocked) { _, b in
            guard let b else { return }
            store.blocked = nil
            asking = .lose(b)
        }
        .onChange(of: store.offer) { _, v in
            guard let v else { return }
            store.offer = nil
            sheet = .offered(v)
        }
        .sheet(item: $sheet) { which in
            switch which {
            case .create: OfflineSetupSheet(store: store, mode: .create)
            case .join: OfflineSetupSheet(store: store, mode: .join)
            case .edit: OfflineSetupSheet(store: store, mode: .edit)
            case .code: OfflineCodeSheet(store: store)
            case .offered(let v): OfflineSetupSheet(store: store, mode: .offered(v))
            }
        }
        .confirmationDialog(asking.map(title) ?? "", isPresented: Binding(get: { asking != nil }, set: { if !$0 { asking = nil } }),
                            titleVisibility: .visible, presenting: asking) { ask in
            Button(action(ask), role: ask == .rotate ? nil : .destructive) { confirm(ask) }
        } message: { Text(message($0)) }
    }

    // MARK: - 未开启

    private var start: some View {
        HStack {
            VStack(alignment: .leading, spacing: 2) {
                Text("通过自己的网盘同步")
                Text("设备不在一处时也能同步，内容加密后上传").font(.pageCaption).foregroundStyle(.secondary)
            }
            Spacer()
            Button("加入…") { sheet = .join }.help("另一台设备已经开启时用")
            Button("开启…") { sheet = .create }
        }
    }

    // MARK: - 已开启

    @ViewBuilder
    private func joined(_ s: OfflineState) -> some View {
        HStack(spacing: 10) {
            Image(systemName: symbol(s)).foregroundStyle(color(s)).font(.pageTitle3).frame(width: 22)
            VStack(alignment: .leading, spacing: 2) {
                Text(store.working.map(progress) ?? (incomplete(s) ? String(localized: "需要重新填写设置") : OfflineText.title(s)))
                Text(store.working != nil ? OfflineText.lastCheck(s) : incomplete(s) ? String(localized: "本机没有存 WebDAV 的地址或密码") : OfflineText.detail(s, auto: store.auto)).font(.pageCaption).foregroundStyle(.secondary)
                    .fixedSize(horizontal: false, vertical: true)
            }
            Spacer()
            if store.working != nil {
                ProgressView().controlSize(.small)
                Button("取消") { store.cancel() }
            } else if incomplete(s) {
                Button("填写…") { sheet = .edit }
            } else if s.phase == .moved {
                Button("重新加入…") { sheet = .join }
            } else if s.phase == .waiting, s.error == "auth" {
                Button("修改设置…") { sheet = .edit }
            } else {
                Button("立即同步") { store.run(.sync) }
            }
            more(s)
        }
        if s.phase != .moved {
            Toggle(isOn: Binding(get: { store.auto }, set: { store.setAuto($0) })) {
                VStack(alignment: .leading, spacing: 2) {
                    Text("自动同步")
                    Text("离开电脑时上传，回来时下载").font(.pageCaption).foregroundStyle(.secondary)
                }
            }
            DisclosureGroup(isExpanded: $showsParts) {
                rows {
                    ForEach(OfflinePart.allCases, id: \.self) { part in
                        Toggle(part.title, isOn: Binding(get: { s.on.contains(part) }, set: { store.set(part, $0) }))
                    }
                    .disabled(store.working != nil)
                    Text("关闭后，已经同步到其他设备的内容会保留").font(.pageCaption).foregroundStyle(.secondary)
                }
            } label: {
                label(String(localized: "同步选项"), OfflinePart.allCases.filter(s.on.contains).map(\.title).joined(separator: "、"), $showsParts)
            }
            DisclosureGroup(isExpanded: $showsDevices) {
                rows { ForEach(s.current) { device($0) } }
            } label: {
                label(String(localized: "设备"), String(localized: "\(s.current.count) 台"), $showsDevices)
            }
        }
    }

    private func rows(@ViewBuilder _ content: () -> some View) -> some View {
        VStack(alignment: .leading, spacing: 14) { content() }
            .frame(maxWidth: .infinity, alignment: .leading)
            .padding(.top, 12)
            .padding(.bottom, 4)
    }

    private func label(_ title: String, _ summary: String, _ open: Binding<Bool>) -> some View {
        HStack {
            Text(title)
            Spacer()
            Text(summary.isEmpty ? String(localized: "未开启同步项") : summary).font(.pageCaption).foregroundStyle(.secondary)
        }
        .contentShape(Rectangle())
        .onTapGesture { withAnimation(.easeInOut(duration: 0.18)) { open.wrappedValue.toggle() } }
    }

    private func device(_ d: OfflineState.Device) -> some View {
        HStack(spacing: 10) {
            Image(systemName: d.platform == "android" ? "iphone" : "laptopcomputer").foregroundStyle(.tint).frame(width: 22)
            VStack(alignment: .leading, spacing: 2) {
                Text(d.isSelf ? String(localized: "\(OfflineText.name(d))（本机）") : OfflineText.name(d))
                Text(d.trouble.isEmpty ? OfflineText.uploaded(d) : OfflineText.trouble(d)).font(.pageCaption).foregroundStyle(.secondary)
            }
            Spacer()
            if !d.isSelf {
                Menu {
                    Button("清理…", role: .destructive) { asking = .remove(d) }
                } label: {
                    Image(systemName: "ellipsis.circle")
                }
                .menuStyle(.borderlessButton)
                .menuIndicator(.hidden)
                .fixedSize()
                .disabled(store.working != nil)
                .accessibilityLabel(Text("更多"))
            }
        }
    }

    private func more(_ s: OfflineState) -> some View {
        Menu {
            if s.phase != .moved {
                Button("复制加入信息") { copyInvite() }.disabled(store.service == nil)
                Button("查看同步码…") { sheet = .code }
                Divider()
                Button("更换同步码…") { asking = .rotate }
            }
            if s.oldSpaces > 0, s.phase != .moved { Button("清理旧文件…") { asking = .cleanOld } }
            Button("修改设置…") { sheet = .edit }
            Divider()
            Button("停用…", role: .destructive) { asking = .leave }
        } label: {
            Image(systemName: "ellipsis.circle")
        }
        .menuStyle(.borderlessButton)
        .menuIndicator(.hidden)
        .fixedSize()
        .disabled(store.working != nil)
        .accessibilityLabel(Text("更多"))
    }

    private func incomplete(_ s: OfflineState) -> Bool { s.phase != .moved && (store.service == nil || store.needsPassword) }

    private func symbol(_ s: OfflineState) -> String {
        if incomplete(s) || s.phase == .moved { return "exclamationmark.triangle.fill" }
        return switch s.phase {
        case .ok: "checkmark.circle.fill"
        case .waiting where s.error.isEmpty || s.error == "cancelled": "arrow.up.circle.fill"
        default: "exclamationmark.triangle.fill"
        }
    }

    private func color(_ s: OfflineState) -> Color {
        switch symbol(s) {
        case "checkmark.circle.fill": .green
        case "arrow.up.circle.fill": SyzygyTheme.accent
        default: .orange
        }
    }

    private func progress(_ task: OfflineTask) -> String {
        switch task {
        case .sync: String(localized: "正在同步…")
        case .rotate: String(localized: "正在更换…")
        case .cleanOld, .remove: String(localized: "正在清理…")
        }
    }

    private func copyInvite() {
        guard let service = store.service else { return }
        Task {
            guard let text = await store.secret({ try $0.core.invite(service) }) else { return }
            Clipboard.copySecret(text)
            AppToast.shared.show(String(localized: "已复制，请像密码一样保管，可以存进密码管理器"), .success)
        }
    }

    // MARK: - 确认

    private func title(_ a: Ask) -> String {
        switch a {
        case .rotate: String(localized: "更换同步码？")
        case .cleanOld: String(localized: "清理旧文件？")
        case .leave: String(localized: "停用 WebDAV 同步？")
        case .remove(let d): String(localized: "清理“\(OfflineText.name(d))”？")
        case .lose: String(localized: "有内容还没合并")
        }
    }

    private func action(_ a: Ask) -> String {
        switch a {
        case .rotate: String(localized: "更换")
        case .cleanOld, .remove: String(localized: "清理")
        case .leave: String(localized: "停用")
        case .lose(let b): b.task == .rotate ? String(localized: "仍然更换") : String(localized: "仍然清理")
        }
    }

    private func message(_ a: Ask) -> String {
        switch a {
        case .rotate: String(localized: "其他设备要用新的加入信息重新加入。如果是因为泄露，请同时更换 WebDAV 密码。要移除一台设备，请先在那台设备上停用。")
        case .cleanOld: String(localized: "更换同步码前的文件会从服务器上删除，删除前会再合并一次。")
        case .leave: String(localized: "本机不再同步，已有的词频等内容保留，服务器上的文件不会删除。请先存好加入信息，所有设备都停用后就无法找回。")
        case .remove: String(localized: "合并它的内容后，删除它在服务器上的文件。它再次同步时会重新出现，要彻底移除请更换同步码。")
        case .lose(let b):
            b.task == .rotate
                ? String(localized: "下面的内容不会带到新的同步里，对应的旧文件会保留到清理为止：") + "\n" + OfflineText.loss(b.devices)
                : String(localized: "继续后会失去下面的内容：") + "\n" + OfflineText.loss(b.devices)
        }
    }

    private func confirm(_ a: Ask) {
        switch a {
        case .rotate: store.run(.rotate)
        case .cleanOld: store.run(.cleanOld)
        case .leave: store.leave()
        case .remove(let d): store.run(.remove(slot: d.slot))
        case .lose(let b): store.run(b.task, force: true)
        }
    }
}

/// 查看同步码：默认遮住
struct OfflineCodeSheet: View {
    let store: OfflineStore
    @Environment(\.dismiss) private var dismiss
    @State private var code: String?

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            Text("同步码").font(.pageTitle2.weight(.semibold))
            Text("请像密码一样保管，可以存进密码管理器").font(.pageCallout).foregroundStyle(.secondary).padding(.top, 6)
            HStack {
                Text(verbatim: code ?? Array(repeating: "•••••", count: 5).joined(separator: "-"))
                    .font(.system(size: 16, design: .monospaced))
                    .privacySensitive()
                Spacer()
                Button(code == nil ? "显示" : "隐藏") {
                    if code != nil { code = nil } else { Task { code = await store.secret { try $0.core.code() } } }
                }
            }
            .padding(12)
            .background(.quaternary.opacity(0.35), in: RoundedRectangle(cornerRadius: 12, style: .continuous))
            .padding(.top, 18)
            HStack {
                Button("复制") {
                    Task {
                        guard let c = await store.secret({ try $0.core.code() }) else { return }
                        Clipboard.copySecret(c)
                        AppToast.shared.show(String(localized: "已复制"), .success)
                        dismiss()
                    }
                }
                Spacer()
                Button("完成") { dismiss() }.keyboardShortcut(.defaultAction)
            }
            .padding(.top, 18)
        }
        .padding(24)
        .frame(width: 440)
    }
}
