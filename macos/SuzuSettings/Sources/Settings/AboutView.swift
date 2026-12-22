import AppKit
import SwiftUI

// MARK: - 关于

struct AboutView: View {
    @ObservedObject var store: SettingsStore

    private static let websiteURL = URL(string: "https://suzu-ime.com/")!
    private static let issuesURL = URL(string: "https://github.com/1zumiii/suzu-ime/issues")!
    private static let repoURL = URL(string: AppUpdater.repoWebURL)!
    private static let authorURL = URL(string: "https://github.com/1zumiii")!
    private static let licenseURL = URL(string: "https://github.com/1zumiii/suzu-ime/blob/main/LICENSE")!
    private static let noticeURL = URL(string: "https://github.com/1zumiii/suzu-ime/blob/main/NOTICE.md")!

    var body: some View {
        SettingsForm {
            Section {
                HStack(spacing: 16) {
                    Image(nsImage: NSApp.applicationIconImage)
                        .resizable()
                        .interpolation(.high)
                        .frame(width: 60, height: 60)
                        .shadow(color: .black.opacity(0.12), radius: 4, y: 2)
                        .accessibilityHidden(true)

                    VStack(alignment: .leading, spacing: 4) {
                        HStack(alignment: .firstTextBaseline, spacing: 8) {
                            Text("Suzu 输入法")
                                .font(.title3.weight(.semibold))
                            Text("v\(AppUpdater.currentVersion.description)")
                                .font(.callout.monospacedDigit())
                                .foregroundStyle(.secondary)
                        }
                        Text("基于 Rime 的开源本地 AI 拼音输入法。")
                            .font(.subheadline)
                            .foregroundStyle(.secondary)
                    }
                    Spacer(minLength: 0)
                }
                .padding(.vertical, 4)
            }

            UpdateSection(store: store)

            Section("项目与反馈") {
                linkRow("官方网站", detail: "suzu-ime.com", url: Self.websiteURL)
                linkRow("问题反馈", detail: "GitHub Issues", url: Self.issuesURL)
                linkRow("更新日志", detail: "GitHub Releases", url: AppUpdater.releasesPageURL)
                linkRow("开源仓库", detail: "github.com/1zumiii/suzu-ime", url: Self.repoURL)
            }

            Section {
                linkRow("作者", detail: "1zumiii", url: Self.authorURL)
                linkRow("开源协议", detail: "GPL-3.0", url: Self.licenseURL)
                linkRow("声明与致谢", detail: "NOTICE.md", url: Self.noticeURL)
            } header: {
                Text("作者与许可")
            } footer: {
                Text("基于 Rime、llama.cpp 与雾凇拼音等开源项目构建。")
            }
        }
    }

    private func linkRow(_ title: LocalizedStringKey, detail: String, url: URL) -> some View {
        LabeledContent(title) {
            Button {
                NSWorkspace.shared.open(url)
            } label: {
                HStack(spacing: 4) {
                    Text(detail)
                        .foregroundStyle(.secondary)
                    Image(systemName: "arrow.up.right")
                        .font(.caption.weight(.semibold))
                        .foregroundStyle(.tertiary)
                }
            }
            .buttonStyle(.plain)
            .help(url.absoluteString)
        }
    }
}

// MARK: - 软件更新

private struct UpdateSection: View {
    @ObservedObject var store: SettingsStore

    private static let byteFormatter: ByteCountFormatter = {
        let f = ByteCountFormatter()
        f.countStyle = .file
        return f
    }()

    var body: some View {
        Section {
            LabeledContent("当前版本") {
                HStack(spacing: 10) {
                    Text("v\(AppUpdater.currentVersion.description)")
                        .monospacedDigit()
                        .foregroundStyle(.secondary)
                    if case .checking = store.updatePhase {
                        ProgressView()
                            .controlSize(.small)
                    } else if case .downloading = store.updatePhase {
                        EmptyView()
                    } else {
                        Button("检查更新") { store.checkForUpdates() }
                            .controlSize(.small)
                    }
                }
            }

            if CommandLine.arguments.contains(UpdateHandoff.restartedFlag) {
                Label("更新已完成。如果已打开的应用（例如微信）无法用 Suzu 打字，请重新打开该应用。", systemImage: "info.circle")
                    .font(.callout)
                    .foregroundStyle(.secondary)
            }

            Toggle(isOn: Binding(
                get: { store.updateState.autoCheckEnabled },
                set: { store.setAutoCheckUpdates($0) }
            )) {
                VStack(alignment: .leading, spacing: 2) {
                    Text("自动检查更新")
                    Text("每 6 小时检查一次并在应用内提示，同一版本系统通知每 3 天最多一次。")
                        .font(.caption)
                        .foregroundStyle(.secondary)
                }
            }

            phaseContent
        } header: {
            Text("软件更新")
        }
    }

    @ViewBuilder
    private var phaseContent: some View {
        switch store.updatePhase {
        case .idle:
            EmptyView()

        case .checking:
            Text("正在检查 GitHub Release…")
                .font(.callout)
                .foregroundStyle(.secondary)

        case .upToDate:
            Text("当前已是最新版本。")
                .font(.callout)
                .foregroundStyle(.secondary)

        case .available(let release):
            HStack(spacing: 8) {
                Text("发现新版本 v\(release.version.description)")
                    .font(.callout.weight(.semibold))
                if release.assetSize > 0 {
                    Text(Self.byteFormatter.string(fromByteCount: release.assetSize))
                        .font(.caption)
                        .foregroundStyle(.secondary)
                }
                Spacer()
                Button("查看更新") { store.showUpdateSheet = true }
                    .buttonStyle(.borderedProminent)
                    .controlSize(.small)
            }
            .padding(.vertical, 2)

        case .downloading(let release, let received, let total):
            VStack(alignment: .leading, spacing: 6) {
                HStack {
                    Text("正在下载 v\(release.version.description)…")
                        .font(.callout)
                    Spacer()
                    if total > 0 {
                        Text("\(Self.byteFormatter.string(fromByteCount: received)) / \(Self.byteFormatter.string(fromByteCount: total))")
                            .font(.caption.monospacedDigit())
                            .foregroundStyle(.secondary)
                    } else {
                        Text(Self.byteFormatter.string(fromByteCount: received))
                            .font(.caption.monospacedDigit())
                            .foregroundStyle(.secondary)
                    }
                    Button("取消") { store.cancelUpdateDownload() }
                        .controlSize(.small)
                }
                if total > 0 {
                    ProgressView(value: Double(received), total: Double(total))
                } else {
                    ProgressView()
                }
            }
            .padding(.vertical, 2)

        case .readyToInstall(let release, let fileURL):
            HStack {
                Text("已打开 v\(release.version.description) 安装器，请按提示完成更新。")
                    .font(.callout)
                    .foregroundStyle(.secondary)
                Spacer()
                Button("重新打开安装器") { NSWorkspace.shared.open(fileURL) }
                    .controlSize(.small)
            }

        case .failed(let message):
            HStack {
                Text(message)
                    .font(.callout)
                    .foregroundStyle(.orange)
                Spacer()
                Button("打开发布页") { NSWorkspace.shared.open(AppUpdater.releasesPageURL) }
                    .controlSize(.small)
            }
        }
    }
}
