import AppKit
import SwiftUI

private enum SettingsSection: String, CaseIterable, Identifiable {
    case appearance = "外观"
    case aiAndRanking = "AI 与排序"
    case models = "模型"
    case emojiMapping = "候选映射"
    case migration = "迁移"
    case status = "状态与诊断"

    var id: String { rawValue }

    var title: String {
        switch self {
        case .appearance: return String(localized: "外观")
        case .aiAndRanking: return String(localized: "AI 与排序")
        case .models: return String(localized: "模型")
        case .emojiMapping: return String(localized: "候选映射")
        case .migration: return String(localized: "迁移")
        case .status: return String(localized: "状态与诊断")
        }
    }

    var symbol: String {
        switch self {
        case .appearance: return "paintbrush"
        case .aiAndRanking: return "sparkles"
        case .models: return "cpu"
        case .emojiMapping: return "text.badge.plus"
        case .migration: return "arrow.right.doc.on.clipboard"
        case .status: return "stethoscope"
        }
    }

    var subtitle: String {
        switch self {
        case .appearance: return String(localized: "调整候选栏的字体、颜色和间距。改动即时生效。")
        case .aiAndRanking: return String(localized: "调整候选排序和生成参数。保存后重新部署。")
        case .models: return String(localized: "管理本地 AI 排序模型和 Rime 语法模型。")
        case .emojiMapping: return String(localized: "为常用拼音或词语添加自定义候选。")
        case .migration: return String(localized: "从鼠须管导入用户词库、个人习惯和模型。")
        case .status: return String(localized: "查看数据、部署和 AI 熔断状态。")
        }
    }
}

@MainActor
final class SettingsStore: ObservableObject {
    @Published var fields: [SettingField] = []
    @Published var values: [String: SettingValue] = [:]
    @Published var savedValues: [String: SettingValue] = [:]
    @Published var statusText: String?
    @Published var errorText: String?
    @Published var isDirty: Bool = false

    @Published var appearance: AppearanceSettings
    @Published var appearanceToast: String?

    @Published var emojiEntries: [SettingsBridge.EmojiEntry] = []
    @Published var emojiStatusText: String?
    @Published var emojiErrorText: String?
    @Published var emojiDirty: Bool = false

    @Published var statusInfo: SettingsBridge.StatusInfo
    @Published var statusActionNote: String?

    @Published var inspection: SquirrelInspection
    @Published var migrationOptions = SquirrelMigrationOptions()
    @Published var migrationReport: SquirrelMigrationReport?

    let userDataDir: URL
    let rimeDir: URL
    let availableFonts: [String]
    private var saveWorkItem: DispatchWorkItem?

    init(
        userDataDir: URL = SettingsBridge.defaultUserDataDir,
        rimeDir: URL = SquirrelMigrator.defaultRimeDir
    ) {
        self.userDataDir = userDataDir
        self.rimeDir = rimeDir
        self.appearance = AppearanceSettings.load(from: userDataDir)
        self.emojiEntries = SettingsBridge.loadEmojiEntries(userDataDir: userDataDir)
        self.statusInfo = SettingsBridge.inspectStatus(userDataDir: userDataDir)
        self.inspection = SquirrelMigrator.inspect(rimeDir: rimeDir, suzuDir: userDataDir)
        self.availableFonts = Self.detectCommonFonts()
        reload()
    }

    private static func detectCommonFonts() -> [String] {
        let installed = Set(NSFontManager.shared.availableFontFamilies)
        let preferred = [
            "PingFang SC",
            "Hiragino Sans GB",
            "STHeiti",
            "Heiti SC",
            "Songti SC",
            "Kaiti SC",
            "Yuanti SC",
            "LXGW WenKai",
            "LXGW WenKai Screen",
            "MiSans",
            "HarmonyOS Sans SC",
            "Noto Sans CJK SC",
            "SF Pro",
            "Helvetica Neue",
            "Open Sans",
        ]
        return preferred.filter { installed.contains($0) }
    }

    var groupedFields: [(group: String, items: [SettingField])] {
        var order: [String] = []
        var map: [String: [SettingField]] = [:]
        for f in fields {
            if map[f.group] == nil { order.append(f.group) }
            map[f.group, default: []].append(f)
        }
        return order.map { ($0, map[$0] ?? []) }
    }

    func reload() {
        errorText = nil
        do {
            let desc = try SettingsBridge.describeFields()
            let cur = try SettingsBridge.readValues(userDataDir: userDataDir)
            fields = desc
            values = cur
            savedValues = cur
            isDirty = false
        } catch {
            errorText = error.localizedDescription
        }
    }

    func updateAppearance(_ mutate: (inout AppearanceSettings) -> Void) {
        mutate(&appearance)
        scheduleAppearanceSave()
    }

    func applyPreset(_ preset: AppearanceSettings) {
        appearance = preset
        saveAppearanceImmediately()
    }

    func copyAppearanceJSON() {
        let pb = NSPasteboard.general
        pb.clearContents()
        pb.setString(appearance.prettyJSON(), forType: .string)
        appearanceToast = String(localized: "已复制当前外观参数 JSON")
    }

