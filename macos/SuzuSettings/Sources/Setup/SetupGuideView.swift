import AppKit
import Carbon
import SwiftUI

/// 输入法进程定时写入的辅助功能授权状态（见 SuzuInput 的 AccessibilityStatusReporter）。
/// nil 表示还没有记录，通常是 Suzu 输入法这次开机后还没被用过。
enum AccessibilityStatus {
    static func read(userDataDir: URL) -> Bool? {
        let url = userDataDir.appendingPathComponent("suzu_ax_status.txt")
        guard let text = try? String(contentsOf: url, encoding: .utf8) else { return nil }
        switch text.trimmingCharacters(in: .whitespacesAndNewlines) {
        case "1": return true
        case "0": return false
        default: return nil
        }
    }

    /// 让正在运行的输入法进程向系统申请权限，系统会按输入法当前的签名登记条目并弹出提示。
    /// 输入法没在运行时返回 false，此时只能打开系统设置。
    @discardableResult
    static func request(inputBundleID: String) -> Bool {
        guard !NSRunningApplication.runningApplications(withBundleIdentifier: inputBundleID).isEmpty else {
            return false
        }
        DistributedNotificationCenter.default().postNotificationName(
            Notification.Name("izumiii.suzu.inputmethod.Suzu.requestAccessibility"),
            object: nil, userInfo: nil, deliverImmediately: true
        )
        return true
    }

    static func openSettings() {
        if let url = URL(string: "x-apple.systempreferences:com.apple.preference.security?Privacy_Accessibility") {
            NSWorkspace.shared.open(url)
        }
    }
}

private enum SetupStep: Int, CaseIterable, Identifiable {
    case enable, pinyin, permissions, model

    var id: Int { rawValue }

    var label: String {
        switch self {
        case .enable: return String(localized: "添加输入法")
        case .pinyin: return String(localized: "输入方案")
        case .permissions: return String(localized: "辅助功能")
        case .model: return String(localized: "推理模式")
        }
    }

    var title: String {
        switch self {
        case .enable: return String(localized: "把 Suzu 添加到输入法")
        case .pinyin: return String(localized: "选择输入方案")
        case .permissions: return String(localized: "允许读取输入上下文")
        case .model: return String(localized: "选择推理模式")
        }
    }

    var summary: String {
        switch self {
        case .enable: return String(localized: "添加后，就可以在菜单栏或用 Control-空格键切换到 Suzu。")
        case .pinyin: return String(localized: "之后也可以在设置的“输入功能”页更改。")
        case .permissions: return String(localized: "参考光标前的文字给候选排序。可以跳过，不影响输入。")
        case .model: return String(localized: "模型都在本机运行，不下载也能输入。")
        }
    }
}

/// 联合推理介绍的标记：用户目录里的空文件。安装包升级时据此决定要不要打开设置（见 suzu-input-source finish）
enum InferenceIntro {
    static let marker = ".intro-inference-seen"

    static func seen(userDataDir: URL) -> Bool {
        FileManager.default.fileExists(atPath: userDataDir.appendingPathComponent(marker).path)
    }

    static func markSeen(userDataDir: URL) {
        let url = userDataDir.appendingPathComponent(marker)
        guard !FileManager.default.fileExists(atPath: url.path) else { return }
        try? FileManager.default.createDirectory(at: userDataDir, withIntermediateDirectories: true)
        FileManager.default.createFile(atPath: url.path, contents: nil)
    }
}

struct SetupGuideView: View {
    @ObservedObject var store: SettingsStore
    @ObservedObject var models: ModelStore
    @ObservedObject var pleroma: PleromaStore
    let finish: () -> Void
    let showModels: () -> Void

    @State private var step: SetupStep

    init(store: SettingsStore, models: ModelStore, pleroma: PleromaStore, startAtInference: Bool = false,
         finish: @escaping () -> Void, showModels: @escaping () -> Void) {
        self.store = store
        self.models = models
        self.pleroma = pleroma
        self.finish = finish
        self.showModels = showModels
        _step = State(initialValue: startAtInference ? .model : .enable)
    }
    @State private var inputEnabled = false
    @State private var axTrusted: Bool?
    @State private var inferenceMode: InferenceMode = .henosis
    @State private var presetID: String?

