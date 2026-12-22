import SwiftUI

// MARK: - 设备同步（ime-201）
//
// “同步与迁移”页：上面是设备同步，下面是从鼠须管迁移。
// 同步服务在输入法进程里（那里持有 Rime）。本页经控制通道每秒读一次状态；
// 输入法只在本页打开时接通蓝牙，离开就断开。

struct SyncPeer: Identifiable, Sendable {
    let id: String
    let name: String
    let platform: String
    let userdb: Bool
    let cold: Bool        // 小黑屋（删词、隐藏、降频、置顶）双向同步
    let recent: Bool      // 最近用词双向同步
    let mapping: Bool      // 候选映射双向同步
    let host: Bool        // 本机是主机：配置从主机单向覆盖连接方
    let config: Bool      // 主机是否把配置同步给连接方（开关在主机上）
    let lastMs: Double
    let lastOk: Bool
    let lastError: String
}

struct SyncNearby: Identifiable, Sendable {
    let id: String
    let name: String
    let platform: String
}

struct SyncPrompt: Equatable, Sendable {
    let peer: String
    let name: String
    let code: String
    let host: Bool        // 本机在这次配对里是主机
}

@MainActor
final class SyncStore: ObservableObject {
    @Published var available = true
    @Published var error: String?
    @Published var myName = ""
    @Published var peers: [SyncPeer] = []
    @Published var nearby: [SyncNearby] = []
    @Published var busy: Set<String> = []
    @Published var progress: [String: String] = [:]

    func progressText(_ id: String) -> String {
        switch progress[id] {
        case "connect": "正在连接…"
        case "prepare": "正在准备数据…"
        case "transfer": "正在传输…"
        case "merge": "正在合并数据…"
        case "wait": "等待对方完成…"
        default: "正在同步…"
        }
    }
    @Published var pairing = false
    @Published var nearbyOn = false
    @Published var radio = ""           // 蓝牙状态，取值见 SyncBluetooth.Radio
    @Published var prompt: SyncPrompt?

    private let userDataDir: URL
    private var timer: Timer?
    private var lastSeq = -1
    private var inFlight = false

    init(userDataDir: URL) {
        self.userDataDir = userDataDir
    }

    func appear() {
        refresh()
        timer?.invalidate()
        timer = Timer.scheduledTimer(withTimeInterval: 0.2, repeats: true) { [weak self] _ in
            Task { @MainActor in
                guard let self else { return }
                self.refresh()
                if self.busy.isEmpty { self.timer?.fireDate = Date(timeIntervalSinceNow: 1) }
            }
        }
    }

    func disappear() {
        timer?.invalidate()
        timer = nil
        send(.init(action: "sync.leave"))
    }

    func refresh() { send(.init(action: "sync.state")) }
    func setNearby(_ on: Bool) {
        nearbyOn = on
        send(.init(action: "sync.nearby", accept: on))
    }
    /// asHost：本机做主机（本机的配置同步给对方），否则对方做主机
    func pair(_ n: SyncNearby, asHost: Bool) { send(.init(action: "sync.pair", peer: n.id, accept: asHost)) }
    func confirm(_ accept: Bool) {
        guard let p = prompt else { return }
        prompt = nil
        send(.init(action: "sync.confirm", peer: p.peer, accept: accept))
    }
    func syncNow(_ p: SyncPeer) {
        busy.insert(p.id)
        progress[p.id] = "connect"
        timer?.fireDate = Date(timeIntervalSinceNow: 0.2)
        send(.init(action: "sync.now", peer: p.id))
    }
    func setUserdb(_ p: SyncPeer, _ on: Bool) { setPeer(p, ["userdb": on]) }
    func setCold(_ p: SyncPeer, _ on: Bool) { setPeer(p, ["cold": on]) }
    func setRecent(_ p: SyncPeer, _ on: Bool) { setPeer(p, ["recent": on]) }
    func setMapping(_ p: SyncPeer, _ on: Bool) { setPeer(p, ["mapping": on]) }
    func setConfig(_ p: SyncPeer, _ on: Bool) { setPeer(p, ["config": on]) }
    func forget(_ p: SyncPeer) { send(.init(action: "sync.forget", peer: p.id)) }