    private func scheduleAppearanceSave() {
        saveWorkItem?.cancel()
        let item = DispatchWorkItem { [weak self] in
            self?.saveAppearanceImmediately()
        }
        saveWorkItem = item
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.08, execute: item)
    }

    private func saveAppearanceImmediately() {
        saveWorkItem?.cancel()
        do {
            try appearance.save(to: userDataDir)
            AppearanceSettings.notifyChanged()
            appearanceToast = nil
        } catch {
            appearanceToast = String(localized: "保存外观失败：\(error.localizedDescription)")
        }
    }

    func value(for field: SettingField) -> SettingValue {
        values[field.key] ?? field.defaultValue
    }

    func setBool(_ field: SettingField, _ newValue: Bool) {
        values[field.key] = .bool(newValue)
        updateDirty()
    }

    func setNumber(_ field: SettingField, _ newValue: Double) {
        let clamped: Double
        if let lo = field.min, let hi = field.max {
            clamped = min(max(newValue, lo), hi)
        } else {
            clamped = newValue
        }
        let normalized = field.type == .int ? clamped.rounded() : (clamped * 1_000_000).rounded() / 1_000_000
        values[field.key] = .number(normalized)
        updateDirty()
    }

    func resetToDefaults() {
        for f in fields {
            values[f.key] = f.defaultValue
        }
        updateDirty()
    }

    func saveAndDeploy() {
        errorText = nil
        statusText = nil
        var changes: [String: SettingValue?] = [:]
        for f in fields {
            let cur = value(for: f)
            if cur == f.defaultValue {
                if savedValues[f.key] != cur {
                    changes[f.key] = nil
                }
            } else if savedValues[f.key] != cur {
                changes[f.key] = cur
            }
        }
        do {
            if !changes.isEmpty {
                try SettingsBridge.writeChanges(userDataDir: userDataDir, changes: changes)
            }
            savedValues = values
            isDirty = false
            SettingsBridge.notifyDeploy()
            statusText = String(localized: "已保存并通知输入法重新部署")
        } catch {
            errorText = error.localizedDescription
        }
    }

    func refreshInspection() {
        inspection = SquirrelMigrator.inspect(rimeDir: rimeDir, suzuDir: userDataDir)
        statusInfo = SettingsBridge.inspectStatus(userDataDir: userDataDir)
    }

    func reloadEmoji() {
        emojiEntries = SettingsBridge.loadEmojiEntries(userDataDir: userDataDir)
        emojiDirty = false
        emojiErrorText = nil
        emojiStatusText = nil
    }

    func addEmojiRow() {
        emojiEntries.append(SettingsBridge.EmojiEntry())
        emojiDirty = true
        emojiStatusText = nil
    }

    func removeEmojiRow(id: UUID) {
        emojiEntries.removeAll { $0.id == id }
        emojiDirty = true
        emojiStatusText = nil
    }

    func saveEmoji() {
        emojiErrorText = nil
        emojiStatusText = nil
        do {
            let count = try SettingsBridge.saveEmojiEntries(userDataDir: userDataDir, entries: emojiEntries)
            emojiEntries = SettingsBridge.loadEmojiEntries(userDataDir: userDataDir)
            emojiDirty = false
            emojiStatusText = String(localized: "已保存 \(count) 条映射，几秒内生效")
            refreshStatus()
        } catch {
            emojiErrorText = error.localizedDescription
        }
    }

    func refreshStatus() {
        statusInfo = SettingsBridge.inspectStatus(userDataDir: userDataDir)
    }

    func triggerDeployFromStatus() {
        SettingsBridge.notifyDeploy()
        statusActionNote = String(localized: "已通知输入法重新部署")
    }

    func triggerSyncFromStatus() {
        SettingsBridge.notifySync()
        statusActionNote = String(localized: "已通知输入法同步用户数据")
    }

    func runMigration() {
        let report = SquirrelMigrator.migrate(rimeDir: rimeDir, suzuDir: userDataDir, options: migrationOptions)
        migrationReport = report
        refreshInspection()
        if report.succeeded && !report.migrated.isEmpty {
            SettingsBridge.notifyDeploy()
        }
    }

    private func updateDirty() {
        isDirty = values != savedValues
        if isDirty { statusText = nil }
    }
}

struct SettingsRootView: View {
    @ObservedObject var store: SettingsStore
    @StateObject private var models: ModelStore
    @AppStorage("didDismissSetupGuide") private var didDismissSetupGuide = false
    @State private var selection: SettingsSection? = .appearance
    @State private var showGuide = false
    @State private var didCheckGuide = false

    init(store: SettingsStore) {
        self.store = store
        _models = StateObject(wrappedValue: ModelStore(userDataDir: store.userDataDir, rimeDir: store.rimeDir))
    }