    var body: some View {
        HStack(spacing: 0) {
            sidebar
                .frame(width: 228)
                .background(Color.primary.opacity(0.035))
            Divider()
            VStack(spacing: 0) {
                ScrollView {
                    VStack(alignment: .leading, spacing: 0) {
                        header
                        stepContent.padding(.top, 24)
                    }
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .padding(.horizontal, 36)
                    .padding(.top, 36)
                    .padding(.bottom, 24)
                }
                Divider()
                footer
                    .padding(.horizontal, 24)
                    .padding(.vertical, 14)
            }
        }
        .frame(width: 760, height: 520)
        .tint(SyzygyTheme.accent)
        .onAppear {
            refreshInputSource()
            refreshAccessibility()
            models.refresh()
            pleroma.refresh()
        }
        .task {
            // 授权在系统设置里完成，这里定时刷新，切回来时状态已是最新。
            while !Task.isCancelled {
                try? await Task.sleep(nanoseconds: 1_500_000_000)
                refreshAccessibility()
                // 系统设置常常开在旁边，不会触发本窗口的激活通知，添加前一直定时回读。
                if !inputEnabled { refreshInputSource() }
            }
        }
        .onReceive(NotificationCenter.default.publisher(for: NSApplication.didBecomeActiveNotification)) { _ in
            refreshInputSource()
            refreshAccessibility()
        }
        .onReceive(DistributedNotificationCenter.default().publisher(
            for: .init(kTISNotifyEnabledKeyboardInputSourcesChanged as String))) { _ in
            refreshInputSource()
        }
    }

    // MARK: 左侧步骤栏

    private var sidebar: some View {
        VStack(alignment: .leading, spacing: 0) {
            Image(nsImage: NSApp.applicationIconImage)
                .resizable()
                .frame(width: 52, height: 52)
                .accessibilityHidden(true)
            Text("欢迎使用 Suzu")
                .font(.title3.weight(.semibold))
                .padding(.top, 12)

            VStack(alignment: .leading, spacing: 4) {
                ForEach(SetupStep.allCases) { item in
                    stepRow(item)
                }
            }
            .padding(.top, 28)

            Spacer(minLength: 16)
            Button("稍后设置", action: finish)
                .buttonStyle(.link)
                .keyboardShortcut(.cancelAction)
        }
        .padding(24)
    }

    private func stepRow(_ item: SetupStep) -> some View {
        let current = item == step
        let done = isDone(item)
        return Button {
            step = item
        } label: {
            HStack(spacing: 12) {
                ZStack {
                    Circle()
                        .fill(done || current ? SyzygyTheme.accent : Color.clear)
                    Circle()
                        .strokeBorder(done || current ? Color.clear : Color.secondary.opacity(0.6), lineWidth: 1.5)
                    if done {
                        Image(systemName: "checkmark")
                            .font(.system(size: 11, weight: .bold))
                            .foregroundStyle(.white)
                    } else {
                        Text("\(item.rawValue + 1)")
                            .font(.caption.weight(.semibold))
                            .foregroundStyle(current ? Color.white : Color.secondary)
                    }
                }
                .frame(width: 24, height: 24)
                VStack(alignment: .leading, spacing: 1) {
                    Text(item.label)
                        .fontWeight(current ? .semibold : .regular)
                        .foregroundStyle(.primary)
                    Text(stepStatus(item))
                        .font(.caption)
                        .foregroundStyle(.secondary)
                }
                Spacer(minLength: 0)
            }
            .padding(.horizontal, 10)
            .padding(.vertical, 8)
            .background(current ? SyzygyTheme.accent.opacity(0.12) : Color.clear,
                        in: RoundedRectangle(cornerRadius: 8))
            .contentShape(RoundedRectangle(cornerRadius: 8))
        }
        .buttonStyle(.plain)
        .accessibilityLabel("第 \(item.rawValue + 1) 步，\(item.label)，\(stepStatus(item))")
        .accessibilityAddTraits(current ? .isSelected : [])
    }

    private func isDone(_ item: SetupStep) -> Bool {
        switch item {
        case .enable: return inputEnabled
        case .pinyin: return inputEnabled && store.shuangpinField != nil   // 默认全拼，添加后就能用
        case .permissions: return axTrusted == true
        case .model:
            if pleroma.isSyzygy, let combination = pleroma.combination {
                return pleroma.missingModels(for: combination).isEmpty
            }
            return pleroma.isLibrarySingle || (!pleroma.enabled && models.activeTitle != nil && models.hasCurrentFiles)
        }
    }

