import AppKit
import SwiftUI

enum SettingsSection: String, CaseIterable, Identifiable {
    case appearance = "外观"
    case gallery = "画廊"
    case inputFeatures = "输入功能"
    case shortcuts = "快捷键与工具"
    case aiAndRanking = "AI 与排序"
    case models = "模型"
    case emojiMapping = "候选映射"
    case formulaWorkshop = "造词工坊"
    case dicts = "词库"
    case sync = "同步与迁移"
    case status = "状态与诊断"
    case about = "关于"

    var id: String { rawValue }

    var title: String {
        switch self {
        case .appearance: return String(localized: "方寸绘境")
        case .gallery: return String(localized: "方寸画廊")
        case .inputFeatures: return String(localized: "输入功能")
        case .shortcuts: return String(localized: "快捷键与工具")
        case .aiAndRanking: return String(localized: "AI 与排序")
        case .models: return String(localized: "模型与推理")
        case .emojiMapping: return String(localized: "候选映射")
        case .formulaWorkshop: return String(localized: "造词工坊")
        case .dicts: return String(localized: "词库")
        case .sync: return String(localized: "同步与迁移")
        case .status: return String(localized: "高级与诊断")
        case .about: return String(localized: "关于")
        }
    }

    var symbol: String {
        switch self {
        case .appearance: return "paintbrush"
        case .gallery: return "square.grid.2x2"
        case .inputFeatures: return "keyboard"
        case .shortcuts: return "command"
        case .aiAndRanking: return "sparkles"
        case .models: return "cpu"
        case .emojiMapping: return "text.badge.plus"
        case .formulaWorkshop: return "sparkle"
        case .dicts: return "books.vertical"
        case .sync: return "arrow.triangle.2.circlepath"
        case .status: return "stethoscope"
        case .about: return "info.circle"
        }
    }

    var subtitle: String {
        switch self {
        case .appearance: return String(localized: "从字体到光影，定义你的每一寸输入空间。")
        case .gallery: return String(localized: "收藏、切换与管理你的外观作品。")
        case .inputFeatures: return String(localized: "设置会自动保存。")
        case .shortcuts: return String(localized: "查看或修改候选操作的快捷键，以及各种输入工具的打法。")
        case .aiAndRanking: return String(localized: "调整候选排序和生成参数。保存后立即生效。")
        case .models: return String(localized: "管理本地 AI 推理模式与语法模型。")
        case .emojiMapping: return String(localized: "为常用拼音或词语添加自定义候选。")
        case .formulaWorkshop: return String(localized: "自定义构词方式，让 AI 理解你创造的语言。")
        case .dicts: return String(localized: "管理内置词库与自定义词库。")
        case .sync: return String(localized: "在同一网络里的设备之间同步词频和配置，或从鼠须管导入数据。")
        case .status: return String(localized: "查看运行环境和网络线路。")
        case .about: return String(localized: "版本、更新与项目信息。")
        }
    }
}

@MainActor

struct SettingsRootView: View {
    @ObservedObject var store: SettingsStore
    @StateObject private var models: ModelStore
    @StateObject private var dicts: DictStore
    @StateObject private var pleroma: PleromaStore
    @StateObject private var gallery: ThemeLibraryStore
    @AppStorage("didDismissSetupGuide") private var didDismissSetupGuide = false
    @AppStorage("settingsThemeMode") private var settingsThemeMode: String = "system"
    @AppStorage("syzygyDarkAutoMigrated") private var syzygyDarkAutoMigrated: Bool = false
    @AppStorage("lastKnownSyzygyState") private var lastKnownSyzygyState: Int = -1
    @Environment(\.colorScheme) private var colorScheme
    @State private var selection: SettingsSection? = .appearance
    @State private var showSaveToGallery = false
    @State private var showGuide = false
    @State private var didCheckGuide = false
    /// 只为介绍联合推理打开引导：直接停在推理模式这一步
    @State private var guideAtInference = false
    @State private var wipe: DotWipe?
    @State private var toastClearance: CGFloat = 0
    @State private var wipeTask: Task<Void, Never>?
    @StateObject private var onlineGallery = OnlineGallery()