    var body: some View {
        NavigationSplitView {
            List(selection: $selection) {
                Section("输入体验") {
                    sidebarRow(.appearance)
                    sidebarRow(.emojiMapping)
                }
                Section("本地 AI") {
                    sidebarRow(.aiAndRanking)
                    sidebarRow(.models)
                }
                Section("维护") {
                    sidebarRow(.migration)
                    sidebarRow(.status)
                }
            }
            .listStyle(.sidebar)
            .safeAreaInset(edge: .bottom, spacing: 0) {
                VStack(spacing: 0) {
                    Divider()
                    Button {
                        showGuide = true
                    } label: {
                        Label("使用引导", systemImage: "questionmark.circle")
                            .frame(maxWidth: .infinity, alignment: .leading)
                    }
                    .buttonStyle(.bordered)
                    .controlSize(.large)
                    .padding(12)
                }
            }
            .navigationSplitViewColumnWidth(min: 165, ideal: 184, max: 224)
        } detail: {
            let section = selection ?? .appearance
            VStack(spacing: 0) {
                pageHeader(section)
                Divider()
                Group {
                    switch section {
                    case .appearance:
                        AppearanceView(store: store)
                    case .aiAndRanking:
                        ParametersView(store: store)
                    case .models:
                        ModelSettingsView(store: models)
                    case .emojiMapping:
                        EmojiMappingView(store: store)
                    case .migration:
                        MigrationView(store: store)
                    case .status:
                        StatusView(store: store, showGuide: { showGuide = true })
                    }
                }
                .frame(maxWidth: 840, maxHeight: .infinity)
            }
            .frame(maxWidth: .infinity, maxHeight: .infinity)
            .background(NoInitialFocus(trigger: section))
        }
        .frame(minWidth: 720, minHeight: 520)
        .onAppear {
            guard !didCheckGuide else { return }
            didCheckGuide = true
            showGuide = !didDismissSetupGuide
        }
        .sheet(isPresented: $showGuide, onDismiss: { didDismissSetupGuide = true }) {
            SetupGuideView(models: models, finish: { showGuide = false }) {
                selection = .models
                showGuide = false
            }
        }
    }

    private func sidebarRow(_ section: SettingsSection) -> some View {
        Label(section.title, systemImage: section.symbol)
            .padding(.vertical, 3)
            .tag(section)
    }

    private func pageHeader(_ section: SettingsSection) -> some View {
        HStack(spacing: 12) {
            SettingsSymbol(name: section.symbol)
            VStack(alignment: .leading, spacing: 4) {
                Text(section.title)
                    .font(.title2.weight(.semibold))
                    .accessibilityAddTraits(.isHeader)
                Text(section.subtitle)
                    .font(.subheadline)
                    .foregroundStyle(.secondary)
            }
            Spacer(minLength: 8)
            if section == .aiAndRanking {
                Button("管理模型") { selection = .models }
            } else if section == .appearance {
                Menu {
                    Button("复制外观参数 JSON") { store.copyAppearanceJSON() }
                } label: {
                    Label("外观操作", systemImage: "ellipsis.circle").labelStyle(.iconOnly)
                }
                .fixedSize()
                .help("外观操作")
            }
        }
        .frame(maxWidth: 840)
        .padding(.horizontal, 24)
        .padding(.vertical, 16)
    }
}

/// 窗口打开或切换页面时，AppKit 会把焦点放进第一个输入框。这里把焦点清掉，用户点了输入框才进入编辑。
private struct NoInitialFocus<Trigger: Equatable>: NSViewRepresentable {
    let trigger: Trigger

    func makeNSView(context: Context) -> NSView {
        let view = NSView()
        clear(from: view)
        return view
    }

    func updateNSView(_ view: NSView, context: Context) {
        guard context.coordinator.last != trigger else { return }
        context.coordinator.last = trigger
        clear(from: view)
    }

    func makeCoordinator() -> Coordinator { Coordinator() }

    final class Coordinator {
        var last: Trigger?
    }

    private func clear(from view: NSView) {
        // 等这一轮布局里 AppKit 选好初始焦点之后再清掉。
        DispatchQueue.main.async {
            guard let window = view.window, window.firstResponder is NSText || window.firstResponder is NSTextField
            else { return }
            window.makeFirstResponder(nil)
        }
    }
}

struct SettingsSymbol: View {
    let name: String

    var body: some View {
        Image(systemName: name)
            .font(.system(size: 18, weight: .medium))
            .foregroundStyle(Color.accentColor)
            .frame(width: 42, height: 42)
            .background(Color.accentColor.opacity(0.12), in: RoundedRectangle(cornerRadius: 10))
            .accessibilityHidden(true)
    }
}

// MARK: - 外观设置（实时热生效）

private enum PreviewBackdrop: String, CaseIterable, Identifiable {
    case system = "跟随系统"
    case light = "浅色"
    case dark = "深色"
    var id: String { rawValue }

    var title: String {
        switch self {
        case .system: return String(localized: "跟随系统")
        case .light: return String(localized: "浅色")
        case .dark: return String(localized: "深色")
        }
    }
}

private struct AppearanceView: View {
    @ObservedObject var store: SettingsStore
    @State private var backdrop: PreviewBackdrop = .system