    private func stepStatus(_ item: SetupStep) -> String {
        switch item {
        case .enable: return inputEnabled ? String(localized: "已添加") : String(localized: "必需")
        case .pinyin: return schemeName
        case .permissions: return axTrusted == true ? String(localized: "已允许") : String(localized: "可选")
        case .model: return isDone(.model) ? String(localized: "已就绪") : String(localized: "可选")
        }
    }

    // MARK: 右侧内容

    private var header: some View {
        VStack(alignment: .leading, spacing: 8) {
            Text("第 \(step.rawValue + 1) 步，共 \(SetupStep.allCases.count) 步")
                .font(.callout.weight(.medium))
                .foregroundStyle(SyzygyTheme.accent)
            Text(step.title)
                .font(.largeTitle.weight(.semibold))
                .accessibilityAddTraits(.isHeader)
            Text(step.summary)
                .font(.title3)
                .foregroundStyle(.secondary)
                .fixedSize(horizontal: false, vertical: true)
        }
    }

    @ViewBuilder
    private var stepContent: some View {
        switch step {
        case .enable: enableContent
        case .pinyin: pinyinContent
        case .permissions: permissionsContent
        case .model: modelContent
        }
    }

    private var enableContent: some View {
        VStack(alignment: .leading, spacing: 20) {
            SetupCard {
                StatusLine(symbol: "keyboard", title: String(localized: "Suzu 输入法"),
                           state: inputEnabled ? .done(String(localized: "已添加")) : .waiting(String(localized: "尚未添加"))) {
                    if !inputEnabled {
                        Button("打开键盘设置") {
                            if let url = URL(string: "x-apple.systempreferences:com.apple.Keyboard-Settings.extension") {
                                NSWorkspace.shared.open(url)
                            }
                        }
                        .buttonStyle(.borderedProminent)
                    }
                }
            }
            if !inputEnabled {
                NumberedSteps(items: [
                    String(localized: "点按“打开键盘设置”。"),
                    String(localized: "在“文本输入”的“输入法”旁点按“编辑…”，再点按左下角的“+”。"),
                    String(localized: "在“简体中文”里选择 Suzu，点按“添加”。添加后这里会自动更新。"),
                ])
            }
        }
    }

    private var schemeName: String {
        guard let field = store.shuangpinField, let options = field.options else { return String(localized: "可选") }
        let current = store.shuangpinScheme(field)
        return options.indices.contains(current) ? options[current] : String(localized: "全拼")
    }

    @ViewBuilder
    private var pinyinContent: some View {
        if let field = store.shuangpinField {
            SetupPinyinCard(field: field, store: store)
        }
        if let error = store.featureErrorText {
            Label(error, systemImage: "exclamationmark.triangle")
                .foregroundStyle(Color(nsColor: .systemRed))
                .padding(.top, 12)
        }
    }

    private var permissionsContent: some View {
        VStack(alignment: .leading, spacing: 20) {
            SetupCard {
                StatusLine(symbol: "accessibility", title: String(localized: "辅助功能权限"), state: axState) {
                    if axTrusted != true {
                        Button("请求授权") {
                            if !AccessibilityStatus.request(inputBundleID: inputBundleID) {
                                AccessibilityStatus.openSettings()
                            }
                        }
                        .buttonStyle(.borderedProminent)
                    }
                }
            }
            VStack(alignment: .leading, spacing: 12) {
                FactLine(symbol: "text.cursor", text: String(localized: "只读取光标前的少量文字。"))
                FactLine(symbol: "lock", text: String(localized: "文字只在本机处理，不会上传。"))
            }
            if axTrusted == false {
                VStack(alignment: .leading, spacing: 6) {
                    Text("点按“请求授权”后，在系统弹出的提示里打开系统设置，再打开 Suzu 的开关。列表里已有 Suzu 但这里仍显示未允许时，先选中它点按“−”删除，再请求一次。")
                        .fixedSize(horizontal: false, vertical: true)
                    Button("打开辅助功能设置") { AccessibilityStatus.openSettings() }
                        .buttonStyle(.link)
                }
                .font(.callout)
                .foregroundStyle(.secondary)
            }
        }
    }

    private var axState: SetupStatus {
        switch axTrusted {
        case true?: return .done(String(localized: "已允许"))
        case false?: return .waiting(String(localized: "未允许"))
        case nil: return .waiting(String(localized: "切换到 Suzu 打几个字后显示状态"))
        }
    }

