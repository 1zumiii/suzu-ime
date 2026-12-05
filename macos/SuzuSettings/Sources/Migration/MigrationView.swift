import AppKit
import SwiftUI

// MARK: - 从鼠须管迁移

struct MigrationView: View {
    @ObservedObject var store: SettingsStore

    var body: some View {
        VStack(spacing: 0) {
            Form {
                if !store.inspection.rimeDirExists {
                    Section("鼠须管数据") {
                        Text("未检测到 ~/Library/Rime 目录")
                            .foregroundStyle(.secondary)
                    }
                } else {
                    Section {
                        Toggle(isOn: $store.migrationOptions.copyUserDB) {
                            VStack(alignment: .leading, spacing: 2) {
                                Text("用户词频")
                                Text(userDBSubtitle)
                                    .font(.caption)
                                    .foregroundStyle(.secondary)
                            }
                        }
                        .disabled(!store.inspection.hasUserDB)

                        Toggle(isOn: $store.migrationOptions.copyHabits) {
                            VStack(alignment: .leading, spacing: 2) {
                                Text("个人习惯与自定义短语")
                                Text(habitsSubtitle)
                                    .font(.caption)
                                    .foregroundStyle(.secondary)
                            }
                        }
                        .disabled(store.inspection.habitFiles.isEmpty)

                        Toggle(isOn: $store.migrationOptions.linkModel) {
                            VStack(alignment: .leading, spacing: 2) {
                                Text("AI 模型和语法模型")
                                Text(modelSubtitle)
                                    .font(.caption)
                                    .foregroundStyle(.secondary)
                            }
                        }
                        .disabled(!store.inspection.hasModel)
                    } header: {
                        Text("可迁移项")
                    } footer: {
                        Text("仅只读导入，不会改动鼠须管目录。")
                    }
                }

                if let report = store.migrationReport {
                    Section("迁移结果") {
                        ForEach(report.migrated, id: \.self) { line in
                            Label(line, systemImage: "checkmark.circle.fill")
                                .foregroundStyle(.green)
                        }
                        ForEach(report.skipped, id: \.self) { line in
                            Label(line, systemImage: "minus.circle")
                                .foregroundStyle(.secondary)
                        }
                        ForEach(report.errors, id: \.self) { line in
                            Label(line, systemImage: "xmark.circle.fill")
                                .foregroundStyle(.red)
                        }
                    }
                }
            }
            .formStyle(.grouped)

            Divider()
            HStack {
                Button("重新检测") { store.refreshInspection() }
                Spacer()
                Button("开始迁移并重新部署") { store.runMigration() }
                    .buttonStyle(.borderedProminent)
                    .disabled(!canRunMigration)
            }
            .padding(.horizontal, 18)
            .padding(.vertical, 12)
        }
    }

    private var canRunMigration: Bool {
        guard store.inspection.rimeDirExists else { return false }
        let wantDB = store.migrationOptions.copyUserDB && store.inspection.hasUserDB
        let wantHabits = store.migrationOptions.copyHabits && !store.inspection.habitFiles.isEmpty
        let wantModel = store.migrationOptions.linkModel && store.inspection.hasModel
        return wantDB || wantHabits || wantModel
    }

    private var userDBSubtitle: String {
        if !store.inspection.hasUserDB { return String(localized: "鼠须管目录中未找到用户词库") }
        return store.inspection.targetHasUserDB
            ? String(localized: "导入 \(store.inspection.userDBEntryCount) 个词库文件，导入前先备份现有词库")
            : String(localized: "导入 \(store.inspection.userDBEntryCount) 个词库文件")
    }

    private var habitsSubtitle: String {
        if store.inspection.habitFiles.isEmpty { return String(localized: "未找到个人习惯或自定义短语文件") }
        return String(localized: "可导入：\(store.inspection.habitFiles.joined(separator: "、"))")
    }

    private var modelSubtitle: String {
        if !store.inspection.hasModel { return String(localized: "鼠须管目录中未找到模型文件") }
        return String(localized: "复制到 Suzu 目录，之后可以卸载鼠须管")
    }
}
