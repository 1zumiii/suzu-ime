import AppKit
import SwiftUI

enum SettingsSection: String, CaseIterable, Identifiable {
    case appearance = "外观"
    case gallery = "画廊"
    case inputFeatures = "输入功能"
    case shortcuts = "快捷键与工具"
    case aiAndRanking = "AI 与排序"
    case models = "模型"
    case personalWords = "个人词汇系统"
    case formulaWorkshop = "造词工坊"
    case dicts = "词库"
    case sync = "同步与迁移"
    case status = "状态与诊断"
    case about = "关于"

    var id: String { rawValue }

    var title: String {
        switch self {
        case .appearance: return String(localized: "方寸绘境 · Studio")
        case .gallery: return String(localized: "方寸画廊")
        case .inputFeatures: return String(localized: "输入功能")
        case .shortcuts: return String(localized: "快捷键与工具")
        case .aiAndRanking: return String(localized: "AI 与排序")
        case .models: return String(localized: "模型与推理")
        case .personalWords: return String(localized: "个人词汇系统")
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
        case .personalWords: return "text.badge.plus"
        case .formulaWorkshop: return "sparkle"
        case .dicts: return "books.vertical"
        case .sync: return "arrow.triangle.2.circlepath"
        case .status: return "stethoscope"
        case .about: return "info.circle"
        }
    }

    /// 只有标题说不清的页面才有，空的不显示
    var subtitle: String {
        switch self {
        case .appearance: return String(localized: "从字体到光影，定义你的每一寸输入空间。")
        case .aiAndRanking: return String(localized: "保存后立即生效。")
        case .formulaWorkshop: return String(localized: "自定义构词方式，让 AI 理解你创造的语言。")
        default: return ""
        }
    }
}

@MainActor

struct SettingsRootView: View {
    @ObservedObject var store: SettingsStore
    @StateObject private var models: ModelStore
    @StateObject private var dicts: DictStore
    @StateObject private var pleroma: PleromaStore
    @StateObject private var voice: VoiceStore
    @StateObject private var gallery: ThemeLibraryStore
    @AppStorage("didDismissSetupGuide") private var didDismissSetupGuide = false
    /// 只有 "dark" 和 "light"，与推理模式无关。旧版写过 "system"，按深色处理
    @AppStorage("settingsThemeMode") private var settingsThemeMode: String = "dark"
    @State private var selection: SettingsSection? = .gallery
    @State private var previousSection: SettingsSection = .gallery
    @State private var hovered: SettingsSection?
    @State private var showSaveToGallery = false
    @State private var showGuide = false
    @State private var didCheckGuide = false
    @State private var showSpotlight = false
    @State private var afterSpotlight: SettingsSection?     // 介绍关掉以后去哪一页
    @State private var wipe: DotWipe?
    @State private var aperture: ApertureSweep?
    @State private var toastClearance: CGFloat = 0
    @State private var wipeTask: Task<Void, Never>?
    @State private var wipeChange: (() -> Void)?     // 盖满之后要做的事，还没做
    @StateObject private var onlineGallery = OnlineGallery()

    /// 布局自检画图用：停在指定页面，不联网，也不弹引导
    private let quiet: Bool

    init(store: SettingsStore, start: SettingsSection = .gallery, quiet: Bool = false) {
        self.store = store
        self.quiet = quiet
        _selection = State(initialValue: start)
        _models = StateObject(wrappedValue: ModelStore(userDataDir: store.userDataDir))
        _dicts = StateObject(wrappedValue: DictStore(userDataDir: store.userDataDir))
        _voice = StateObject(wrappedValue: VoiceStore(userDataDir: store.userDataDir))
        _pleroma = StateObject(wrappedValue: PleromaStore(userDataDir: store.userDataDir))
        _gallery = StateObject(wrappedValue: ThemeLibraryStore(userDataDir: store.userDataDir).attached(to: store))
    }

    private var isEffectiveDark: Bool { settingsThemeMode != "light" }