    private var modelContent: some View {
        VStack(alignment: .leading, spacing: 16) {
            SetupCard(padding: 0) {
                VStack(spacing: 0) {
                    HStack(spacing: 12) {
                        VStack(alignment: .leading, spacing: 3) {
                            Text("推理模式").font(.body.weight(.medium))
                            Text(modeHint)
                                .font(.callout)
                                .foregroundStyle(.secondary)
                        }
                        Spacer(minLength: 12)
                        InferenceModeSwitch(mode: $inferenceMode, disabled: models.isBusy)
                    }
                    .padding(.horizontal, 16)
                    .padding(.vertical, 14)
                    Divider().padding(.leading, 16)
                    Group {
                        if inferenceMode != .single {
                            SetupPresetRow(models: models, pleroma: pleroma, henosis: inferenceMode == .henosis, presetID: $presetID)
                        } else if let model = featuredModel {
                            SingleCatalogRow(store: models, pleroma: pleroma, model: model,
                                             shared: pleroma.models.first { $0.matches(model) && $0.available })
                        }
                    }
                    .padding(.horizontal, 16)
                    .padding(.vertical, 10)
                    if models.grammarInstalled {
                        Divider().padding(.leading, 16)
                        GrammarModelRow(store: models, inForm: false)
                    }
                }
            }
            ModelStatusMessage(store: models)
            if let error = pleroma.error {
                Label(error, systemImage: "exclamationmark.triangle")
                    .foregroundStyle(Color(nsColor: .systemRed))
            }
            HStack(spacing: 4) {
                Text("其他模型和开关在设置的“模型与推理”页。")
                    .foregroundStyle(.secondary)
                Button("前往“模型与推理”页", action: showModels)
                    .buttonStyle(.link)
            }
            .font(.callout)
        }
    }

    private var modeHint: String {
        switch inferenceMode {
        case .single: return String(localized: "适合轻量使用")
        case .syzygy: return String(localized: "适合日常输入")
        case .henosis: return String(localized: "适合连续输入")
        }
    }

    /// 已在使用的模型优先，否则展示推荐模型。
    private var featuredModel: CatalogModel? {
        models.models.first(where: { models.isSelected($0) }) ?? models.recommendedModel
    }

    private var footer: some View {
        HStack(spacing: 10) {
            if let previous = SetupStep(rawValue: step.rawValue - 1) {
                Button("上一步") { step = previous }
            }
            Spacer()
            if let next = SetupStep(rawValue: step.rawValue + 1) {
                Button("继续") { step = next }
                    .buttonStyle(.borderedProminent)
                    .keyboardShortcut(.defaultAction)
            } else {
                Button("完成", action: finish)
                    .buttonStyle(.borderedProminent)
                    .keyboardShortcut(.defaultAction)
            }
        }
        .controlSize(.large)
    }

    // MARK: 状态

    private var inputBundleID: String { String(sourceID.dropLast(".Hans".count)) }

    private var sourceID: String {
        Bundle.main.object(forInfoDictionaryKey: "SuzuInputSourceID") as? String ?? "izumiii.suzu.inputmethod.Suzu.Hans"
    }

    private func refreshInputSource() {
        let enabled = Self.inputSourceTool("enabled") == 0
        guard enabled != inputEnabled else { return }
        inputEnabled = enabled
        guard enabled else { return }
        // 用户刚添加好就进入下一步。首次安装时安装包留了标记，同时切到 Suzu。
        Self.inputSourceTool("select-if-requested")
        if step == .enable { step = .pinyin }
    }

    /// 调用 Suzu.app/Contents/Helpers/suzu-input-source。它在新进程里读系统的启用列表，
    /// 不会被本进程的缓存骗，也不会在 Dock 里出现图标。
    @discardableResult
    private static func inputSourceTool(_ command: String) -> Int32 {
        let tool = Bundle.main.bundleURL.deletingLastPathComponent().appendingPathComponent("suzu-input-source")
        let process = Process()
        process.executableURL = tool
        process.arguments = [command]
        process.standardOutput = FileHandle.nullDevice
        guard (try? process.run()) != nil else { return -1 }
        process.waitUntilExit()
        return process.terminationStatus
    }

    private func refreshAccessibility() {
        let value = AccessibilityStatus.read(userDataDir: models.userDataDir)
        if value != axTrusted { axTrusted = value }
    }
}

// MARK: - 引导页组件

private struct SetupCard<Content: View>: View {
    var padding: CGFloat = 16
    @ViewBuilder let content: () -> Content

    var body: some View {
        content()
            .padding(padding)
            .frame(maxWidth: .infinity, alignment: .leading)
            .background(Color(nsColor: .controlBackgroundColor), in: RoundedRectangle(cornerRadius: 12))
            .overlay(RoundedRectangle(cornerRadius: 12).strokeBorder(Color(nsColor: .separatorColor)))
    }
}

