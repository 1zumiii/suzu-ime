import AppKit
import SwiftUI

// MARK: - 从鼠须管迁移（放在“同步与迁移”页的同步内容下面）

struct MigrationSections: View {
    @ObservedObject var store: SettingsStore
    @State private var expanded = false

    var body: some View {
        Section {
            DisclosureGroup(isExpanded: $expanded) {
                VStack(alignment: .leading, spacing: 0) {
                    Divider().padding(.top, 8)
                    if !store.inspection.rimeDirExists {
                        HStack {
                            Text("未检测到 ~/Library/Rime 目录")
                                .foregroundStyle(.secondary)
                            Spacer()
                            Button("重新检测") { store.refreshInspection() }
                        }
                        .padding(.vertical, 10)
                    } else {
                        Toggle(isOn: $store.migrationOptions.copyUserDB) {
                            VStack(alignment: .leading, spacing: 2) {
                                Text("用户词频")
                                Text(userDBSubtitle)
                                    .font(.caption)
                                    .foregroundStyle(.secondary)
                            }
                        }
                        .disabled(!store.inspection.hasUserDB)
                        .padding(.vertical, 10)

                        Divider()
                        Toggle(isOn: $store.migrationOptions.copyHabits) {
                            VStack(alignment: .leading, spacing: 2) {
                                Text("个人习惯与自定义短语")
                                Text(habitsSubtitle)
                                    .font(.caption)
                                    .foregroundStyle(.secondary)
                            }
                        }
                        .disabled(store.inspection.habitFiles.isEmpty)
                        .padding(.vertical, 10)

                        Divider()
                        Toggle(isOn: $store.migrationOptions.linkModel) {
                            VStack(alignment: .leading, spacing: 2) {
                                Text("AI 模型和语法模型")
                                Text(modelSubtitle)
                                    .font(.caption)
                                    .foregroundStyle(.secondary)
                            }
                        }
                        .disabled(!store.inspection.hasModel)
                        .padding(.vertical, 10)

                        Divider()
                        HStack {
                            Button("重新检测") { store.refreshInspection() }
                            Spacer()
                            Button("开始迁移并重新部署") { store.runMigration() }
                                .buttonStyle(.borderedProminent)
                                .disabled(!canRunMigration)
                        }
                        .padding(.top, 12)
                        .padding(.bottom, 4)
                    }
                }
            } label: {
                HStack {
                    Text("从鼠须管迁移")
                    Spacer()
                }
                .contentShape(Rectangle())
                .onTapGesture {
                    withAnimation(.easeInOut(duration: 0.18)) {
                        expanded.toggle()
                    }
                }
            }
        } header: {
            Text("数据迁移")
        } footer: {
            if expanded && store.inspection.rimeDirExists {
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