    var body: some View {
        let inStudio = selection == .appearance
        Group {
            if inStudio {
                AppearanceView(
                    store: store,
                    gallery: gallery,
                    onExit: { go(to: previousSection) },
                    onOpenGallery: { go(to: .gallery) },
                    onSaveTheme: { showSaveToGallery = true }
                )
                .ignoresSafeArea(.container, edges: .top)   // 顶栏和红绿灯同一行
                .frame(maxWidth: .infinity, maxHeight: .infinity)
                .background {
                    StudioLook.panel
                        .anchorPreference(key: BackdropOrigin.self, value: .topLeading) { $0 }
                        .ignoresSafeArea()
                }
                .overlay { AppToastHost(clearance: toastClearance) }
                .onPreferenceChange(AppToastClearanceKey.self) { toastClearance = $0 }
                .background(NoInitialFocus(trigger: SettingsSection.appearance))
                .sheet(isPresented: $store.showUpdateSheet) {
                    if let release = store.updateSheetRelease {
                        UpdateSheet(store: store, release: release)
                    }
                }
                .saveThemeSheet($showSaveToGallery, gallery, store)
            } else {
                NavigationSplitView {
                    ScrollView {
                        VStack(alignment: .leading, spacing: 14) {
                            sidebarGroup("输入体验", sections: [
                                .appearance, .gallery, .inputFeatures, .shortcuts, .personalWords, .formulaWorkshop, .dicts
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
                                            .font(.system(size: 14.5, weight: .medium))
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
                    .background { StudioLook.bar.ignoresSafeArea() }
                    .navigationSplitViewColumnWidth(min: 176, ideal: 196, max: 236)
                } detail: {
                    let section = selection ?? .gallery
                    VStack(spacing: 0) {
                        pageHeader(section)
                        Divider()
                        Group {
                            switch section {
                            case .appearance:
                                EmptyView()
                            case .gallery:
                                GalleryView(store: store, library: gallery, online: onlineGallery)
                            case .inputFeatures:
                                InputFeaturesView(store: store)
                            case .shortcuts:
                                ShortcutsView(store: store)
                            case .aiAndRanking:
                                ParametersView(store: store)
                            case .models:
                                ModelSettingsView(store: models, pleroma: pleroma, voice: voice)
                            case .personalWords:
                                PersonalWordsView(store: store)
                            case .formulaWorkshop:
                                FormulaWorkshopView(store: store)
                            case .dicts:
                                DictsView(store: dicts)
                            case .sync:
                                SyncView(settings: store)
                            case .status:
                                StatusView(store: store, models: models, pleroma: pleroma)
                            case .about:
                                AboutView(store: store)
                            }
                        }
                        .scrollContentBackground(.hidden)
                        .frame(maxWidth: .infinity, maxHeight: .infinity)
                    }
                    .frame(maxWidth: .infinity, maxHeight: .infinity)
                    .background {
                        PleromaMacBackdrop()
                            .anchorPreference(key: BackdropOrigin.self, value: .topLeading) { $0 }
                            .ignoresSafeArea()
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
                    .saveThemeSheet($showSaveToGallery, gallery, store)
                    .font(.pageBody)
                }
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
        .overlay {
            if let aperture { WindowAperture(sweep: aperture).allowsHitTesting(false).accessibilityHidden(true) }
        }
        .tint(SyzygyTheme.accent)
        .onChange(of: selection) { old, next in
            if let old, old != .appearance, next == .appearance {
                previousSection = old
            }
            SettingsScrollbars.shared.pageChanged()
        }
        .onAppear {
            guard !quiet else { return }
            pleroma.refresh()
            SyzygyTheme.applyAppAppearance(mode: isEffectiveDark ? "dark" : "light")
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
            showGuide = fullGuide
            // 老用户升级后看一次新功能介绍，弹出就算看过
            if !fullGuide, FeatureSpotlightRecord.needsShow(userDataDir: store.userDataDir) {
                FeatureSpotlightRecord.markSeen(userDataDir: store.userDataDir)
                showSpotlight = true
            }
        }
        .onDisappear { finishWipe() }
        .onReceive(NotificationCenter.default.publisher(for: SettingsAppDelegate.showGuide)) { _ in
            guard !showGuide else { return }
            showSpotlight = false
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
        .sheet(isPresented: $showSpotlight, onDismiss: {
            if let next = afterSpotlight { go(to: next) }
            afterSpotlight = nil
        }) {
            let spotlight = FeatureSpotlight.current
            FeatureSpotlightView(spotlight: spotlight, dismiss: { showSpotlight = false }) {
                spotlight.prepare(pleroma)
                afterSpotlight = spotlight.section
                showSpotlight = false
            }
            .font(.pageBody)
        }
        .sheet(isPresented: $showGuide, onDismiss: {
            didDismissSetupGuide = true
            FeatureSpotlightRecord.markSeen(userDataDir: store.userDataDir)
        }) {
            SetupGuideView(store: store, models: models, pleroma: pleroma,
                           finish: { showGuide = false }) {
                selection = .models
                showGuide = false
            }
            .font(.pageBody)
        }
    }

    private func triggerThemeSwitch(to mode: String) {
        finishWipe()
        settingsThemeMode = mode
        let dark = mode == "dark"
        runWipe(cover: DotWipe.seconds, settle: 0.18, leave: DotWipe.seconds) {
            wipe = DotWipe(dark: dark, revealing: $0)
        } change: { SyzygyTheme.applyAppAppearance(mode: mode) }
    }

    /// 进出绘境时整页重建，要停顿一下，用方寸取景过场遮着换
    private func go(to section: SettingsSection) {
        guard section != selection, wipeChange == nil else { return }
        guard section == .appearance || selection == .appearance else {
            selection = section
            return
        }
        finishWipe()
        var sweep = ApertureSweep(dark: isEffectiveDark, back: section != .appearance)
        runWipe(cover: sweep.covering, settle: sweep.holding, leave: sweep.leaving) {
            sweep.leaves = $0
            aperture = sweep
        } change: { selection = section }
    }

    /// 先盖满窗口，做完 change 再散开。show 的参数是要不要散开
    private func runWipe(cover: Double, settle: Double, leave: Double, show: @escaping (Bool) -> Void, change: @escaping () -> Void) {
        guard !NSWorkspace.shared.accessibilityDisplayShouldReduceMotion else { return change() }
        wipeChange = change
        show(false)
        wipeTask = Task { @MainActor in
            do {
                try await Task.sleep(for: .seconds(cover + 0.03))
                wipeChange = nil
                change()
                try await Task.sleep(for: .milliseconds(20))    // 新页面在这中间搭好，搭得慢就多等
                try await Task.sleep(for: .seconds(settle))
                show(true)
                try await Task.sleep(for: .seconds(leave + 0.03))
                (wipe, aperture) = (nil, nil)
                wipeTask = nil
            } catch {
                // 新的切换或窗口关闭已接管
            }
        }
    }

    private func finishWipe() {
        guard let wipeTask else { return }
        wipeTask.cancel()
        self.wipeTask = nil
        (wipe, aperture) = (nil, nil)
        let change = wipeChange
        wipeChange = nil
        change?()
    }

    private func sidebarGroup(_ title: String, sections: [SettingsSection]) -> some View {
        VStack(alignment: .leading, spacing: 2) {
            Text(title)
                .font(.pageCaption.weight(.semibold))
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
        let accent = SyzygyTheme.accent
        return Button {
            go(to: section)
        } label: {
            HStack(spacing: 8) {
                Image(systemName: section.symbol)
                    .font(.system(size: 14.5, weight: .medium))
                    .foregroundStyle(isSelected ? AnyShapeStyle(accent) : AnyShapeStyle(.secondary))
                    .frame(width: 18, alignment: .center)
                Text(section.title)
                    .font(.system(size: 14, weight: isSelected ? .medium : .regular))
                    .foregroundStyle(.primary)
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
                isSelected ? accent.opacity(0.19) : Color.primary.opacity(hovered == section ? 0.05 : 0),
                in: RoundedRectangle(cornerRadius: 7)
            )
            .overlay(alignment: .leading) {
                if isSelected {
                    RoundedRectangle(cornerRadius: 1.5).fill(accent).frame(width: 2.5, height: 16).padding(.leading, 2)
                }
            }
            .contentShape(RoundedRectangle(cornerRadius: 7))
        }
        .buttonStyle(.plain)
        .onHover { hovered = $0 ? section : hovered == section ? nil : hovered }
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
                HStack(alignment: .firstTextBaseline, spacing: 8) {
                    Text(section.title)
                        .font(.pageTitle2.weight(.semibold))
                        .accessibilityAddTraits(.isHeader)
                    if section == .personalWords {
                        Text(verbatim: "Mneme").font(.pageTitle3).foregroundStyle(.secondary)
                    }
                }
                if !section.subtitle.isEmpty {
                    Text(section.subtitle)
                        .font(.pageSubheadline)
                        .foregroundStyle(.secondary)
                }
            }
            Spacer(minLength: 8)
            if section == .aiAndRanking {
                Button("管理模型") { selection = .models }
            } else if section == .models {
                HStack(spacing: 8) {
                    Text("启用 AI 排序")
                        .font(.system(size: 14))
                        .foregroundStyle(.secondary)
                    Toggle("", isOn: Binding(
                        get: { pleroma.enabled || models.activeTitle != nil },
                        set: { on in toggleAIOrdering(on) }
                    ))
                    .labelsHidden()
                    .toggleStyle(.switch)
                    .tint(HenosisPalette.purple)
                    .disabled(models.isBusy)
                }
            } else if section == .gallery {
                Button {
                    go(to: .appearance)
                } label: {
                    Label("打开方寸绘境", systemImage: "paintbrush")
                }
                .buttonStyle(.borderedProminent)
                .controlSize(.regular)
                GalleryOnlineHeaderControls(online: onlineGallery)
            } else if section == .appearance {
                AIConnectButton()
                Menu {
                    Button("去方寸画廊找主题") { selection = .gallery }
                    Divider()
                    Button("另存为我的主题…") { showSaveToGallery = true }
                    Button("导入主题包…") { gallery.chooseAndImport(applyAfter: true, to: store) }
                    Button("导出主题包…") { store.exportTheme() }
                    Button("导出预览动画…") { store.exportAnimation() }
                    if store.previousAppearance != nil {
                        Button("恢复换主题前的样子") { store.restorePreviousAppearance() }
                    }
                } label: {
                    Image(systemName: "ellipsis")
                        .font(.system(size: 14, weight: .medium))
                        .foregroundStyle(.secondary)
                        .frame(width: 28, height: 26)
                        .background(Color.primary.opacity(0.055), in: RoundedRectangle(cornerRadius: 7))
                        .overlay(RoundedRectangle(cornerRadius: 7).stroke(Color.primary.opacity(0.09), lineWidth: 1))
                        .contentShape(Rectangle())
                }
                .menuStyle(.borderlessButton)
                .menuIndicator(.hidden)
                .fixedSize()
                .disabled(gallery.busy || store.skinBusy || store.themeBusy)
                .help("主题操作")
                .accessibilityLabel("主题操作")
            }
        }
        .settingsColumn()
        .padding(.vertical, section == .appearance ? 12 : 16)
    }

    private func toggleAIOrdering(_ on: Bool) {
        guard on else {
            pleroma.turnOff()
            models.disable()
            return
        }
        if pleroma.mode == "fused", let combination = pleroma.combination {
            if case .ready = pleroma.choose(combination) { return }
        }
        if !pleroma.resumeSingle() { models.useDefault() }
    }
}

/// 窗口打开或切换页面时，AppKit 会把焦点放进第一个输入框。这里把焦点清掉，用户点了输入框才进入编辑。