    var body: some View {
        VStack(spacing: 0) {
            VStack(alignment: .leading, spacing: 10) {
                CandidatePreviewBar(appearance: store.appearance, backdrop: $backdrop)
                HStack(spacing: 8) {
                    Text("配色预设").foregroundStyle(.secondary)
                    Button("Suzu 默认") { store.applyPreset(.suzuDefault) }
                    Button("微信键盘") { store.applyPreset(.wechatDefault) }
                    Button("浅色极简") { store.applyPreset(.lightMinimal) }
                    Button("深色极简") { store.applyPreset(.darkMinimal) }
                    Spacer(minLength: 0)
                }
                if let toast = store.appearanceToast {
                    Text(toast).font(.caption).foregroundStyle(.secondary)
                }
            }
            .padding(.horizontal, 24)
            .padding(.vertical, 12)
            Divider()
            Form {
                Section("字体与字号") {
                    Picker("字体", selection: Binding(
                        get: { store.appearance.fontFamily },
                        set: { val in store.updateAppearance { $0.fontFamily = val } }
                    )) {
                        Text("系统默认").tag("")
                        ForEach(store.availableFonts, id: \.self) { fontName in
                            Text(fontName).tag(fontName)
                        }
                        if !store.appearance.fontFamily.isEmpty,
                           !store.availableFonts.contains(store.appearance.fontFamily) {
                            Text(store.appearance.fontFamily).tag(store.appearance.fontFamily)
                        }
                    }

                    sliderRow(
                        title: String(localized: "候选字号"),
                        value: Binding(
                            get: { store.appearance.fontSize },
                            set: { v in store.updateAppearance { $0.fontSize = v } }
                        ),
                        range: 12...24,
                        step: 0.5,
                        unit: "pt"
                    )

                    sliderRow(
                        title: String(localized: "序号与标志字号"),
                        value: Binding(
                            get: { store.appearance.labelFontSize },
                            set: { v in store.updateAppearance { $0.labelFontSize = v } }
                        ),
                        range: 9...18,
                        step: 0.5,
                        unit: "pt"
                    )

                    Toggle("加粗高亮候选词", isOn: Binding(
                        get: { store.appearance.boldHighlight },
                        set: { v in store.updateAppearance { $0.boldHighlight = v } }
                    ))
                }

                Section("颜色") {
                    colorRow(String(localized: "候选框背景"), hex: \.panelBackgroundHex)
                    colorRow(String(localized: "高亮背景"), hex: \.highlightBackgroundHex)
                    colorRow(String(localized: "候选文字"), hex: \.textColorHex)
                    colorRow(String(localized: "高亮文字"), hex: \.highlightTextColorHex)
                    colorRow(String(localized: "序号颜色"), hex: \.labelColorHex)
                    colorRow(String(localized: "注释与 ◇ 标志"), hex: \.commentColorHex)
                }

                Section("尺寸与间距") {
                    sliderRow(
                        title: String(localized: "圆角半径"),
                        value: Binding(
                            get: { store.appearance.cornerRadius },
                            set: { v in store.updateAppearance { $0.cornerRadius = v } }
                        ),
                        range: 0...14,
                        step: 1,
                        unit: "pt"
                    )
                    sliderRow(
                        title: String(localized: "候选行高"),
                        value: Binding(
                            get: { store.appearance.itemHeight },
                            set: { v in store.updateAppearance { $0.itemHeight = v } }
                        ),
                        range: 18...38,
                        step: 1,
                        unit: "pt"
                    )
                    sliderRow(
                        title: String(localized: "候选左右留白"),
                        value: Binding(
                            get: { store.appearance.itemPaddingX },
                            set: { v in store.updateAppearance { $0.itemPaddingX = v } }
                        ),
                        range: 4...24,
                        step: 1,
                        unit: "pt"
                    )
                    sliderRow(
                        title: String(localized: "候选间距"),
                        value: Binding(
                            get: { store.appearance.itemSpacing },
                            set: { v in store.updateAppearance { $0.itemSpacing = v } }
                        ),
                        range: 0...12,
                        step: 1,
                        unit: "pt"
                    )
                    sliderRow(
                        title: String(localized: "面板水平边距"),
                        value: Binding(
                            get: { store.appearance.panelPaddingX },
                            set: { v in store.updateAppearance { $0.panelPaddingX = v } }
                        ),
                        range: 0...14,
                        step: 1,
                        unit: "pt"
                    )
                    sliderRow(
                        title: String(localized: "面板垂直边距"),
                        value: Binding(
                            get: { store.appearance.panelPaddingY },
                            set: { v in store.updateAppearance { $0.panelPaddingY = v } }
                        ),
                        range: 0...10,
                        step: 1,
                        unit: "pt"
                    )
                    Toggle("显示右侧翻页箭头", isOn: Binding(
                        get: { store.appearance.showPagination },
                        set: { v in store.updateAppearance { $0.showPagination = v } }
                    ))
                }
            }
            .formStyle(.grouped)
        }
    }