/// 卡片里的一行状态：图标、名称、当前状态（图标加文字），右侧放操作按钮。
private enum SetupStatus {
    case done(String), waiting(String)
}

private struct StatusLine<Action: View>: View {
    let symbol: String
    let title: String
    let state: SetupStatus
    @ViewBuilder let action: () -> Action

    var body: some View {
        HStack(spacing: 14) {
            Image(systemName: symbol)
                .font(.system(size: 18, weight: .medium))
                .foregroundStyle(SyzygyTheme.accent)
                .frame(width: 40, height: 40)
                .background(SyzygyTheme.accent.opacity(0.12), in: RoundedRectangle(cornerRadius: 10))
                .accessibilityHidden(true)
            VStack(alignment: .leading, spacing: 3) {
                Text(title).font(.headline)
                switch state {
                case .done(let text):
                    Label(text, systemImage: "checkmark.circle.fill")
                        .foregroundStyle(Color(nsColor: .systemGreen))
                case .waiting(let text):
                    Label(text, systemImage: "circle.dashed")
                        .foregroundStyle(.secondary)
                }
            }
            .font(.callout)
            Spacer(minLength: 12)
            action()
        }
        .accessibilityElement(children: .contain)
    }
}

private struct NumberedSteps: View {
    let items: [String]

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            ForEach(Array(items.enumerated()), id: \.offset) { index, text in
                HStack(alignment: .firstTextBaseline, spacing: 10) {
                    Text("\(index + 1)")
                        .font(.caption.weight(.semibold))
                        .monospacedDigit()
                        .foregroundStyle(.secondary)
                        .frame(width: 18, height: 18)
                        .background(Color.secondary.opacity(0.15), in: Circle())
                    Text(text)
                        .fixedSize(horizontal: false, vertical: true)
                }
            }
        }
    }
}

private struct FactLine: View {
    let symbol: String
    let text: String

    var body: some View {
        HStack(alignment: .firstTextBaseline, spacing: 10) {
            Image(systemName: symbol)
                .foregroundStyle(.secondary)
                .frame(width: 18)
                .accessibilityHidden(true)
            Text(text)
                .fixedSize(horizontal: false, vertical: true)
        }
    }
}

/// 引导页里的输入方案：全拼、双拼二选一，选了双拼再选具体方案。点选后立即写入
private struct SetupPinyinCard: View {
    let field: SettingField
    @ObservedObject var store: SettingsStore

    private var options: [String] { field.options ?? [] }
    private var current: Int { store.shuangpinScheme(field) }

    var body: some View {
        SetupCard(padding: 0) {
            VStack(spacing: 0) {
                row(String(localized: "全拼"), help(0), selected: current == 0) { store.useShuangpin(field, false) }
                Divider().padding(.leading, 46)
                HStack(spacing: 0) {
                    row(String(localized: "双拼"),
                        current > 0 ? help(current) : String(localized: "每个音节只按两个键，支持小鹤、自然码、微软等方案。"),
                        selected: current > 0) { store.useShuangpin(field, true) }
                    if current > 0 {
                        Picker(String(localized: "双拼方案"), selection: Binding(
                            get: { current },
                            set: { store.setShuangpinScheme(field, $0) }
                        )) {
                            ForEach(options.indices.dropFirst(), id: \.self) { i in
                                Text(options[i]).tag(i)
                            }
                        }
                        .labelsHidden()
                        .pickerStyle(.menu)
                        .fixedSize()
                        .padding(.trailing, 16)
                    }
                }
            }
        }
    }

    private func help(_ index: Int) -> String {
        guard let helps = field.optionHelp, helps.indices.contains(index) else { return "" }
        return helps[index]
    }

    private func row(_ title: String, _ detail: String, selected: Bool, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            HStack(spacing: 12) {
                Image(systemName: selected ? "largecircle.fill.circle" : "circle")
                    .font(.system(size: 16))
                    .foregroundStyle(selected ? SyzygyTheme.accent : Color.secondary)
                    .frame(width: 18)
                    .accessibilityHidden(true)
                VStack(alignment: .leading, spacing: 3) {
                    Text(title).font(.body.weight(.medium))
                    Text(detail)
                        .font(.callout)
                        .foregroundStyle(.secondary)
                        .fixedSize(horizontal: false, vertical: true)
                }
                Spacer(minLength: 12)
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 14)
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityAddTraits(selected ? .isSelected : [])
    }
}

