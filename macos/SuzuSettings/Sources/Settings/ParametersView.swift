import AppKit
import SwiftUI

// MARK: - AI 与排序参数

struct ParametersView: View {
    @ObservedObject var store: SettingsStore
    @State private var unlocked = false
    @State private var showsWarning = false

    var body: some View {
        VStack(spacing: 0) {
            parameterForm
                .disabled(!unlocked)
                .overlay {
                    if !unlocked { lockOverlay.transition(.opacity) }
                }

            Divider()
            HStack {
                Button("恢复默认") { store.resetToDefaults() }
                Button("打开数据目录") { NSWorkspace.shared.open(store.userDataDir) }
                Spacer()
                if unlocked {
                    Button {
                        withAnimation(.easeOut(duration: 0.15)) { unlocked = false }
                    } label: {
                        Label("锁定", systemImage: "lock")
                    }
                }
                Button("保存并重新部署") { store.saveAndDeploy() }
                    .keyboardShortcut(.defaultAction)
                    .buttonStyle(.borderedProminent)
                    .disabled(!store.isDirty)
            }
            .padding(.horizontal, 18)
            .padding(.vertical, 12)
        }
        .alert("自行调试此设置可能会降低重排的准确率", isPresented: $showsWarning) {
            Button("取消", role: .cancel) {}
            Button("确定") {
                withAnimation(.easeOut(duration: 0.2)) { unlocked = true }
            }
        } message: {
            Text("默认值已按当前模型调好。改坏了可以点按“恢复默认”。")
        }
    }

    /// 灰色蒙版：参数默认锁定，解锁后才能调整。
    private var lockOverlay: some View {
        ZStack {
            Color(nsColor: .windowBackgroundColor).opacity(0.72)
            VStack(spacing: 12) {
                Image(systemName: "lock.fill")
                    .font(.system(size: 28, weight: .medium))
                    .foregroundStyle(.secondary)
                    .accessibilityHidden(true)
                Text("排序参数已锁定")
                    .font(.title3.weight(.semibold))
                Text("默认值已按当前模型调好，一般不需要修改。")
                    .foregroundStyle(.secondary)
                Button {
                    showsWarning = true
                } label: {
                    Label("解锁", systemImage: "lock.open")
                        .padding(.horizontal, 8)
                }
                .buttonStyle(.borderedProminent)
                .controlSize(.large)
                .padding(.top, 4)
            }
            .padding(28)
        }
        .contentShape(Rectangle())
    }

    private var parameterForm: some View {
            Form {
                if let errorText = store.errorText {
                    Section {
                        Text(errorText).foregroundStyle(.red)
                    }
                } else if let statusText = store.statusText {
                    Section {
                        Text(statusText).foregroundStyle(.green)
                    }
                }

                ForEach(store.groupedFields, id: \.group) { section in
                    Section(section.group) {
                        ForEach(section.items) { field in
                            FieldRowView(field: field, store: store)
                        }
                    }
                }
            }
            .formStyle(.grouped)
    }
}

// MARK: - 输入功能（开关类设置，不加锁）

struct InputFeaturesView: View {
    @ObservedObject var store: SettingsStore

    var body: some View {
        VStack(spacing: 0) {
            Form {
                if let errorText = store.errorText {
                    Section { Text(errorText).foregroundStyle(.red) }
                } else if let statusText = store.statusText {
                    Section { Text(statusText).foregroundStyle(.green) }
                }
                ForEach(store.safeGroupedFields, id: \.group) { section in
                    Section(section.group) {
                        ForEach(section.items) { field in
                            FieldRowView(field: field, store: store)
                        }
                    }
                }
            }
            .formStyle(.grouped)

            Divider()
            HStack {
                Spacer()
                Button("保存并重新部署") { store.saveAndDeploy() }
                    .keyboardShortcut(.defaultAction)
                    .buttonStyle(.borderedProminent)
                    .disabled(!store.isDirty)
            }
            .padding(.horizontal, 18)
            .padding(.vertical, 12)
        }
    }
}

struct FieldRowView: View {
    let field: SettingField
    @ObservedObject var store: SettingsStore

    var body: some View {
        VStack(alignment: .leading, spacing: 3) {
            LabeledContent(field.label) {
                controlView
            }
            if !field.help.isEmpty {
                Text(field.help)
                    .font(.caption)
                    .foregroundStyle(.secondary)
                    .fixedSize(horizontal: false, vertical: true)
            }
        }
        .padding(.vertical, 2)
    }

    @ViewBuilder
    private var controlView: some View {
        switch field.type {
        case .bool:
            Toggle("", isOn: Binding(
                get: { store.value(for: field).boolValue },
                set: { store.setBool(field, $0) }
            ))
            .labelsHidden()
            .toggleStyle(.switch)

        case .int:
            let lo = Int(field.min ?? 0)
            let hi = Int(field.max ?? 100)
            let step = max(1, Int(field.step ?? 1))
            let cur = Int(store.value(for: field).doubleValue.rounded())
            HStack(spacing: 6) {
                NumericField(title: field.label, value: Double(cur), range: Double(lo)...Double(hi),
                             step: Double(step), defaultValue: field.defaultValue.doubleValue) {
                    store.setNumber(field, $0)
                }
                Stepper(field.label, value: Binding(
                    get: { cur },
                    set: { store.setNumber(field, Double($0)) }
                ), in: lo...hi, step: step)
                .labelsHidden()
            }

        case .float:
            let lo = field.min ?? 0
            let hi = field.max ?? 10
            let step = field.step ?? 0.1
            let cur = store.value(for: field).doubleValue
            HStack(spacing: 8) {
                Slider(value: Binding(
                    get: { cur },
                    set: { store.setNumber(field, $0) }
                ), in: lo...hi, step: step)
                .frame(width: 140)
                .accessibilityLabel(field.label)
                NumericField(title: field.label, value: cur, range: lo...hi, step: step,
                             defaultValue: field.defaultValue.doubleValue) {
                    store.setNumber(field, $0)
                }
            }
        }
    }

}