    init(store: SettingsStore) {
        self.store = store
        _models = StateObject(wrappedValue: ModelStore(userDataDir: store.userDataDir, rimeDir: store.rimeDir))
        _dicts = StateObject(wrappedValue: DictStore(userDataDir: store.userDataDir))
        _pleroma = StateObject(wrappedValue: PleromaStore(userDataDir: store.userDataDir))
        _gallery = StateObject(wrappedValue: ThemeLibraryStore(userDataDir: store.userDataDir))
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
                        .appearance, .gallery, .inputFeatures, .shortcuts, .emojiMapping, .formulaWorkshop, .dicts
                    ])
                    sidebarGroup("本地 AI", sections: [
                        .aiAndRanking, .models
                    ])
                    sidebarGroup("维护", sections: [
                        .sync, .status, .about
                    ])
                }
                .padding(.horizontal, 10)
                .padding(.vertical, 10)
            }
            .safeAreaInset(edge: .bottom, spacing: 0) {
                VStack(spacing: 0) {
                    Divider()
                    VStack(spacing: 8) {
                        if let rel = store.availableUpdate {
                            Button {
                                selection = .about
                                store.showUpdateSheet = true
                            } label: {
                                Label("更新到 v\(rel.version.description)", systemImage: "arrow.down.circle.fill")
                                    .frame(maxWidth: .infinity, alignment: .leading)
                            }
                            .buttonStyle(.borderedProminent)
                            .controlSize(.large)
                        }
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
                                triggerThemeSwitch(to: next)
                            } label: {
                                Image(systemName: isEffectiveDark ? "sun.max.fill" : "moon.stars.fill")
                                    .font(.system(size: 13.5, weight: .medium))
                                    .foregroundStyle(
                                        isEffectiveDark
                                            ? Color(red: 0.98, green: 0.72, blue: 0.18)
                                            : SyzygyTheme.accent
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
                    }
                    .padding(12)
                }
            }
            .background {
                if pleromaActive && !isEffectiveDark {
                    LinearGradient(
                        colors: [SyzygyTheme.sidebarTop, SyzygyTheme.sidebarBottom],
                        startPoint: .top,
                        endPoint: .bottom
                    )
                    .ignoresSafeArea()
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
                        AppearanceView(store: store, gallery: gallery)
                    case .gallery:
                        GalleryView(store: store, library: gallery, online: onlineGallery)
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
                    case .sync:
                        SyncView(settings: store)
                    case .status:
                        StatusView(store: store)
                    case .about:
                        AboutView(store: store)
                    }
                }
                .scrollContentBackground(pleromaActive ? .hidden : .automatic)
                .frame(maxWidth: section == .appearance ? .infinity : 840, maxHeight: .infinity)
            }
            .frame(maxWidth: .infinity, maxHeight: .infinity)
            .background {
                if pleromaActive {
                    PleromaMacBackdrop()
                        .anchorPreference(key: BackdropOrigin.self, value: .topLeading) { $0 }
                        .ignoresSafeArea()
                }
            }
            .overlay { AppToastHost(clearance: toastClearance) }
            .onPreferenceChange(AppToastClearanceKey.self) { toastClearance = $0 }
            .background(NoInitialFocus(trigger: section))
            // 引导用了根视图的 sheet，更新弹窗挂在详情栏上，两个互不覆盖
            .sheet(isPresented: $store.showUpdateSheet) {
                if let release = store.updateSheetRelease {
                    UpdateSheet(store: store, release: release)
                }
            }
            .sheet(isPresented: $showSaveToGallery) {
                SaveThemeSheet(
                    defaultName: String(localized: "我的外观 \(gallery.count(for: .custom) + 1)"),
                    onSave: { name, author in
                        gallery.saveCurrent(name: name, author: author, from: store) { ok in
                            // 失败时画廊自己会提示原因
                            if ok {
                                store.notice(String(localized: "已保存到方寸画廊：\(name.trimmingCharacters(in: .whitespacesAndNewlines))"), .success)
                            }
                        }
                    }
                )
            }
        }
        .frame(minWidth: 720, minHeight: 520)
        .overlayPreferenceValue(BackdropOrigin.self) { anchor in
            if let wipe {
                GeometryReader { geo in
                    WindowDotWipe(wipe: wipe, origin: anchor.map { geo[$0] } ?? .zero)
                }
                .ignoresSafeArea()
                .allowsHitTesting(false)
                .accessibilityHidden(true)
            }
        }
        .environment(\.syzygyActive, pleromaActive)
        .tint(pleromaActive ? SyzygyTheme.accent : nil)
        .onChange(of: selection) { SettingsScrollbars.shared.pageChanged() }
        .onChange(of: pleromaActive, initial: true) { _, active in
            SettingsScrollbars.shared.syzygy = active
        }
        .onAppear {
            pleroma.refresh()
            syncInitialThemeOnAppear()
            gallery.installDefaultThemeIfPending(to: store)
            // 启动时统一探测各站点与 CDN 线路，各功能共用结果；再静默查软件更新与词库更新，有新版本在侧栏标出来
            dicts.refreshPackStatus()
            Task {
                await NetworkRoutes.shared.probeIfNeeded()
                store.checkForUpdatesQuietlyIfDue()
                dicts.checkPackUpdate(quiet: true)
            }
            guard !didCheckGuide else { return }
            didCheckGuide = true
            if CommandLine.arguments.contains("--preview-update") {
                selection = .about
                store.showUpdatePreview()
                return
            }
            if CommandLine.arguments.contains("--show-update") {
                selection = .about
                store.reloadUpdateState()
                if store.availableUpdate != nil {
                    store.showUpdateSheet = true
                }
                return
            }
            // 更新程序装完后用 --updated 打开设置，停在“关于”，能看到新版本号
            if CommandLine.arguments.contains("--updated") { selection = .about }
            // 安装包在没能自动添加输入法时用 --setup 打开设置，这时引导一定要出现。
            let fullGuide = !didDismissSetupGuide || CommandLine.arguments.contains("--setup")
            // 联合推理上线后，新老用户都看一次推理模式这一步；看过留下标记，之后的版本不再弹出
            guideAtInference = !fullGuide && !InferenceIntro.seen(userDataDir: store.userDataDir)
            showGuide = fullGuide || guideAtInference
        }
        .onDisappear { finishThemeSwitch() }
        .onChange(of: pleromaActive) { oldVal, newVal in
            guard oldVal != newVal else { return }
            let targetState = newVal ? 1 : 0
            // 窗口刚打开时 pleroma.refresh() 会把初始 false 刷成真实状态；
            // 若与上次记录一致，说明只是初始化加载，不播切换动画也不覆盖用户手动主题。
            guard lastKnownSyzygyState != targetState else { return }
            lastKnownSyzygyState = targetState
            if newVal {
                syzygyDarkAutoMigrated = true
                triggerThemeSwitch(to: "dark")
            } else {
                triggerThemeSwitch(to: "light")
            }
        }
        .onReceive(NotificationCenter.default.publisher(for: SettingsAppDelegate.showGuide)) { _ in
            guard !showGuide else { return }
            guideAtInference = false
            showGuide = true
        }
        .onReceive(NotificationCenter.default.publisher(for: SettingsAppDelegate.showAbout)) { _ in
            selection = .about
        }
        .onReceive(DistributedNotificationCenter.default().publisher(for: AppUpdater.openUpdateSheetNotification)) { _ in
            selection = .about
            store.reloadUpdateState()
            if store.availableUpdate != nil {
                store.showUpdateSheet = true
            }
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

    private func triggerThemeSwitch(to mode: String) {
        finishThemeSwitch()
        settingsThemeMode = mode
        guard !NSWorkspace.shared.accessibilityDisplayShouldReduceMotion else {
            SyzygyTheme.applyAppAppearance(mode: mode)
            return
        }

        wipe = DotWipe(dark: mode == "dark")
        wipeTask = Task { @MainActor in
            do {
                try await Task.sleep(for: DotWipe.sweep)
                SyzygyTheme.applyAppAppearance(mode: mode)
                try await Task.sleep(for: .milliseconds(180))
                wipe = DotWipe(dark: mode == "dark", revealing: true)
                try await Task.sleep(for: DotWipe.sweep)
                wipe = nil
                wipeTask = nil
            } catch {
                // 新的切换或窗口关闭已接管外观。
            }
        }
    }

    private func finishThemeSwitch() {
        guard let wipeTask else { return }
        wipeTask.cancel()
        self.wipeTask = nil
        wipe = nil
        SyzygyTheme.applyAppAppearance(mode: settingsThemeMode)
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
        case .about where store.availableUpdate != nil: return String(localized: "有新版本")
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
            } else if section == .gallery {
                GalleryOnlineHeaderControls(online: onlineGallery)
            } else if section == .appearance {
                Menu {
                    Button("去方寸画廊找外观") { selection = .gallery }
                    Divider()
                    Button("保存到方寸画廊…") { showSaveToGallery = true }
                    Button("导入外观…") { store.chooseTheme() }
                    Button("导出外观…") { store.exportTheme() }
                    if store.previousAppearance != nil {
                        Button("恢复上一次的外观") { store.restorePreviousAppearance() }
                    }
                } label: {
                    Label("外观操作", systemImage: "ellipsis.circle").labelStyle(.iconOnly)
                }
                .fixedSize()
                .disabled(store.skinBusy || store.themeBusy)
                .help("外观操作")
            }
        }
        .frame(maxWidth: section == .appearance ? .infinity : 840)
        .padding(.horizontal, 24)
        .padding(.vertical, section == .appearance ? 12 : 16)
    }
}

/// 窗口打开或切换页面时，AppKit 会把焦点放进第一个输入框。这里把焦点清掉，用户点了输入框才进入编辑。