    private func setPeer(_ p: SyncPeer, _ prefs: [String: Any]) {
        let data = (try? JSONSerialization.data(withJSONObject: prefs)) ?? Data("{}".utf8)
        send(.init(action: "sync.set_peer", peer: p.id, prefs: String(decoding: data, as: UTF8.self)))
    }

    private func send(_ req: UserDictControlIPC.Request) {
        // 状态轮询不排队：上一次还没回来就跳过；操作总是发出
        if req.action == "sync.state" {
            if inFlight { return }
            inFlight = true
        }
        let dir = userDataDir
        Task.detached(priority: .userInitiated) {
            let result = UserDictControlIPC.send(request: req, userDataDir: dir, timeoutSec: 5)
            await MainActor.run {
                if req.action == "sync.state" { self.inFlight = false }
                self.apply(result)
            }
        }
    }

    private func apply(_ result: Result<UserDictControlIPC.Response, UserDictControlIPC.ClientError>) {
        switch result {
        case .failure(let e):
            available = false
            error = e.localizedDescription
        case .success(let r):
            let o = (try? JSONSerialization.jsonObject(with: Data(r.json.utf8))) as? [String: Any] ?? [:]
            guard r.status == 0 else {
                if r.status == 3 { available = false }
                error = o["error"] as? String
                if available, let error { AppToast.shared.show(error, .error) }
                return
            }
            available = true
            error = nil
            parse(o)
        }
    }

    private func parse(_ o: [String: Any]) {
        myName = o["name"] as? String ?? ""
        peers = (o["peers"] as? [[String: Any]] ?? []).map {
            SyncPeer(id: $0["id"] as? String ?? "", name: $0["name"] as? String ?? "",
                     platform: $0["platform"] as? String ?? "", userdb: $0["userdb"] as? Bool ?? true,
                     cold: $0["cold"] as? Bool ?? true, recent: $0["recent"] as? Bool ?? true,
                     mapping: $0["mapping"] as? Bool ?? true,
                     host: $0["role"] as? String == "host", config: $0["config"] as? Bool ?? true,
                     lastMs: ($0["last_ms"] as? NSNumber)?.doubleValue ?? 0,
                     lastOk: $0["last_ok"] as? Bool ?? false, lastError: $0["last_error"] as? String ?? "")
        }
        nearby = (o["nearby"] as? [[String: Any]] ?? []).map {
            SyncNearby(id: $0["id"] as? String ?? "", name: $0["name"] as? String ?? "", platform: $0["platform"] as? String ?? "")
        }.sorted { $0.name < $1.name }
        busy = Set(o["busy"] as? [String] ?? [])
        progress = o["progress"] as? [String: String] ?? [:]
        pairing = o["pairing"] as? Bool ?? false
        nearbyOn = o["nearby_on"] as? Bool ?? false
        radio = o["radio"] as? String ?? ""
        if let p = o["prompt"] as? [String: Any] {
            let next = SyncPrompt(peer: p["peer"] as? String ?? "", name: p["name"] as? String ?? "", code: p["code"] as? String ?? "",
                                  host: p["role"] as? String == "host")
            if prompt != next { prompt = next }
        } else {
            prompt = nil
        }
        let notices = o["notices"] as? [[String: Any]] ?? []
        let newest = notices.compactMap { ($0["seq"] as? NSNumber)?.intValue }.max() ?? 0
        if lastSeq < 0 {
            lastSeq = newest   // 打开页面前的结果不再提示
        } else if let n = notices.first(where: { ($0["seq"] as? NSNumber)?.intValue == newest }), newest > lastSeq {
            lastSeq = newest
            let ok = n["ok"] as? Bool ?? false
            let text = n["text"] as? String ?? ""
            if n["pair"] as? Bool ?? false {
                AppToast.shared.show(String(localized: "配对没有完成：\(text)"), .error)
            } else if ok {
                AppToast.shared.show(text.isEmpty ? String(localized: "同步完成") : text, .success)
            } else {
                AppToast.shared.show(String(localized: "同步失败：\(text)"), .error)
            }
        }
    }

