import AppKit
import SwiftUI

// MARK: - 状态与诊断

struct StatusView: View {
    @ObservedObject var store: SettingsStore

    private static let dateFormatter: DateFormatter = {
        let f = DateFormatter()
        f.dateFormat = "yyyy-MM-dd HH:mm:ss"
        return f
    }()

    var body: some View {
        VStack(spacing: 0) {
            Form {
                if let note = store.statusActionNote {
                    Section {
                        Text(note).foregroundStyle(.secondary)
                    }
                }

                UpdateSection(store: store)

                Section("运行环境") {
                    LabeledContent("用户数据目录") {
                        Text(store.statusInfo.userDataDir.path)
                            .font(.caption.monospaced())
                            .foregroundStyle(.secondary)
                            .textSelection(.enabled)
                    }
                    LabeledContent("AI 模型权重") {
                        if store.statusInfo.modelExists, let mb = store.statusInfo.modelSizeMB {
                            Text(store.statusInfo.modelIsSymlink
                                 ? "已就绪（\(String(format: "%.1f", mb)) MB，链接到其他目录）"
                                 : "已就绪（\(String(format: "%.1f", mb)) MB）")
                                .foregroundStyle(.green)
                        } else {
                            Text("未配置模型权重")
                                .foregroundStyle(.orange)
                        }
                    }
                    LabeledContent("模型词表") {
                        Text(store.statusInfo.vocabExists ? String(localized: "已就绪") : String(localized: "缺失"))
                            .foregroundStyle(store.statusInfo.vocabExists ? .green : .orange)
                    }
                    LabeledContent("辅助功能权限") {
                        switch AccessibilityStatus.read(userDataDir: store.statusInfo.userDataDir) {
                        case true?: Text("已允许").foregroundStyle(.green)
                        case false?: Text("未允许（候选不参考上下文）").foregroundStyle(.orange)
                        case nil: Text("尚无记录").foregroundStyle(.secondary)
                        }
                    }
                    LabeledContent("AI 熔断状态") {
                        Text(store.statusInfo.breakerTripped ? String(localized: "已熔断（可在输入法菜单恢复）") : String(localized: "正常"))
                            .foregroundStyle(store.statusInfo.breakerTripped ? .orange : .green)
                    }
                    LabeledContent("最近部署时间") {
                        if let builtAt = store.statusInfo.builtAt {
                            Text(Self.dateFormatter.string(from: builtAt))
                                .monospacedDigit()
                                .foregroundStyle(.secondary)
                        } else {
                            Text("尚未部署")
                                .foregroundStyle(.secondary)
                        }
                    }
                    LabeledContent("自定义候选映射") {
                        Text(String(localized: "\(store.statusInfo.emojiCount) 条"))
                            .monospacedDigit()
                            .foregroundStyle(.secondary)
                    }
                }

                Section {
                    HStack(spacing: 10) {
                        Button("导出设置…") { store.exportSettings() }
                        Button("导入设置…") { store.importSettings() }
                    }
                    if let note = store.backupNote {
                        Text(note).font(.caption).foregroundStyle(.secondary)
                    }
                    if let err = store.backupError {
                        Text(err).font(.caption).foregroundStyle(.red)
                    }
                } header: {
                    Text("设置备份")
                } footer: {
                    Text("包含输入设置、快捷键、候选映射和外观，不含词库、个人习惯和模型。可用于重装或换电脑。")
                }

                Section("快捷操作") {
                    HStack(spacing: 10) {
                        Button("打开数据目录") { NSWorkspace.shared.open(store.statusInfo.userDataDir) }
                        Button("打开日志目录") {
                            let target = FileManager.default.fileExists(atPath: store.statusInfo.logDir.path)
                                ? store.statusInfo.logDir : store.statusInfo.userDataDir
                            NSWorkspace.shared.open(target)
                        }
                    }
                }
            }
            .formStyle(.grouped)

            Divider()
            HStack {
                Button("刷新状态") { store.refreshStatus() }
                Spacer()
                Button("同步用户数据") { store.triggerSyncFromStatus() }
                Button("重新部署") { store.triggerDeployFromStatus() }
                    .buttonStyle(.borderedProminent)
            }
            .padding(.horizontal, 18)
            .padding(.vertical, 12)
        }
        .onAppear { store.refreshStatus() }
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

            Toggle(isOn: Binding(
                get: { store.updateState.autoCheckEnabled },
                set: { store.setAutoCheckUpdates($0) }
            )) {
                VStack(alignment: .leading, spacing: 2) {
                    Text("自动检查更新")
                    Text("每天检查一次并在应用内提示，系统通知每 3 天最多一次。")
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
            VStack(alignment: .leading, spacing: 8) {
                HStack {
                    Text("发现新版本 v\(release.version.description)")
                        .font(.callout.weight(.semibold))
                    if release.assetSize > 0 {
                        Text(Self.byteFormatter.string(fromByteCount: release.assetSize))
                            .font(.caption)
                            .foregroundStyle(.secondary)
                    }
                    Spacer()
                }
                if !release.notes.isEmpty {
                    ScrollView {
                        Text(release.notes)
                            .font(.caption)
                            .foregroundStyle(.secondary)
                            .frame(maxWidth: .infinity, alignment: .leading)
                            .textSelection(.enabled)
                    }
                    .frame(maxHeight: 110)
                    .padding(8)
                    .background(Color.secondary.opacity(0.08), in: RoundedRectangle(cornerRadius: 6))
                }
                HStack(spacing: 8) {
                    Button("下载并安装") { store.downloadAndInstallUpdate(release) }
                        .buttonStyle(.borderedProminent)
                        .controlSize(.small)
                    Button("打开发布页") { NSWorkspace.shared.open(release.htmlURL) }
                        .controlSize(.small)
                    Spacer()
                    Button("跳过此版本") { store.skipAvailableUpdate(release) }
                        .buttonStyle(.borderless)
                        .foregroundStyle(.secondary)
                        .controlSize(.small)
                }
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
