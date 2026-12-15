import AppKit
import SwiftUI

enum SettingsSection: String, CaseIterable, Identifiable {
    case appearance = "外观"
    case inputFeatures = "输入功能"
    case shortcuts = "快捷键与工具"
    case aiAndRanking = "AI 与排序"
    case models = "模型"
    case emojiMapping = "候选映射"
    case formulaWorkshop = "造词工坊"
    case dicts = "词库"
    case migration = "迁移"
    case status = "状态与诊断"

    var id: String { rawValue }

    var title: String {
        switch self {
        case .appearance: return String(localized: "外观")
        case .inputFeatures: return String(localized: "输入功能")
        case .shortcuts: return String(localized: "快捷键与工具")
        case .aiAndRanking: return String(localized: "AI 与排序")
        case .models: return String(localized: "模型与推理")
        case .emojiMapping: return String(localized: "候选映射")
        case .formulaWorkshop: return String(localized: "造词工坊")
        case .dicts: return String(localized: "词库")
        case .migration: return String(localized: "迁移")
        case .status: return String(localized: "状态与诊断")
        }
    }

    var symbol: String {
        switch self {
        case .appearance: return "paintbrush"
        case .inputFeatures: return "keyboard"
        case .shortcuts: return "command"
        case .aiAndRanking: return "sparkles"
        case .models: return "cpu"
        case .emojiMapping: return "text.badge.plus"
        case .formulaWorkshop: return "sparkle"
        case .dicts: return "books.vertical"
        case .migration: return "arrow.right.doc.on.clipboard"
        case .status: return "stethoscope"
        }
    }

    var subtitle: String {
        switch self {
        case .appearance: return String(localized: "调整候选栏的字体、颜色和间距。改动即时生效。")
        case .inputFeatures: return String(localized: "设置会自动保存。")
        case .shortcuts: return String(localized: "查看或修改候选操作的快捷键，以及各种输入工具的打法。")
        case .aiAndRanking: return String(localized: "调整候选排序和生成参数。保存后立即生效，无需重新部署。")
        case .models: return String(localized: "管理本地 AI 推理模式与语法模型。")
        case .emojiMapping: return String(localized: "为常用拼音或词语添加自定义候选。")
        case .formulaWorkshop: return String(localized: "自定义构词方式，让 AI 理解你创造的语言。")
        case .dicts: return String(localized: "管理内置词库与自定义词库。")
        case .migration: return String(localized: "从鼠须管导入用户词库、个人习惯和模型。")
        case .status: return String(localized: "查看数据、部署和 AI 熔断状态。")
        }
    }
}

@MainActor

struct SettingsRootView: View {
    @ObservedObject var store: SettingsStore
    @StateObject private var models: ModelStore
    @StateObject private var dicts: DictStore
    @StateObject private var pleroma: PleromaStore
    @AppStorage("didDismissSetupGuide") private var didDismissSetupGuide = false
    @AppStorage("settingsThemeMode") private var settingsThemeMode: String = "system"
    @AppStorage("syzygyDarkAutoMigrated") private var syzygyDarkAutoMigrated: Bool = false
    @AppStorage("lastKnownSyzygyState") private var lastKnownSyzygyState: Int = -1
    @Environment(\.colorScheme) private var colorScheme
    @State private var selection: SettingsSection? = .appearance
    @State private var showGuide = false
    @State private var didCheckGuide = false
    /// 只为介绍联合推理打开引导：直接停在推理模式这一步
    @State private var guideAtInference = false
    /// 纯 SwiftUI 圆形波纹切换动效状态
    @State private var rippleActive = false
    @State private var rippleProgress: CGFloat = 0
    @State private var rippleOpacity: Double = 0
    @State private var rippleToDark = true
    @State private var rippleFromBottomLeft = true
    @State private var rippleTask: Task<Void, Never>?

    init(store: SettingsStore) {
        self.store = store
        _models = StateObject(wrappedValue: ModelStore(userDataDir: store.userDataDir, rimeDir: store.rimeDir))
        _dicts = StateObject(wrappedValue: DictStore(userDataDir: store.userDataDir))
        _pleroma = StateObject(wrappedValue: PleromaStore(userDataDir: store.userDataDir))
    }

    private var pleromaActive: Bool { pleroma.isSyzygy }

    private var isEffectiveDark: Bool {
        switch settingsThemeMode {
        case "dark": return true
        case "light": return false
        default: return colorScheme == .dark
        }
    }

