import AppKit
import SwiftUI

// MARK: - AI 与排序参数

struct ParametersView: View {
    @ObservedObject var store: SettingsStore
    @State private var unlocked = false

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
                Button("保存") { store.save() }
                    .keyboardShortcut(.defaultAction)
                    .buttonStyle(.borderedProminent)
                    .disabled(!store.isDirty)
            }
            .settingsColumn()
            .padding(.vertical, 12)
        }
    }

    /// 解锁前的警告。SwiftUI 的 alert 正文不能分段设样式，这里用 NSAlert，把后果标成红色粗体。
    private func confirmUnlock() {
        let alert = NSAlert()
        alert.alertStyle = .critical
        alert.messageText = String(localized: "确定要解锁排序参数吗？")
        let body = NSMutableAttributedString()
        let size = NSFont.smallSystemFontSize
        let plain: [NSAttributedString.Key: Any] = [.font: NSFont.systemFont(ofSize: size), .foregroundColor: NSColor.labelColor]
        let strong: [NSAttributedString.Key: Any] = [.font: NSFont.boldSystemFont(ofSize: size), .foregroundColor: NSColor.systemRed]
        for (text, attrs) in [(String(localized: "修改排序参数可能"), plain), (String(localized: "降低重排准确率"), strong),
                              (String(localized: "或"), plain), (String(localized: "导致部分功能不正常"), strong),
                              (String(localized: "。默认参数已针对当前模型优化，需要还原时可点按“恢复默认”。"), plain)] {
            body.append(NSAttributedString(string: text, attributes: attrs))
        }
        let label = NSTextField(wrappingLabelWithString: "")
        label.attributedStringValue = body
        label.preferredMaxLayoutWidth = 260
        label.frame.size = label.fittingSize
        alert.accessoryView = label
        let unlock = alert.addButton(withTitle: String(localized: "仍要解锁"))
        unlock.hasDestructiveAction = true
        alert.addButton(withTitle: String(localized: "取消")).keyEquivalent = "\u{1b}"
        let apply: (NSApplication.ModalResponse) -> Void = { response in
            guard response == .alertFirstButtonReturn else { return }
            withAnimation(.easeOut(duration: 0.2)) { unlocked = true }
        }
        if let window = NSApp.keyWindow { alert.beginSheetModal(for: window, completionHandler: apply) } else { apply(alert.runModal()) }
    }

    /// 灰色蒙版：参数默认锁定，解锁后才能调整。
    private var lockOverlay: some View {
        ZStack {
            SyzygyTheme.detailBase.opacity(0.76)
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
                    confirmUnlock()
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
            SettingsForm {
                if let errorText = store.errorText {
                    Section {
                        Text(errorText).foregroundStyle(.red)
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
    }
}

// MARK: - 输入功能（开关类设置，不加锁）

struct InputFeaturesView: View {
    @ObservedObject var store: SettingsStore

    var body: some View {
        SettingsForm {
            if let error = store.featureErrorText ?? store.errorText {
                Section { Text(error).foregroundStyle(.red) }
            }
            CandidateWindowSection(store: store)
            ForEach(store.safeGroupedFields.filter { $0.group != SettingField.toolsGroup }, id: \.group) { section in
                let pairs = section.items.filter(\.isFuzzyPair)
                Section(section.group) {
                    // 动态个人词汇的开关在“个人词汇系统”页
                    ForEach(section.items.filter { !$0.isFuzzyPair && $0.key != SettingField.phrasesKey && store.showsInMode($0) }) { field in
                        if field.key == SettingField.shuangpinKey {
                            ShuangpinRow(field: field, store: store)
                        } else {
                            FieldRowView(field: field, store: store)
                        }
                    }
                    if !pairs.isEmpty {
                        HStack(spacing: 24) {
                            ForEach(pairs) { field in
                                Toggle(field.label, isOn: Binding(
                                    get: { store.value(for: field).boolValue },
                                    set: { store.setBool(field, $0) }
                                ))
                                .toggleStyle(.checkbox)
                                .labeledContentStyle(.automatic)
                            }
                        }
                        .padding(.vertical, 2)
                    }
                }
            }
            EnglishPrefsSection(userDataDir: store.userDataDir)
        }
    }
}

/// 候选窗在这台 Mac 上显示多大、要不要跟着系统停下动画。都不属于外观，换主题时不变。拖动大小时正在用的输入法跟着变
private struct CandidateWindowSection: View {
    @ObservedObject var store: SettingsStore
    @State private var percent = 100.0
    @State private var followsSystem = false
    private var userDataDir: URL { store.userDataDir }

    var body: some View {
        let title = String(localized: "候选窗大小")
        let range = (MacInputPrefs.windowScaleRange.lowerBound * 100).rounded()...(MacInputPrefs.windowScaleRange.upperBound * 100).rounded()
        Section("候选窗") {
            VStack(alignment: .leading, spacing: 3) {
                LabeledContent(title) {
                    HStack(spacing: 8) {
                        Slider(value: Binding(get: { percent }, set: { set(($0 / 5).rounded() * 5) }), in: range)
                            .labelsHidden()
                            .frame(width: 180)
                            .accessibilityLabel(title)
                        NumericField(title: title, value: percent, range: range, step: 1, defaultValue: 100) { set($0) }
                        Text(verbatim: "%").foregroundStyle(.secondary)
                    }
                }
                Text("只调整这台 Mac 上的显示大小，对所有主题生效，不会改动主题。")
                    .font(.caption)
                    .foregroundStyle(.secondary)
                    .fixedSize(horizontal: false, vertical: true)
            }
            .padding(.vertical, 2)
            VStack(alignment: .leading, spacing: 3) {
                LabeledContent("根据系统状态减少动画") {
                    Toggle("根据系统状态减少动画", isOn: Binding(get: { followsSystem }, set: setFollowsSystem))
                        .labelsHidden()
                        .toggleStyle(.switch)
                        .controlSize(.mini)
                }
                Text("系统启用低电量模式或“减弱动态效果”时，候选框将停止播放动画。")
                    .font(.caption)
                    .foregroundStyle(.secondary)
                    .fixedSize(horizontal: false, vertical: true)
            }
            .padding(.vertical, 2)
        }
        .onAppear(perform: load)
        .onReceive(DistributedNotificationCenter.default().publisher(for: MacInputPrefs.changedNotification)) { _ in load() }
    }

    private func load() {
        percent = (MacInputPrefs.load(from: userDataDir).windowScale * 100).rounded()
        followsSystem = CalmMotion.followsSystem(in: userDataDir)
    }

    private func setFollowsSystem(_ on: Bool) {
        do { try CalmMotion.setFollowsSystem(on, in: userDataDir) } catch {
            store.notice(String(localized: "保存失败：\(error.localizedDescription)"), .error)
        }
        followsSystem = CalmMotion.followsSystem(in: userDataDir)
    }

    private func set(_ next: Double) {
        guard next != percent else { return }
        percent = next
        MacInputPrefs.update(in: userDataDir) { $0.windowScale = next / 100 }
    }
}

/// macOS 端英文状态辅助开关（均默认关闭）
private struct EnglishPrefsSection: View {
    let userDataDir: URL
    @State private var prefs = MacInputPrefs()

    var body: some View {
        Section("英文状态") {
            prefRow(
                title: "顶部英文光条",
                help: "停在英文模式时，在菜单栏底边显示一条紫色细线。",
                binding: Binding(
                    get: { prefs.englishTopGlow },
                    set: { on in prefs.englishTopGlow = on; MacInputPrefs.update(in: userDataDir) { $0.englishTopGlow = on } }
                )
            )
            prefRow(
                title: "切框英文提示",
                help: "切到其他输入框且仍停在英文模式时，在光标旁提示“英”。",
                binding: Binding(
                    get: { prefs.englishFocusHint },
                    set: { on in prefs.englishFocusHint = on; MacInputPrefs.update(in: userDataDir) { $0.englishFocusHint = on } }
                )
            )
            prefRow(
                title: "英文闲置自动切回中文",
                help: "英文模式下十分钟无按键活动，自动切回中文模式。",
                binding: Binding(
                    get: { prefs.englishIdleRevert },
                    set: { on in prefs.englishIdleRevert = on; MacInputPrefs.update(in: userDataDir) { $0.englishIdleRevert = on } }
                )
            )
        }
        .onAppear { prefs = MacInputPrefs.load(from: userDataDir) }
        .onReceive(DistributedNotificationCenter.default().publisher(for: MacInputPrefs.changedNotification)) { _ in
            prefs = MacInputPrefs.load(from: userDataDir)
        }
    }

    private func prefRow(title: String, help: String, binding: Binding<Bool>) -> some View {
        VStack(alignment: .leading, spacing: 3) {
            LabeledContent(title) {
                Toggle("", isOn: binding)
                    .labelsHidden()
                    .toggleStyle(.switch)
                    .controlSize(.mini)
            }
            Text(help)
                .font(.caption)
                .foregroundStyle(.secondary)
                .fixedSize(horizontal: false, vertical: true)
        }
        .padding(.vertical, 2)
    }
}

struct FieldRowView: View {
    let field: SettingField
    @ObservedObject var store: SettingsStore

    private var isUnavailable: Bool {
        field.key == MacInputFeatures.cursorSwapKey && !MacInputFeatures.cursorSwapAvailable
    }

    var body: some View {
        let help = isUnavailable ? String(localized: "此功能在Mac端目前存在性能问题，暂时禁用") : currentHelp
        VStack(alignment: .leading, spacing: 3) {
            LabeledContent(field.label) {
                controlView
            }
            if !help.isEmpty {
                Text(help)
                    .font(.caption)
                    .foregroundStyle(.secondary)
                    .fixedSize(horizontal: false, vertical: true)
            }
        }
        .padding(.vertical, 2)
    }

    /// 下拉框按当前选项显示说明，其他字段用字段说明
    private var currentHelp: String {
        field.type == .choice ? store.optionHelp(field) : field.helpText
    }

    @ViewBuilder
    private var controlView: some View {
        switch field.type {
        case .bool:
            // 不可用或依赖不满足（置灰）时显示为关；保存的值不动，条件满足后恢复原状态
            let off = isUnavailable || store.isGated(field)
            Toggle("", isOn: Binding(
                get: { !off && store.value(for: field).boolValue },
                set: { if !off { store.setBool(field, $0) } }
            ))
            .labelsHidden()
            .toggleStyle(.switch)
            .controlSize(.mini)
            .disabled(off)

        case .int:
            NumberControl(field: field, store: store, range: (field.min ?? 0)...(field.max ?? 100),
                          step: max(1, (field.step ?? 1).rounded()))

        case .float:
            NumberControl(field: field, store: store, range: (field.min ?? 0)...(field.max ?? 10),
                          step: field.step ?? 0.1)

        case .key:
            EmptyView()

        case .choice:
            let options = field.options ?? []
            Picker(field.label, selection: Binding(
                get: { store.optionIndex(field) },
                set: { store.setOption(field, $0) }
            )) {
                ForEach(options.indices, id: \.self) { i in
                    Text(options[i]).tag(i)
                }
            }
            .labelsHidden()
            .pickerStyle(.menu)
            .buttonStyle(.borderless)
            .fixedSize()
        }
    }
}

/// 数值设置项：可直接编辑的输入框（确认或失去焦点时提交）加上下箭头，整数与小数共用
private struct NumberControl: View {
    let field: SettingField
    @ObservedObject var store: SettingsStore
    let range: ClosedRange<Double>
    let step: Double

    var body: some View {
        let cur = store.value(for: field).doubleValue
        HStack(spacing: 6) {
            NumericField(title: field.label, value: cur, range: range, step: step,
                         defaultValue: field.defaultValue.doubleValue) {
                store.setNumber(field, $0)
            }
            Stepper(field.label, value: Binding(
                get: { cur },
                set: { store.setNumber(field, snap($0)) }
            ), in: range, step: step)
            .labelsHidden()
        }
    }

    /// 按步长取整，避免 0.1 累加出 0.30000000000000004
    private func snap(_ v: Double) -> Double {
        guard step > 0 else { return v }
        let n = ((v - range.lowerBound) / step).rounded()
        return min(max(range.lowerBound + n * step, range.lowerBound), range.upperBound)
    }
}
