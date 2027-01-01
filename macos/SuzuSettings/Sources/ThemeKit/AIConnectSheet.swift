import SwiftUI

/// 绘境页头的入口
struct AIConnectButton: View {
    @State private var showing = false

    var body: some View {
        Button { showing = true } label: { Label("MCP", systemImage: "sparkles") }
            .buttonStyle(.bordered)
            .help("让 AI 助手通过 MCP 设计主题。")
            .sheet(isPresented: $showing) { AIConnectSheet() }
    }
}

/// 绘境里的“MCP”：列出本机装了的 AI 应用，点一下就能让它做主题
struct AIConnectSheet: View {
    @Environment(\.dismiss) private var dismiss
    var connect = AIConnect()
    var apps: [(client: AIConnect.Client, app: URL)] = AIConnect.installed()
    var userDataDir = AppearanceSettings.defaultUserDataDir
    @State private var enabled = false
    @State private var states: [AIConnect.Client: AIConnect.State] = [:]
    @State private var note: (text: String, failed: Bool)?

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            Text("MCP").font(.pageTitle2.weight(.semibold))
            Text("让 AI 助手通过 MCP 设计主题。")
                .font(.pageCallout)
                .foregroundStyle(.secondary)
                .padding(.top, 6)
            Toggle(isOn: Binding(get: { enabled }, set: { on in act { try allow(on); return "" } })) {
                VStack(alignment: .leading, spacing: 2) {
                    Text("启用 MCP 服务").font(.pageBody.weight(.medium))
                    Text("关闭后，已添加的应用保持不变。").font(.pageCallout).foregroundStyle(.secondary)
                }
                .frame(maxWidth: .infinity, alignment: .leading)
            }
            .toggleStyle(.switch)
            .padding(12)
            .background(.quaternary.opacity(0.35), in: RoundedRectangle(cornerRadius: 12, style: .continuous))
            .padding(.top, 18)
            VStack(spacing: 0) {
                ForEach(apps.filter { $0.client != .vscode }, id: \.client) { entry in
                    row(entry.client, NSWorkspace.shared.icon(forFile: entry.app.path))
                    Divider().padding(.leading, 56)
                }
                others
            }
            .background(.quaternary.opacity(0.35), in: RoundedRectangle(cornerRadius: 12, style: .continuous))
            .padding(.top, 12)
            HStack(alignment: .firstTextBaseline) {
                if let note, !note.text.isEmpty {
                    Label(note.text, systemImage: note.failed ? "exclamationmark.triangle" : "checkmark.circle")
                        .font(.pageCallout)
                        .foregroundStyle(note.failed ? AnyShapeStyle(.orange) : AnyShapeStyle(.secondary))
                        .fixedSize(horizontal: false, vertical: true)
                }
                Spacer(minLength: 12)
                Button("完成") { dismiss() }
                    .keyboardShortcut(.defaultAction)
            }
            .padding(.top, 18)
        }
        .padding(24)
        .frame(width: 440)
        .onAppear(perform: refresh)
    }

    private func row(_ client: AIConnect.Client, _ icon: NSImage) -> some View {
        HStack(spacing: 12) {
            Image(nsImage: icon).resizable().frame(width: 32, height: 32)
            Text(client.title).font(.pageBody.weight(.medium))
            Spacer()
            if states[client] == .added {
                Text("已添加").font(.pageCallout).foregroundStyle(.secondary)
                Button("移除") { set(client, false) }
            } else {
                Button(states[client] == .outdated ? "更新" : "添加") { add(client) }
            }
        }
        .padding(.horizontal, 12)
        .frame(height: 52)
        .accessibilityElement(children: .contain)
    }

    private var others: some View {
        HStack(spacing: 12) {
            Image(systemName: "ellipsis.circle").font(.system(size: 20)).foregroundStyle(.secondary).frame(width: 32, height: 32)
            Text("其他应用").font(.pageBody.weight(.medium))
            Spacer()
            Menu("更多") {
                if apps.contains(where: { $0.client == .vscode }) {
                    Button("添加到 VS Code") { add(.vscode) }
                    Divider()
                }
                Button("复制 MCP 配置") { copy(connect.configText) }
                Button("复制 Claude Code 命令") { copy(connect.claudeCodeCommand) }
                Button("复制 Codex 命令") { copy(connect.codexCommand) }
            }
            .fixedSize()
        }
        .padding(.horizontal, 12)
        .frame(height: 52)
    }

    private func add(_ client: AIConnect.Client) {
        if client == .antigravity || client == .codex { return set(client, true) }
        act {
            switch client {
            case .antigravity, .codex: break
            case .claude:
                let dir = FileManager.default.temporaryDirectory.appendingPathComponent("suzu-connect", isDirectory: true)
                let version = Bundle.main.infoDictionary?["CFBundleShortVersionString"] as? String ?? "1.0.0"
                let file = try connect.claudePackage(in: dir, version: version)
                guard let app = apps.first(where: { $0.client == .claude })?.app else { return "" }
                NSWorkspace.shared.open([file], withApplicationAt: app, configuration: NSWorkspace.OpenConfiguration())
            case .cursor, .vscode:
                guard let url = connect.link(client), NSWorkspace.shared.open(url) else { throw ThemeWorkshop.Failure(String(localized: "无法打开 \(client.title)")) }
            }
            try allow(true)
            return String(localized: "请在 \(client.title) 中确认")
        }
    }

    /// 能直接读写配置的两家，加了就能移除
    private func set(_ client: AIConnect.Client, _ on: Bool) {
        act {
            if client == .codex { try connect.setCodex(on) } else { try connect.setAntigravity(on) }
            if on { try allow(true) }
            return on ? String(localized: "已添加。请在 \(client.title) 中新建对话后使用。") : String(localized: "已从 \(client.title) 移除")
        }
    }

    /// 点“添加”或复制配置时一并打开，免得加完用不了。移除应用不关它
    private func allow(_ on: Bool) throws {
        if ThemeAccess.allowed(in: userDataDir) != on { try ThemeAccess.allow(on, in: userDataDir) }
    }

    private func refresh() {
        enabled = ThemeAccess.allowed(in: userDataDir)
        states[.antigravity] = connect.antigravityState()
        if apps.contains(where: { $0.client == .codex }) { states[.codex] = connect.codexState() }
    }

    private func copy(_ text: String) {
        act {
            NSPasteboard.general.clearContents()
            NSPasteboard.general.setString(text, forType: .string)
            try allow(true)
            return String(localized: "已复制")
        }
    }

    private func act(_ work: () throws -> String) {
        do { note = (try work(), false) } catch { note = (error.localizedDescription, true) }
        refresh()
    }
}
