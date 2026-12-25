import SwiftUI

/// 画廊里的“接入 AI”：列出本机装了的 AI 应用，点一下就能让它做主题
struct AIConnectSheet: View {
    @Environment(\.dismiss) private var dismiss
    var connect = AIConnect()
    var apps: [(client: AIConnect.Client, app: URL)] = AIConnect.installed()
    @State private var antigravity = AIConnect.State.absent
    @State private var note: (text: String, failed: Bool)?

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            Text("接入 AI").font(.title2.weight(.semibold))
            Text("让 AI 帮你做主题。它能自己看预览，做好后存进“我的主题”。")
                .font(.callout)
                .foregroundStyle(.secondary)
                .padding(.top, 6)
            VStack(spacing: 0) {
                ForEach(apps, id: \.client) { entry in
                    row(entry.client, NSWorkspace.shared.icon(forFile: entry.app.path))
                    Divider().padding(.leading, 56)
                }
                others
            }
            .background(.quaternary.opacity(0.35), in: RoundedRectangle(cornerRadius: 12, style: .continuous))
            .padding(.top, 18)
            HStack(alignment: .firstTextBaseline) {
                if let note {
                    Label(note.text, systemImage: note.failed ? "exclamationmark.triangle" : "checkmark.circle")
                        .font(.callout)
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
        .onAppear { antigravity = connect.antigravityState() }
    }

    private func row(_ client: AIConnect.Client, _ icon: NSImage) -> some View {
        HStack(spacing: 12) {
            Image(nsImage: icon).resizable().frame(width: 32, height: 32)
            Text(client.title).font(.body.weight(.medium))
            Spacer()
            if client == .antigravity, antigravity == .added {
                Text("已添加").font(.callout).foregroundStyle(.secondary)
                Button("移除") { act { try connect.setAntigravity(false); return String(localized: "已从 Antigravity 移除") } }
            } else {
                Button(client == .antigravity && antigravity == .outdated ? "更新" : "添加") { add(client) }
            }
        }
        .padding(.horizontal, 12)
        .frame(height: 52)
        .accessibilityElement(children: .contain)
    }

    private var others: some View {
        HStack(spacing: 12) {
            Image(systemName: "ellipsis.circle").font(.system(size: 20)).foregroundStyle(.secondary).frame(width: 32, height: 32)
            Text("其他应用").font(.body.weight(.medium))
            Spacer()
            Menu("复制") {
                Button("MCP 配置") { copy(connect.configText) }
                Button("Claude Code 命令") { copy(connect.claudeCodeCommand) }
                Button("Codex 命令") { copy(connect.codexCommand) }
            }
            .fixedSize()
        }
        .padding(.horizontal, 12)
        .frame(height: 52)
    }

    private func add(_ client: AIConnect.Client) {
        act {
            switch client {
            case .antigravity:
                try connect.setAntigravity(true)
                return String(localized: "已添加。在 Antigravity 里新开一个对话就能用")
            case .claude:
                let dir = FileManager.default.temporaryDirectory.appendingPathComponent("suzu-connect", isDirectory: true)
                let version = Bundle.main.infoDictionary?["CFBundleShortVersionString"] as? String ?? "1.0.0"
                let file = try connect.claudePackage(in: dir, version: version)
                guard let app = apps.first(where: { $0.client == .claude })?.app else { return "" }
                NSWorkspace.shared.open([file], withApplicationAt: app, configuration: NSWorkspace.OpenConfiguration())
            case .cursor, .vscode:
                guard let url = connect.link(client), NSWorkspace.shared.open(url) else { throw ThemeWorkshop.Failure(String(localized: "打不开 \(client.title)")) }
            }
            return String(localized: "请在 \(client.title) 里确认")
        }
    }

    private func copy(_ text: String) {
        NSPasteboard.general.clearContents()
        NSPasteboard.general.setString(text, forType: .string)
        note = (String(localized: "已复制"), false)
    }

    private func act(_ work: () throws -> String) {
        do { note = (try work(), false) } catch { note = (error.localizedDescription, true) }
        antigravity = connect.antigravityState()
    }
}