    private func sliderRow(
        title: String,
        value: Binding<Double>,
        range: ClosedRange<Double>,
        step: Double,
        unit: String
    ) -> some View {
        LabeledContent(title) {
            HStack(spacing: 10) {
                Slider(value: value, in: range, step: step)
                    .frame(width: 160)
                    .accessibilityLabel(title)
                NumericField(title: title, value: value.wrappedValue, range: range, step: step) {
                    value.wrappedValue = $0
                }
                Text(unit)
                    .foregroundStyle(.secondary)
                    .frame(minWidth: 16, alignment: .leading)
            }
        }
    }

    private func colorRow(_ title: String, hex keyPath: WritableKeyPath<AppearanceSettings, String>) -> some View {
        let hex = store.appearance[keyPath: keyPath]
        return LabeledContent(title) {
            HStack(spacing: 8) {
                Text(hex.uppercased())
                    .font(.caption.monospaced())
                    .foregroundStyle(.secondary)
                ColorPicker(title, selection: Binding(
                    get: {
                        Color(nsColor: AppearanceSettings.nsColor(hex: hex, fallback: .white))
                    },
                    set: { newColor in
                        let newHex = AppearanceSettings.hexString(from: NSColor(newColor))
                        store.updateAppearance { $0[keyPath: keyPath] = newHex }
                    }
                ), supportsOpacity: false)
                .labelsHidden()
            }
        }
    }
}

private struct CandidatePreviewBar: View {
    @Environment(\.colorScheme) private var colorScheme
    let appearance: AppearanceSettings
    @Binding var backdrop: PreviewBackdrop

    private let samples: [(label: String, text: String, comment: String?)] = [
        ("1", "输入法", "◇"),
        ("2", "输入", nil),
        ("3", "宿儒", nil),
        ("4", "酥乳", nil),
        ("5", "苏茹", nil),
    ]

    private var isDarkCanvas: Bool {
        switch backdrop {
        case .system: return colorScheme == .dark
        case .light: return false
        case .dark: return true
        }
    }

    private var canvasBackground: Color {
        switch backdrop {
        case .system:
            return Color(nsColor: .underPageBackgroundColor)
        case .light:
            return Color(white: 0.94)
        case .dark:
            return Color(white: 0.14)
        }
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            HStack {
                Text("实时预览")
                    .font(.caption.weight(.medium))
                    .foregroundStyle(.secondary)
                Spacer()
                Picker("预览背景", selection: $backdrop) {
                    ForEach(PreviewBackdrop.allCases) { mode in
                        Text(mode.title).tag(mode)
                    }
                }
                .labelsHidden()
                .pickerStyle(.segmented)
                .frame(width: 190)
                .controlSize(.small)
            }

            ViewThatFits(in: .horizontal) {
                previewPanel(candidateCount: 5)
                previewPanel(candidateCount: 4)
                previewPanel(candidateCount: 3)
                previewPanel(candidateCount: 2)
                previewPanel(candidateCount: 1)
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 16)
            .frame(maxWidth: .infinity)
            .background(canvasBackground, in: RoundedRectangle(cornerRadius: 10))
            .overlay(
                RoundedRectangle(cornerRadius: 10)
                    .strokeBorder(Color(nsColor: .separatorColor).opacity(0.6), lineWidth: 0.5)
            )
        }
    }

    private func previewPanel(candidateCount: Int) -> some View {
        HStack(spacing: appearance.itemSpacing) {
        ForEach(Array(samples.prefix(candidateCount).enumerated()), id: \.offset) { idx, item in
            let selected = idx == 0
            HStack(alignment: .firstTextBaseline, spacing: 3) {
                Text(item.label)
                    .font(Font(appearance.resolvedLabelFont()))
                    .foregroundStyle(selected
                        ? color(appearance.highlightTextColorHex, fallback: .white).opacity(0.85)
                        : color(appearance.labelColorHex, fallback: .gray))
                Text(item.text)
                    .font(Font(appearance.resolvedTextFont(bold: selected && appearance.boldHighlight)))
                    .foregroundStyle(selected
                        ? color(appearance.highlightTextColorHex, fallback: .white)
                        : color(appearance.textColorHex, fallback: .primary))
                if let comment = item.comment {
                    Text(comment)
                        .font(Font(appearance.resolvedLabelFont()))
                        .foregroundStyle(selected
                            ? color(appearance.highlightTextColorHex, fallback: .white).opacity(0.85)
                            : color(appearance.commentColorHex, fallback: .secondary))
                }
            }
            .padding(.horizontal, appearance.itemPaddingX / 2)
            .frame(height: appearance.itemHeight)
            .background(
                RoundedRectangle(cornerRadius: appearance.cornerRadius, style: .continuous)
                    .fill(selected
                        ? color(appearance.highlightBackgroundHex, fallback: .green)
                        : Color.clear)
            )
        }
        if appearance.showPagination {
            HStack(spacing: 4) {
                Text("‹")
                Text("›")
            }
            .font(.system(size: 13, weight: .medium))
            .foregroundStyle(color(appearance.labelColorHex, fallback: .gray))
            .padding(.horizontal, 6)
        }
        }
        .padding(.horizontal, appearance.panelPaddingX)
        .padding(.vertical, appearance.panelPaddingY)
        .background {
            RoundedRectangle(cornerRadius: appearance.cornerRadius, style: .continuous)
                .fill(color(appearance.panelBackgroundHex, fallback: .white))
                .shadow(color: .black.opacity(isDarkCanvas ? 0.35 : 0.12), radius: 8, y: 3)
        }
        .fixedSize()
        .accessibilityElement(children: .ignore)
        .accessibilityLabel("候选栏预览")
    }

    private func color(_ hex: String, fallback: Color) -> Color {
        Color(nsColor: AppearanceSettings.nsColor(hex: hex, fallback: NSColor(fallback)))
    }
}

