import AppKit
import SwiftUI

private enum SettingsSection: String, CaseIterable, Identifiable {
    case appearance = "外观"
    case aiAndRanking = "AI 与排序"
    case emojiMapping = "候选映射"
    case migration = "从鼠须管迁移"
    case status = "状态与诊断"

    var id: String { rawValue }

    var symbol: String {
        switch self {
        case .appearance: return "paintbrush.fill"
        case .aiAndRanking: return "sparkles"
        case .emojiMapping: return "face.smiling.fill"
        case .migration: return "arrow.right.doc.on.clipboard"
        case .status: return "info.circle.fill"
        }
    }

    var tint: Color {
        switch self {
        case .appearance: return .blue
        case .aiAndRanking: return .purple
        case .emojiMapping: return .orange
        case .migration: return .green
        case .status: return .gray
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
        appearanceToast = "已复制当前外观参数 JSON"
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
            appearanceToast = "保存外观失败：\(error.localizedDescription)"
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
            statusText = "已保存并通知输入法重新部署"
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
            emojiStatusText = "已保存 \(count) 条映射，几秒内生效"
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
        statusActionNote = "已通知输入法重新部署"
    }

    func triggerSyncFromStatus() {
        SettingsBridge.notifySync()
        statusActionNote = "已通知输入法同步用户数据"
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
    @State private var selection: SettingsSection? = .appearance

    var body: some View {
        NavigationSplitView {
            List(SettingsSection.allCases, selection: $selection) { section in
                HStack(spacing: 8) {
                    ZStack {
                        RoundedRectangle(cornerRadius: 5, style: .continuous)
                            .fill(section.tint.gradient)
                            .frame(width: 22, height: 22)
                        Image(systemName: section.symbol)
                            .font(.system(size: 11, weight: .semibold))
                            .foregroundStyle(.white)
                    }
                    Text(section.rawValue)
                        .font(.body)
                }
                .padding(.vertical, 2)
                .tag(section)
            }
            .listStyle(.sidebar)
            .navigationSplitViewColumnWidth(min: 165, ideal: 175, max: 200)
        } detail: {
            Group {
                switch selection ?? .appearance {
                case .appearance:
                    AppearanceView(store: store)
                case .aiAndRanking:
                    ParametersView(store: store)
                case .emojiMapping:
                    EmojiMappingView(store: store)
                case .migration:
                    MigrationView(store: store)
                case .status:
                    StatusView(store: store)
                }
            }
            .frame(maxWidth: .infinity, maxHeight: .infinity)
        }
        .frame(minWidth: 660, minHeight: 500)
    }
}

// MARK: - 外观设置（实时热生效）

private enum PreviewBackdrop: String, CaseIterable, Identifiable {
    case system = "跟随系统"
    case light = "浅色"
    case dark = "深色"
    var id: String { rawValue }
}

private struct AppearanceView: View {
    @ObservedObject var store: SettingsStore
    @State private var backdrop: PreviewBackdrop = .system

    var body: some View {
        VStack(spacing: 0) {
            CandidatePreviewBar(appearance: store.appearance, backdrop: $backdrop)
            Divider()
            Form {
                Section("预设配色") {
                    HStack(spacing: 8) {
                        Button("Suzu 默认") { store.applyPreset(.suzuDefault) }
                        Button("微信键盘") { store.applyPreset(.wechatDefault) }
                        Button("浅色极简") { store.applyPreset(.lightMinimal) }
                        Button("深色极简") { store.applyPreset(.darkMinimal) }
                        Spacer()
                        Button("复制参数 JSON") { store.copyAppearanceJSON() }
                    }
                    if let toast = store.appearanceToast {
                        Text(toast)
                            .font(.caption)
                            .foregroundStyle(.secondary)
                    }
                }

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
                        title: "候选字号",
                        value: Binding(
                            get: { store.appearance.fontSize },
                            set: { v in store.updateAppearance { $0.fontSize = v } }
                        ),
                        range: 12...24,
                        step: 0.5,
                        unit: "pt"
                    )

                    sliderRow(
                        title: "序号与标志字号",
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
                    colorRow("候选框背景", hex: \.panelBackgroundHex)
                    colorRow("高亮背景", hex: \.highlightBackgroundHex)
                    colorRow("候选文字", hex: \.textColorHex)
                    colorRow("高亮文字", hex: \.highlightTextColorHex)
                    colorRow("序号颜色", hex: \.labelColorHex)
                    colorRow("注释与 ◇ 标志", hex: \.commentColorHex)
                }

                Section("尺寸与间距") {
                    sliderRow(
                        title: "圆角半径",
                        value: Binding(
                            get: { store.appearance.cornerRadius },
                            set: { v in store.updateAppearance { $0.cornerRadius = v } }
                        ),
                        range: 0...14,
                        step: 1,
                        unit: "pt"
                    )
                    sliderRow(
                        title: "候选行高",
                        value: Binding(
                            get: { store.appearance.itemHeight },
                            set: { v in store.updateAppearance { $0.itemHeight = v } }
                        ),
                        range: 18...38,
                        step: 1,
                        unit: "pt"
                    )
                    sliderRow(
                        title: "候选左右留白",
                        value: Binding(
                            get: { store.appearance.itemPaddingX },
                            set: { v in store.updateAppearance { $0.itemPaddingX = v } }
                        ),
                        range: 4...24,
                        step: 1,
                        unit: "pt"
                    )
                    sliderRow(
                        title: "候选间距",
                        value: Binding(
                            get: { store.appearance.itemSpacing },
                            set: { v in store.updateAppearance { $0.itemSpacing = v } }
                        ),
                        range: 0...12,
                        step: 1,
                        unit: "pt"
                    )
                    sliderRow(
                        title: "面板水平边距",
                        value: Binding(
                            get: { store.appearance.panelPaddingX },
                            set: { v in store.updateAppearance { $0.panelPaddingX = v } }
                        ),
                        range: 0...14,
                        step: 1,
                        unit: "pt"
                    )
                    sliderRow(
                        title: "面板垂直边距",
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
                Text(step < 1 ? String(format: "%.1f %@", value.wrappedValue, unit)
                              : String(format: "%.0f %@", value.wrappedValue, unit))
                    .monospacedDigit()
                    .foregroundStyle(.secondary)
                    .frame(width: 48, alignment: .trailing)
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
                ColorPicker("", selection: Binding(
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
                Picker("", selection: $backdrop) {
                    ForEach(PreviewBackdrop.allCases) { mode in
                        Text(mode.rawValue).tag(mode)
                    }
                }
                .pickerStyle(.segmented)
                .frame(width: 190)
                .controlSize(.small)
            }

            HStack {
                Spacer(minLength: 0)
                HStack(spacing: appearance.itemSpacing) {
                    ForEach(Array(samples.enumerated()), id: \.offset) { idx, item in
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
                .background(
                    RoundedRectangle(cornerRadius: appearance.cornerRadius, style: .continuous)
                        .fill(color(appearance.panelBackgroundHex, fallback: .white))
                        .shadow(color: .black.opacity(isDarkCanvas ? 0.35 : 0.12), radius: 8, y: 3)
                )
                Spacer(minLength: 0)
            }
            .padding(.horizontal, 20)
            .padding(.vertical, 18)
            .background(
                RoundedRectangle(cornerRadius: 10, style: .continuous)
                    .fill(canvasBackground)
            )
            .overlay(
                RoundedRectangle(cornerRadius: 10, style: .continuous)
                    .strokeBorder(Color(nsColor: .separatorColor).opacity(0.6), lineWidth: 0.5)
            )
        }
        .padding(.horizontal, 20)
        .padding(.vertical, 14)
    }

    private func color(_ hex: String, fallback: Color) -> Color {
        Color(nsColor: AppearanceSettings.nsColor(hex: hex, fallback: NSColor(fallback)))
    }
}

// MARK: - AI 与排序参数

private struct ParametersView: View {
    @ObservedObject var store: SettingsStore

    var body: some View {
        VStack(spacing: 0) {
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

            Divider()
            HStack {
                Button("恢复默认") { store.resetToDefaults() }
                Button("打开数据目录") { NSWorkspace.shared.open(store.userDataDir) }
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
                Text("\(cur)")
                    .monospacedDigit()
                    .foregroundStyle(.secondary)
                    .frame(minWidth: 32, alignment: .trailing)
                Stepper("", value: Binding(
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
                Text(Self.formatFloat(cur, step: step))
                    .monospacedDigit()
                    .foregroundStyle(.secondary)
                    .frame(width: 40, alignment: .trailing)
            }
        }
    }

    private static func formatFloat(_ value: Double, step: Double) -> String {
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
                                TextField("", text: $entry.key, prompt: Text("如 haha 或 点赞"))
                                    .labelsHidden()
                                    .textFieldStyle(.roundedBorder)
                                    .frame(width: 180)
                                    .onChange(of: entry.key) { _ in store.emojiDirty = true }
                                TextField("", text: $entry.candidates, prompt: Text("如 😄 🤣"))
                                    .labelsHidden()
                                    .textFieldStyle(.roundedBorder)
                                    .frame(maxWidth: .infinity)
                                    .onChange(of: entry.candidates) { _ in store.emojiDirty = true }
                                Button {
                                    store.removeEmojiRow(id: entry.id)
                                } label: {
                                    Image(systemName: "trash")
                                        .foregroundStyle(.secondary)
                                }
                                .buttonStyle(.borderless)
                                .frame(width: 24)
                                .help("删除此行")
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
                                 ? "已就绪（\(String(format: "%.1f", mb)) MB，软链）"
                                 : "已就绪（\(String(format: "%.1f", mb)) MB）")
                                .foregroundStyle(.green)
                        } else {
                            Text("未找到 suzu.gguf")
                                .foregroundStyle(.orange)
                        }
                    }
                    LabeledContent("模型词表") {
                        Text(store.statusInfo.vocabExists ? "已就绪" : "缺失")
                            .foregroundStyle(store.statusInfo.vocabExists ? .green : .orange)
                    }
                    LabeledContent("AI 熔断状态") {
                        Text(store.statusInfo.breakerTripped ? "已熔断（可在输入法菜单恢复）" : "正常")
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
                        Text("\(store.statusInfo.emojiCount) 条")
                            .monospacedDigit()
                            .foregroundStyle(.secondary)
                    }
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
                                Text("AI 模型权重")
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
        if !store.inspection.hasUserDB { return "鼠须管目录中未找到用户词库" }
        return store.inspection.targetHasUserDB
            ? "导入 \(store.inspection.userDBEntryCount) 个词库文件，导入前先备份现有词库"
            : "导入 \(store.inspection.userDBEntryCount) 个词库文件"
    }

    private var habitsSubtitle: String {
        if store.inspection.habitFiles.isEmpty { return "未找到个人习惯或自定义短语文件" }
        return "可导入：\(store.inspection.habitFiles.joined(separator: "、"))"
    }

    private var modelSubtitle: String {
        if !store.inspection.hasModel { return "鼠须管目录中未找到 suzu.gguf" }
        return "建立只读软链，不重复占用磁盘空间"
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
        win.title = "Suzu 设置"
        win.styleMask = [.titled, .closable, .miniaturizable, .resizable, .fullSizeContentView]
        win.titlebarAppearsTransparent = false
        win.toolbarStyle = .unified
        win.setContentSize(NSSize(width: 820, height: 680))
        win.minSize = NSSize(width: 680, height: 540)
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
        SettingsBridge.notifyDeploy()
        AppearanceSettings.notifyChanged()
        print("SuzuSettings self-check passed: \(fields.count) fields, wrote \(yamlPath), appearance.json & emoji_custom.txt")
        return 0
    } catch {
        fputs("SuzuSettings self-check failed: \(error.localizedDescription)\n", stderr)
        return 1
    }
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