    func isNear(_ p: SyncPeer) -> Bool { nearby.contains { $0.id == p.id } }
}

struct SyncView: View {
    @ObservedObject var settings: SettingsStore
    @StateObject private var store: SyncStore
    @State private var forgetting: SyncPeer?
    @State private var nearbyAsHost: [String: Bool] = [:]
    @State private var expandedPeers: Set<String> = []

    init(settings: SettingsStore) {
        self.settings = settings
        _store = StateObject(wrappedValue: SyncStore(userDataDir: settings.userDataDir))
    }

    var body: some View {
        SettingsForm {
            if !store.available {
                Section {
                    Text(store.error ?? String(localized: "未连接到 Suzu 输入法进程，请先切换到 Suzu 输入法后再试。"))
                        .foregroundStyle(.secondary)
                }
            } else {
                Section("本机") {
                    LabeledContent("设备名称") {
                        Text(store.myName).foregroundStyle(.secondary)
                    }
                }

                if store.peers.isEmpty {
                    Section("已配对的设备") {
                        Text("暂无已配对的设备")
                            .foregroundStyle(.secondary)
                            .frame(maxWidth: .infinity, alignment: .center)
                            .padding(.vertical, 12)
                    }
                } else {
                    ForEach(Array(store.peers.enumerated()), id: \.element.id) { i, p in
                        peerSection(p, first: i == 0)
                    }
                }

                Section {
                    Toggle(isOn: Binding(get: { store.nearbyOn }, set: { store.setNearby($0) })) {
                        VStack(alignment: .leading, spacing: 2) {
                            Text("发现附近的设备")
                            Text("通过蓝牙直接连接，不需要网络。关闭后本机也不会被发现").font(.caption).foregroundStyle(.secondary)
                        }
                    }
                    if store.nearbyOn {
                        let paired = Set(store.peers.map(\.id))
                        ForEach(store.nearby.filter { !paired.contains($0.id) }) { n in
                            HStack(spacing: 12) {
                                Label(n.name, systemImage: icon(n.platform))
                                Spacer()
                                Picker("本机角色", selection: Binding(
                                    get: { nearbyAsHost[n.id] ?? true },
                                    set: { nearbyAsHost[n.id] = $0 }
                                )) {
                                    Text("主机").tag(true)
                                    Text("连接方").tag(false)
                                }
                                .pickerStyle(.radioGroup)
                                .horizontalRadioGroupLayout()
                                .labelsHidden()
                                .disabled(store.pairing)
                                Button(store.pairing ? String(localized: "正在连接…") : String(localized: "配对")) {
                                    store.pair(n, asHost: nearbyAsHost[n.id] ?? true)
                                }
                                .disabled(store.pairing)
                            }
                        }
                        radioRow(waiting: !store.nearby.contains { !paired.contains($0.id) })
                    }
                } header: {
                    Text("附近的设备")
                } footer: {
                    if store.nearbyOn { Text("配对和同步时，请在两台设备上都打开同步页面，离开后连接会断开。") }
                }
            }

            MigrationSections(store: settings)
        }
        .onAppear { store.appear() }
        .onDisappear { store.disappear() }
        .sheet(isPresented: Binding(get: { store.prompt != nil }, set: { if !$0 { store.confirm(false) } })) {
            if let p = store.prompt { pairSheet(p) }
        }
        .confirmationDialog("解除配对", isPresented: Binding(get: { forgetting != nil }, set: { if !$0 { forgetting = nil } }),
                            presenting: forgetting) { p in
            Button("解除配对", role: .destructive) { store.forget(p) }
        } message: { p in
            Text("之后与“\(p.name)”不再同步，要同步得重新配对。")
        }
    }