    var body: some View {
        NavigationSplitView {
            ScrollView {
                VStack(alignment: .leading, spacing: 14) {
                    sidebarGroup("输入体验", sections: [
                        .appearance, .inputFeatures, .shortcuts, .emojiMapping, .formulaWorkshop, .dicts
                    ])
                    sidebarGroup("本地 AI", sections: [
                        .aiAndRanking, .models
                    ])
                    sidebarGroup("维护", sections: [
                        .migration, .status
                    ])
                }
                .padding(.horizontal, 10)
                .padding(.vertical, 10)
            }
            .safeAreaInset(edge: .bottom, spacing: 0) {
                VStack(spacing: 0) {
                    Divider()
                    HStack(spacing: 8) {
                        Button {
                            guideAtInference = false
                            showGuide = true
                        } label: {
                            Label("使用引导", systemImage: "questionmark.circle")
                                .frame(maxWidth: .infinity, alignment: .leading)
                        }
                        .buttonStyle(.bordered)
                        .controlSize(.large)

                        Button {
                            let next = isEffectiveDark ? "light" : "dark"
                            triggerThemeSwitch(to: next, animated: true, fromBottomLeft: true)
                        } label: {
                            Image(systemName: isEffectiveDark ? "sun.max.fill" : "moon.stars.fill")
                                .font(.system(size: 13.5, weight: .medium))
                                .foregroundStyle(
                                    isEffectiveDark
                                        ? Color(red: 0.98, green: 0.72, blue: 0.18)
                                        : Color(red: 0.45, green: 0.35, blue: 0.90)
                                )
                                .contentTransition(.symbolEffect(.replace))
                                .frame(width: 18, height: 18)
                        }
                        .buttonStyle(.bordered)
                        .buttonBorderShape(.circle)
                        .controlSize(.large)
                        .help(isEffectiveDark ? "切换到浅色外观" : "切换到深色外观")
                        .accessibilityLabel(isEffectiveDark ? "切换到浅色外观" : "切换到深色外观")
                    }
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
                    case .inputFeatures:
                        InputFeaturesView(store: store)
                    case .shortcuts:
                        ShortcutsView(store: store)
                    case .aiAndRanking:
                        ParametersView(store: store)
                    case .models:
                        ModelSettingsView(store: models, pleroma: pleroma)
                    case .emojiMapping:
                        EmojiMappingView(store: store)
                    case .formulaWorkshop:
                        FormulaWorkshopView(store: store)
                    case .dicts:
                        DictsView(store: dicts)
                    case .migration:
                        MigrationView(store: store)
                    case .status:
                        StatusView(store: store)
                    }
                }
                .scrollContentBackground(pleromaActive ? .hidden : .automatic)
                .frame(maxWidth: 840, maxHeight: .infinity)
            }
            .frame(maxWidth: .infinity, maxHeight: .infinity)
            .background {
                if pleromaActive {
                    PleromaMacBackdrop()
                        .ignoresSafeArea()
                }
            }
            .background(NoInitialFocus(trigger: section))
            // 引导用了根视图的 sheet，更新弹窗挂在详情栏上，两个互不覆盖
            .sheet(isPresented: $store.showUpdateSheet) {
                if let release = store.updateSheetRelease {
                    UpdateSheet(store: store, release: release)
                }
            }
        }
        .frame(minWidth: 720, minHeight: 520)
        .overlay {
            if rippleActive {
                GeometryReader { geo in
                    let w = geo.size.width
                    let h = geo.size.height
                    let origin = rippleFromBottomLeft
                        ? CGPoint(x: 158, y: h - 28)
                        : CGPoint(x: w * 0.86, y: h * 0.14)
                    let maxR = hypot(max(origin.x, w - origin.x), max(origin.y, h - origin.y)) + 24
                    let curR = max(6, maxR * rippleProgress)
                    let fillCol = rippleToDark
                        ? Color(red: 0.11, green: 0.10, blue: 0.15)
                        : Color(red: 0.96, green: 0.95, blue: 0.99)
                    let ringCol = rippleToDark
                        ? Color(red: 0.62, green: 0.48, blue: 0.98)
                        : Color(red: 0.98, green: 0.74, blue: 0.24)

                    Circle()
                        .fill(fillCol)
                        .overlay(
                            Circle()
                                .stroke(ringCol.opacity(0.65), lineWidth: 2.5)
                        )
                        .frame(width: curR * 2, height: curR * 2)
                        .position(origin)
                        .opacity(rippleOpacity)
                }
                .ignoresSafeArea()
                .allowsHitTesting(false)
            }
        }
        .environment(\.syzygyActive, pleromaActive)
        .tint(pleromaActive ? SyzygyTheme.accent : nil)
        .onAppear {
            pleroma.refresh()
            syncInitialThemeOnAppear()
            // 不等打开词库页，启动时就查一次词库更新，有新版本在侧栏标出来
            dicts.refreshPackStatus()
            dicts.checkPackUpdate(quiet: true)
            guard !didCheckGuide else { return }
            didCheckGuide = true
            if CommandLine.arguments.contains("--preview-update") {
                selection = .status
                store.showUpdatePreview()
                return
            }
            // 安装包在没能自动添加输入法时用 --setup 打开设置，这时引导一定要出现。
            let fullGuide = !didDismissSetupGuide || CommandLine.arguments.contains("--setup")
            // 联合推理上线后，新老用户都看一次推理模式这一步；看过留下标记，之后的版本不再弹出
            guideAtInference = !fullGuide && !InferenceIntro.seen(userDataDir: store.userDataDir)
            showGuide = fullGuide || guideAtInference
        }
        .onChange(of: pleromaActive) { oldVal, newVal in
            guard oldVal != newVal else { return }
            let targetState = newVal ? 1 : 0
            // 窗口刚打开时 pleroma.refresh() 会把初始 false 刷成真实状态；
            // 若与上次记录一致，说明只是初始化加载，不播切换动画也不覆盖用户手动主题。
            guard lastKnownSyzygyState != targetState else { return }
            lastKnownSyzygyState = targetState
            if newVal {
                syzygyDarkAutoMigrated = true
                triggerThemeSwitch(to: "dark", animated: true, fromBottomLeft: false)
            } else {
                triggerThemeSwitch(to: "light", animated: true, fromBottomLeft: false)
            }
        }
        .onReceive(NotificationCenter.default.publisher(for: SettingsAppDelegate.showGuide)) { _ in
            guard !showGuide else { return }
            guideAtInference = false
            showGuide = true
        }
        .sheet(isPresented: $showGuide, onDismiss: {
            didDismissSetupGuide = true
            InferenceIntro.markSeen(userDataDir: store.userDataDir)
        }) {
            SetupGuideView(models: models, pleroma: pleroma, startAtInference: guideAtInference,
                           finish: { showGuide = false }) {
                selection = .models
                showGuide = false
            }
        }
    }

    private func syncInitialThemeOnAppear() {
        let isSyzygy = pleroma.isSyzygy
        if isSyzygy {
            if !syzygyDarkAutoMigrated || lastKnownSyzygyState == 0 {
                syzygyDarkAutoMigrated = true
                lastKnownSyzygyState = 1
                settingsThemeMode = "dark"
            }
        } else {
            if lastKnownSyzygyState == 1 {
                lastKnownSyzygyState = 0
                settingsThemeMode = "light"
            } else if lastKnownSyzygyState == -1 {
                lastKnownSyzygyState = 0
            }
        }
        SyzygyTheme.applyAppAppearance(mode: settingsThemeMode)
    }

    private func triggerThemeSwitch(to mode: String, animated: Bool, fromBottomLeft: Bool) {
        settingsThemeMode = mode
        let reduceMotion = NSWorkspace.shared.accessibilityDisplayShouldReduceMotion
        guard animated, !reduceMotion else {
            SyzygyTheme.applyAppAppearance(mode: mode)
            return
        }

        rippleTask?.cancel()
        rippleToDark = (mode == "dark")
        rippleFromBottomLeft = fromBottomLeft
        rippleProgress = 0.01
        rippleOpacity = 0.94
        rippleActive = true

        withAnimation(.timingCurve(0.22, 0.90, 0.34, 1.0, duration: 0.48)) {
            rippleProgress = 1.0
        }

        rippleTask = Task { @MainActor in
            try? await Task.sleep(nanoseconds: 420_000_000)
            guard !Task.isCancelled else { return }
            SyzygyTheme.applyAppAppearance(mode: mode)
            withAnimation(.easeOut(duration: 0.36)) {
                rippleOpacity = 0.0
            }
            try? await Task.sleep(nanoseconds: 380_000_000)
            guard !Task.isCancelled else { return }
            rippleActive = false
        }
    }

    private func sidebarGroup(_ title: String, sections: [SettingsSection]) -> some View {
        VStack(alignment: .leading, spacing: 2) {
            Text(title)
                .font(.caption.weight(.semibold))
                .foregroundStyle(.secondary)
                .padding(.horizontal, 10)
                .padding(.bottom, 3)
            ForEach(sections) { section in
                sidebarRow(section)
            }
        }
    }

    private func sidebarRow(_ section: SettingsSection) -> some View {
        let isSelected = (selection ?? .appearance) == section
        let accent = pleromaActive ? SyzygyTheme.accent : Color.accentColor
        return Button {
            selection = section
        } label: {
            HStack(spacing: 8) {
                Image(systemName: section.symbol)
                    .font(.system(size: 13.5, weight: .medium))
                    .foregroundStyle(isSelected ? Color.white : accent)
                    .frame(width: 18, alignment: .center)
                Text(section.title)
                    .font(.system(size: 13, weight: isSelected ? .medium : .regular))
                    .foregroundStyle(isSelected ? Color.white : Color.primary)
                Spacer(minLength: 4)
                if let hint = updateHint(section) {
                    Circle()
                        .fill(Color.yellow)
                        .frame(width: 8, height: 8)
                        .help(hint)
                }
            }
            .padding(.horizontal, 10)
            .padding(.vertical, 6)
            .frame(maxWidth: .infinity, alignment: .leading)
            .background(
                isSelected ? accent : Color.clear,
                in: RoundedRectangle(cornerRadius: 7)
            )
            .contentShape(RoundedRectangle(cornerRadius: 7))
        }
        .buttonStyle(.plain)
    }

    private func updateHint(_ section: SettingsSection) -> String? {
        switch section {
        case .status where store.availableUpdate != nil: return String(localized: "有新版本")
        case .dicts where dicts.packUpdate != nil: return String(localized: "词库有更新")
        default: return nil
        }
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
