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
            SettingsForm {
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
        .appToastClearance(56)   // 底部按钮栏
    }
}