    @ViewBuilder
    private func radioRow(waiting: Bool) -> some View {
        switch store.radio {
        case "denied":
            HStack {
                Text("Suzu 没有使用蓝牙的权限").foregroundStyle(.secondary)
                Spacer()
                Button("打开系统设置") {
                    if let url = URL(string: "x-apple.systempreferences:com.apple.preference.security?Privacy_Bluetooth") { NSWorkspace.shared.open(url) }
                }
            }
        case "disabled":
            Text("蓝牙已关闭，请先在系统设置中打开").foregroundStyle(.secondary)
        case "unsupported":
            Text("这台 Mac 不支持蓝牙同步").foregroundStyle(.secondary)
        default:
            if waiting {
                HStack(spacing: 8) {
                    ProgressView().controlSize(.small)
                    Text("正在等待附近的设备…").foregroundStyle(.secondary)
                }
            }
        }
    }

    @ViewBuilder
    private func peerSection(_ p: SyncPeer, first: Bool) -> some View {
        let expanded = Binding<Bool>(
            get: { expandedPeers.contains(p.id) },
            set: { on in
                if on { expandedPeers.insert(p.id) } else { expandedPeers.remove(p.id) }
            }
        )
        Section {
            HStack {
                Image(systemName: icon(p.platform)).foregroundStyle(.tint).frame(width: 22)
                VStack(alignment: .leading, spacing: 2) {
                    HStack(spacing: 6) {
                        Text(p.name.isEmpty ? p.id : p.name)
                        roleBadge(host: p.host)
                    }
                    Text(status(p)).font(.caption).foregroundStyle(.secondary)
                }
                Spacer()
                if store.busy.contains(p.id) {
                    ProgressView().controlSize(.small)
                    Text(store.progressText(p.id)).foregroundStyle(.secondary)
                } else {
                    Button("立即同步") { store.syncNow(p) }
                        .disabled(!store.isNear(p))
                }
            }
            DisclosureGroup(isExpanded: expanded) {
                VStack(alignment: .leading, spacing: 0) {
                    Divider().padding(.top, 8)
                    Toggle(isOn: Binding(get: { p.userdb }, set: { store.setUserdb(p, $0) })) {
                        VStack(alignment: .leading, spacing: 2) {
                            Text("同步词频")
                            Text("合并两台设备的用户词典").font(.caption).foregroundStyle(.secondary)
                        }
                    }
                    .padding(.vertical, 10)

                    Divider()
                    Toggle(isOn: Binding(get: { p.cold }, set: { store.setCold(p, $0) })) {
                        VStack(alignment: .leading, spacing: 2) {
                            Text("同步小黑屋")
                            Text("合并删词、隐藏与置顶记录").font(.caption).foregroundStyle(.secondary)
                        }
                    }
                    .padding(.vertical, 10)

                    Divider()
                    Toggle(isOn: Binding(get: { p.recent }, set: { store.setRecent(p, $0) })) {
                        VStack(alignment: .leading, spacing: 2) {
                            Text("同步最近用词")
                            Text("合并两台设备的近期用词").font(.caption).foregroundStyle(.secondary)
                        }
                    }
                    .padding(.vertical, 10)

                    Divider()
                    Toggle(isOn: Binding(get: { p.mapping }, set: { store.setMapping(p, $0) })) {
                        VStack(alignment: .leading, spacing: 2) {
                            Text("同步候选映射")
                            Text("双向合并，删除的映射也会同步").font(.caption).foregroundStyle(.secondary)
                        }
                    }
                    .padding(.vertical, 10)

                    Divider()
                    if p.host {
                        Toggle(isOn: Binding(get: { p.config }, set: { store.setConfig(p, $0) })) {
                            VStack(alignment: .leading, spacing: 2) {
                                Text("同步配置到对方")
                                Text("本机是主机，本机的配置会整份覆盖 \(p.name)").font(.caption).foregroundStyle(.secondary)
                            }
                        }
                        .padding(.vertical, 10)
                    } else {
                        LabeledContent("同步配置") {
                            Text("由主机 \(p.name) 决定").foregroundStyle(.secondary)
                        }
                        .padding(.vertical, 10)
                    }
                }
            } label: {
                HStack {
                    Text("同步选项")
                    Spacer()
                    Text(peerOptionsSummary(p))
                        .font(.caption)
                        .foregroundStyle(.secondary)
                }
                .contentShape(Rectangle())
                .onTapGesture {
                    withAnimation(.easeInOut(duration: 0.18)) {
                        if expandedPeers.contains(p.id) { expandedPeers.remove(p.id) }
                        else { expandedPeers.insert(p.id) }
                    }
                }
            }
            Button("解除配对", role: .destructive) { forgetting = p }
                .foregroundStyle(.red)
        } header: {
            if first { Text("已配对的设备") }
        }
    }