/// 引导页里交织和汇流的组合：下拉选组合，右侧按本机情况下载或使用
private struct SetupPresetRow: View {
    @ObservedObject var models: ModelStore
    @ObservedObject var pleroma: PleromaStore
    /// 汇流：组合之外再加精排模型
    let henosis: Bool
    @Binding var presetID: String?

    /// 没选过时：正在用的组合，否则“综合增强”
    private var preset: PleromaPreset? {
        let presets = pleroma.presets
        if let presetID, let chosen = presets.first(where: { $0.id == presetID }) { return chosen }
        if pleroma.isSyzygy, let current = pleroma.currentPreset { return current }
        return presets.first { $0.id == "general" } ?? presets.first
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            HStack(spacing: 12) {
                VStack(alignment: .leading, spacing: 3) {
                    presetMenu
                    if let preset {
                        Text(detail(preset))
                            .font(.callout)
                            .foregroundStyle(.secondary)
                            .monospacedDigit()
                            .fixedSize(horizontal: false, vertical: true)
                    }
                }
                Spacer(minLength: 12)
                if models.progressTitle(for: ModelStore.combinationTarget) == nil, let preset {
                    action(preset)
                }
            }
            if let title = models.progressTitle(for: ModelStore.combinationTarget) {
                ModelProgressView(store: models, title: title, stopsDownload: true)
            }
        }
        .padding(.vertical, 4)
    }

    private var presetMenu: some View {
        Menu {
            ForEach(pleroma.presets, id: \.self) { p in
                let missing = pleroma.downloadList(for: p.combination, henosis: henosis)
                Button {
                    presetID = p.id
                } label: {
                    if p == preset {
                        Label(p.name, systemImage: "checkmark")
                    } else if !missing.isEmpty {
                        Label(p.name, systemImage: "arrow.down.circle")
                    } else {
                        Text(p.name)
                    }
                }
                .disabled(missing.contains { !$0.canDownload })
            }
        } label: {
            HStack(spacing: 5) {
                Text(preset?.name ?? String(localized: "组合"))
                    .font(.body.weight(.semibold))
                    .foregroundStyle(.primary)
                Image(systemName: "chevron.down")
                    .font(.system(size: 10, weight: .semibold))
                    .foregroundStyle(.secondary)
            }
            .contentShape(Rectangle())
        }
        .menuStyle(.button)
        .buttonStyle(.plain)
        .menuIndicator(.hidden)
        .fixedSize()
        .disabled(pleroma.presets.isEmpty || models.isBusy)
        .accessibilityLabel(Text("组合，\(preset?.name ?? "")"))
    }

    private func detail(_ preset: PleromaPreset) -> String {
        let c = preset.combination
        let pair = "\(pleroma.shortTitle(of: c.a)) \(PleromaCombination.percent(c.weightA))% + "
            + "\(pleroma.shortTitle(of: c.b)) \(PleromaCombination.percent(1 - c.weightA))%" + (henosis ? " + \(pleroma.refiner?.shortTitle ?? "Ennoia")" : "")
        let missing = pleroma.downloadList(for: c, henosis: henosis)
        guard !missing.isEmpty else { return "\(pair) · \(String(localized: "已下载"))" }
        let bytes = missing.reduce(0) { $0 + $1.size + $1.vocab_size }
        let size = ByteCountFormatter.string(fromByteCount: bytes, countStyle: .file)
        return "\(pair) · \(String(localized: "需下载 \(size)"))"
    }

    /// 启用规则与“模型”页共用 PleromaStore.plan/choose；下载结束后是否启用由 PleromaStore 决定
    @ViewBuilder
    private func action(_ preset: PleromaPreset) -> some View {
        let missing = pleroma.downloadList(for: preset.combination, henosis: henosis)
        if pleroma.isSyzygy && pleroma.currentPreset == preset && pleroma.refine == henosis {
            SelectedMark()
        } else if missing.isEmpty {
            Button("使用") {
                pleroma.wantsHenosis = henosis
                pleroma.choose(preset.combination)
            }
            .disabled(models.isBusy)
        } else {
            Button("下载并使用") {
                pleroma.wantsHenosis = henosis
                models.downloadForCombination(missing, in: pleroma, use: preset.combination)
            }
            .buttonStyle(.borderedProminent)
            .disabled(models.isBusy || !missing.allSatisfy(\.canDownload))
        }
    }
}