// MARK: - AI 与排序参数

private struct ParametersView: View {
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

private struct FieldRowView: View {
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

// MARK: - 数字输入框

/// 和步进器、滑杆配对的数字输入框：直接输入目标值，回车或离开输入框时生效。
/// 超出范围时取最近的边界，并按步长取整；输入无法解析时恢复原值。
struct NumericField: View {
    let title: String
    let value: Double
    let range: ClosedRange<Double>
    let step: Double
    var defaultValue: Double?
    let commit: (Double) -> Void

    @State private var text = ""
    @FocusState private var focused: Bool

    var body: some View {
        TextField(title, text: $text, prompt: Text(placeholder))
            .labelsHidden()
            .textFieldStyle(.roundedBorder)
            .multilineTextAlignment(.trailing)
            .monospacedDigit()
            .frame(width: 64)
            .focused($focused)
            .onSubmit(apply)
            .onChange(of: focused) { _, isFocused in
                if !isFocused { apply() }
            }
            .onChange(of: value) { _, newValue in
                if !focused { text = Self.format(newValue, step: step) }
            }
            .onAppear { text = Self.format(value, step: step) }
            .help(placeholder)
            .accessibilityLabel(title)
            .accessibilityValue(Self.format(value, step: step))
    }

    private var placeholder: String {
        let bounds = "\(Self.format(range.lowerBound, step: step))–\(Self.format(range.upperBound, step: step))"
        guard let defaultValue else { return String(localized: "范围 \(bounds)") }
        return String(localized: "默认 \(Self.format(defaultValue, step: step))，范围 \(bounds)")
    }

    private func apply() {
        let normalized = text.trimmingCharacters(in: .whitespaces).replacingOccurrences(of: "，", with: ".")
        guard let parsed = Double(normalized), parsed.isFinite else {
            text = Self.format(value, step: step)
            return
        }
        var next = min(max(parsed, range.lowerBound), range.upperBound)
        if step > 0 {
            next = range.lowerBound + ((next - range.lowerBound) / step).rounded() * step
            next = min(next, range.upperBound)
        }
        text = Self.format(next, step: step)
        if next != value { commit(next) }
    }

    static func format(_ value: Double, step: Double) -> String {
        if step >= 1 { return String(format: "%.0f", value) }
        if step < 0.05 { return String(format: "%.2f", value) }
        return String(format: "%.1f", value)
    }
}

// MARK: - 候选映射（emoji_custom.txt）

private struct EmojiMappingView: View {
    @ObservedObject var store: SettingsStore

    var body: some View {
        VStack(spacing: 0) {
            Form {
                if let err = store.emojiErrorText {
                    Section {
                        Text(err).foregroundStyle(.red)
                    }
                } else if let ok = store.emojiStatusText {
                    Section {
                        Text(ok).foregroundStyle(.green)
                    }
                }

                Section {
                    if store.emojiEntries.isEmpty {
                        Text("还没有自定义映射，点左下角“添加一行”开始。")
                            .foregroundStyle(.secondary)
                    } else {
                        HStack(spacing: 12) {
                            Text("拼音或词")
                                .font(.caption.weight(.medium))
                                .foregroundStyle(.secondary)
                                .frame(width: 180, alignment: .leading)
                            Text("候选（多个用空格隔开）")
                                .font(.caption.weight(.medium))
                                .foregroundStyle(.secondary)
                                .frame(maxWidth: .infinity, alignment: .leading)
                            Color.clear.frame(width: 24, height: 1)
                        }
                        ForEach($store.emojiEntries) { $entry in
                            HStack(spacing: 12) {
                                TextField("拼音或词", text: $entry.key, prompt: Text("如 haha 或点赞"))
                                    .labelsHidden()
                                    .textFieldStyle(.roundedBorder)
                                    .frame(width: 180)
                                    .onChange(of: entry.key) { store.emojiDirty = true }
                                TextField("候选", text: $entry.candidates, prompt: Text("如 😄 🤣"))
                                    .labelsHidden()
                                    .textFieldStyle(.roundedBorder)
                                    .frame(maxWidth: .infinity)
                                    .onChange(of: entry.candidates) { store.emojiDirty = true }
                                Button {
                                    store.removeEmojiRow(id: entry.id)
                                } label: {
                                    Image(systemName: "trash")
                                        .foregroundStyle(.secondary)
                                }
                                .buttonStyle(.borderless)
                                .frame(width: 24)
                                .help("删除此行")
                                .accessibilityLabel("删除此行")
                            }
                        }
                    }
                } header: {
                    Text("候选映射")
                } footer: {
                    Text("键全为字母时按拼音匹配，否则按候选词匹配；保存后几秒内生效，无需重新部署。")
                }
            }
            .formStyle(.grouped)

            Divider()
            HStack {
                Button("添加一行") { store.addEmojiRow() }
                Button("重新读取") { store.reloadEmoji() }
                Spacer()
                Button("保存") { store.saveEmoji() }
                    .buttonStyle(.borderedProminent)
                    .disabled(!store.emojiDirty)
            }
            .padding(.horizontal, 18)
            .padding(.vertical, 12)
        }
    }
}

// MARK: - 状态与诊断

private struct StatusView: View {
    @ObservedObject var store: SettingsStore
    let showGuide: () -> Void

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