    private func peerOptionsSummary(_ p: SyncPeer) -> String {
        var items: [String] = []
        if p.userdb { items.append(String(localized: "词频")) }
        if p.cold { items.append(String(localized: "小黑屋")) }
        if p.recent { items.append(String(localized: "最近用词")) }
        if p.mapping { items.append(String(localized: "候选映射")) }
        if p.host && p.config { items.append(String(localized: "配置")) }
        return items.isEmpty ? String(localized: "未开启同步项") : items.joined(separator: "、")
    }

    private func pairSheet(_ p: SyncPrompt) -> some View {
        VStack(spacing: 14) {
            Image(systemName: "lock.shield").font(.system(size: 32)).foregroundStyle(.tint)
            HStack(spacing: 8) {
                Text("确认配对码").font(.title3)
                roleBadge(host: p.host)
            }
            Text(p.code.count == 6 ? "\(p.code.prefix(3)) \(p.code.suffix(3))" : p.code)
                .font(.system(size: 40, weight: .bold, design: .rounded))
            Text("请确认 \(p.name) 上显示的配对码一致。\n两台设备均确认后即可完成配对。")
                .multilineTextAlignment(.center)
                .foregroundStyle(.secondary)
            HStack {
                Button("取消") { store.confirm(false) }
                    .keyboardShortcut(.cancelAction)
                Button("确认配对") { store.confirm(true) }
                    .buttonStyle(.borderedProminent)
                    .keyboardShortcut(.defaultAction)
            }
        }
        .padding(28)
        .frame(width: 380)
    }

    private func roleBadge(host: Bool) -> some View {
        Text(host ? "主机" : "连接方")
            .font(.caption.weight(.medium))
            .foregroundStyle(host ? Color.accentColor : Color.secondary)
            .padding(.horizontal, 8)
            .padding(.vertical, 2)
            .background((host ? Color.accentColor : Color.secondary).opacity(0.14), in: Capsule())
    }

    private func status(_ p: SyncPeer) -> String {
        var s: String
        if p.lastMs <= 0 {
            s = String(localized: "还没有同步过")
        } else if Date().timeIntervalSince1970 - p.lastMs / 1000 < 60 {
            s = p.lastOk ? String(localized: "上次同步：刚刚") : String(localized: "上次同步失败：\(p.lastError)")
        } else {
            let when = RelativeDateTimeFormatter().localizedString(for: Date(timeIntervalSince1970: p.lastMs / 1000), relativeTo: Date())
            s = p.lastOk ? String(localized: "上次同步：\(when)") : String(localized: "上次同步失败（\(when)）：\(p.lastError)")
        }
        if !store.isNear(p) { s += " · " + String(localized: "不在附近") }
        return s
    }

    private func icon(_ platform: String) -> String {
        switch platform {
        case "android": return "iphone"
        case "macos", "windows": return "laptopcomputer"
        default: return "desktopcomputer"
        }
    }
}