                Section("快捷操作") {
                    Button("重新打开使用引导", action: showGuide)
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

// MARK: - 从鼠须管迁移

private struct MigrationView: View {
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

// MARK: - App 入口与自检

@MainActor
final class SettingsAppDelegate: NSObject, NSApplicationDelegate {
    private var window: NSWindow?

    func applicationDidFinishLaunching(_ notification: Notification) {
        NSApp.setActivationPolicy(.regular)
        let store = SettingsStore()
        let hosting = NSHostingController(rootView: SettingsRootView(store: store))
        let win = NSWindow(contentViewController: hosting)
        win.title = String(localized: "Suzu 设置")
        win.styleMask = [.titled, .closable, .miniaturizable, .resizable, .fullSizeContentView]
        win.titlebarAppearsTransparent = false
        win.toolbarStyle = .unified
        win.setContentSize(NSSize(width: 878, height: 688))
        win.contentMinSize = NSSize(width: 720, height: 520)
        win.center()
        win.makeKeyAndOrderFront(nil)
        self.window = win
        NSApp.activate(ignoringOtherApps: true)
    }

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool {
        true
    }
}

private func runSelfCheck(dirPath: String) -> Int32 {
    let dirURL = URL(fileURLWithPath: dirPath, isDirectory: true)
    do {
        let fields = try SettingsBridge.describeFields()
        guard !fields.isEmpty else {
            fputs("describeFields returned empty\n", stderr)
            return 1
        }
        let before = try SettingsBridge.readValues(userDataDir: dirURL)
        guard before["llm_rerank/max_candidates"] != nil else {
            fputs("readValues missing llm_rerank/max_candidates\n", stderr)
            return 1
        }
        try SettingsBridge.writeChanges(userDataDir: dirURL, changes: [
            "llm_rerank/max_candidates": .number(12),
            "llm_rerank/stage2": .bool(false),
        ])
        let after = try SettingsBridge.readValues(userDataDir: dirURL)
        guard after["llm_rerank/max_candidates"] == .number(12),
              after["llm_rerank/stage2"] == .bool(false) else {
            fputs("readback mismatch after write\n", stderr)
            return 1
        }
        let yamlPath = dirURL.appendingPathComponent("suzu_settings.yaml").path
        guard FileManager.default.fileExists(atPath: yamlPath) else {
            fputs("suzu_settings.yaml not created\n", stderr)
            return 1
        }
        // 同时自检外观配置与候选映射读写
        var customAppearance = AppearanceSettings.wechatDefault
        customAppearance.fontSize = 18.5
        customAppearance.highlightBackgroundHex = "#123456"
        try customAppearance.save(to: dirURL)
        let loaded = AppearanceSettings.load(from: dirURL)
        guard loaded.fontSize == 18.5, loaded.highlightBackgroundHex == "#123456" else {
            fputs("appearance roundtrip mismatch\n", stderr)
            return 1
        }
        let savedCount = try SettingsBridge.saveEmojiEntries(userDataDir: dirURL, entries: [
            SettingsBridge.EmojiEntry(key: "Ha Ha", candidates: "😄  🤣"),
            SettingsBridge.EmojiEntry(key: "点赞", candidates: "👍"),
        ])
        let loadedEmoji = SettingsBridge.loadEmojiEntries(userDataDir: dirURL)
        guard savedCount == 2, loadedEmoji.count == 2,
              loadedEmoji[0].key == "haha", loadedEmoji[0].candidates == "😄 🤣" else {
            fputs("emoji roundtrip mismatch\n", stderr)
            return 1
        }
        try checkModelLibrary(in: dirURL)
        // 界面文案从 zh-Hans.lproj/Localizable.strings 读取；文件没打进包时这里会拿回占位值
        let probe = Bundle.main.localizedString(forKey: "排序参数已锁定", value: "\u{0}", table: nil)
        guard probe != "\u{0}" else {
            fputs("Localizable.strings missing from the app bundle\n", stderr)
            return 1
        }
        // 自检只读写临时目录，不发部署和外观通知：通知是全局的，会让正在运行的输入法重新部署
        print("SuzuSettings self-check passed: \(fields.count) fields, appearance, mappings and model library")
        return 0
    } catch {
        fputs("SuzuSettings self-check failed: \(error.localizedDescription)\n", stderr)
        return 1
    }
}

private func checkModelLibrary(in parent: URL) throws {
    struct CheckFailure: LocalizedError {
        let message: String
        var errorDescription: String? { message }
    }
    func check(_ condition: Bool, _ message: String) throws {
        guard condition else { throw CheckFailure(message: message) }
    }

    let fm = FileManager.default
    let isolated = parent.appendingPathComponent("model-check-\(UUID().uuidString)", isDirectory: true)
    try fm.createDirectory(at: isolated, withIntermediateDirectories: true)
    defer { try? fm.removeItem(at: isolated) }
    let userDataDir = isolated.appendingPathComponent("Suzu", isDirectory: true)
    let library = ModelLibrary(userDataDir: userDataDir)
    let catalog = try ModelLibrary.loadCatalog()
    let model = catalog[0]
    let selection = ModelLibrary.Selection.managed(model.directoryName)
    let legacyDir = isolated.appendingPathComponent("Rime", isDirectory: true)
    try fm.createDirectory(at: userDataDir, withIntermediateDirectories: true)
    try fm.createDirectory(at: legacyDir, withIntermediateDirectories: true)
    let legacy = ModelLibrary.Files(directory: legacyDir)
    let weights = Data("GGUF".utf8)
    let vocab = Data("词\n".utf8)
    try weights.write(to: legacy.weights)
    try vocab.write(to: legacy.vocab)
    try fm.createSymbolicLink(at: library.legacyFiles.weights, withDestinationURL: legacy.weights)
    try fm.createSymbolicLink(at: library.legacyFiles.vocab, withDestinationURL: legacy.vocab)
    try check(library.selection == .legacy && library.legacyFiles.isPresent, "legacy model pair not detected")
    try check(SettingsBridge.inspectStatus(userDataDir: userDataDir).modelIsSymlink, "legacy link not detected")

    let managedDir = library.root.appendingPathComponent(model.directoryName, isDirectory: true)
    try fm.createDirectory(at: managedDir, withIntermediateDirectories: true)
    let managed = ModelLibrary.Files(directory: managedDir)
    try weights.write(to: managed.weights)
    do {
        try library.select(selection)
        throw CheckFailure(message: "partial model replaced the current pair")
    } catch ModelLibrary.Failure.missing {}
    try check(library.selection == .legacy, "failed switch changed the selection")

    try vocab.write(to: managed.vocab)
    try library.select(selection)
    let status = SettingsBridge.inspectStatus(userDataDir: userDataDir)
    try check(library.selectedFiles?.weights == managed.weights && library.selectedFiles?.vocab == managed.vocab,
              "managed model and vocabulary did not resolve together")
    try check(status.modelExists && status.vocabExists && !status.modelIsSymlink, "diagnostics missed the selected pair")
    do {
        try library.remove(model)
        throw CheckFailure(message: "current model was deleted")
    } catch ModelLibrary.Failure.inUse {}

    try library.select(.disabled)
    try check(library.selectedFiles == nil && !SettingsBridge.inspectStatus(userDataDir: userDataDir).modelExists,
              "disabled model still visible as selected")
    try library.remove(model)
    try check(!library.containsFiles(for: model), "inactive model was not removed")

    try library.select(.legacy)
    let originalWeights = try Data(contentsOf: legacy.weights)
    let originalVocab = try Data(contentsOf: legacy.vocab)
    try check(library.legacyFiles.isPresent && originalWeights == weights && originalVocab == vocab,
              "model management modified the legacy files")

    let grammar = userDataDir.appendingPathComponent("wanxiang-lts-zh-hans.gram")
    try Data("fixture".utf8).write(to: grammar)
    try check(library.grammarEnabled, "existing grammar model was not recognized")
    try library.setGrammarEnabled(false)
    try check(!library.grammarEnabled && fm.fileExists(atPath: grammar.path),
              "disabling grammar removed the model file")
    try library.setGrammarEnabled(true)
    try check(library.grammarEnabled, "grammar model could not be enabled again")
    try library.removeGrammar()
    try check(library.grammarSize == nil && !library.grammarEnabled, "grammar model was not removed")
}

@main
@MainActor
struct SuzuSettingsMain {
    static func main() {
        if let idx = CommandLine.arguments.firstIndex(of: "--check-settings"),
           idx + 1 < CommandLine.arguments.count {
            exit(runSelfCheck(dirPath: CommandLine.arguments[idx + 1]))
        }

        let app = NSApplication.shared
        let delegate = SettingsAppDelegate()
        app.delegate = delegate
        withExtendedLifetime(delegate) {
            app.run()
        }
    }
}
