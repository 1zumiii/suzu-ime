import SwiftUI

/// 方寸绘境顶部工作台工具栏：返回设置、主题切换、撤销重做、实时播放与事件触发、MCP 与导出菜单
struct StudioTopBar: View {
    @ObservedObject var store: SettingsStore
    let studio: SceneStudio
    @ObservedObject var gallery: ThemeLibraryStore
    let onExit: () -> Void
    let onOpenGallery: () -> Void
    let onSaveTheme: () -> Void

    @State private var showThemes = false
    @State private var fullScreen = false

    private var activeThemeName: String {
        if let id = gallery.activeThemeId {
            if id == ThemeLibraryStore.scratchID { return String(localized: "临时画布") }
            if let item = gallery.items.first(where: { $0.id == id }) { return item.meta.name }
        }
        if studio.sceneActive, !studio.sceneTitle.isEmpty { return studio.sceneTitle }
        return String(localized: "当前外观")
    }

    private var isScratch: Bool { gallery.activeThemeId == ThemeLibraryStore.scratchID }

    var body: some View {
        TopBarLayout {
            HStack(spacing: 8) {
                Button(action: onExit) {
                    Label("离开方寸绘境", systemImage: "chevron.left")
                        .font(.system(size: 12.5, weight: .medium))
                        .fixedSize()
                }
                .buttonStyle(.borderless)
                .foregroundStyle(SyzygyTheme.accent)
                .help("返回设置主界面")

                Divider().frame(height: 15)

                Button { showThemes.toggle() } label: {
                    HStack(spacing: 6) {
                        Text(activeThemeName)
                            .font(.system(size: 12.5, weight: .semibold))
                            .lineLimit(1)
                            .frame(maxWidth: 160, alignment: .leading)
                        Image(systemName: "chevron.down")
                            .font(.system(size: 9.5, weight: .semibold))
                            .foregroundStyle(.secondary)
                    }
                    .padding(.horizontal, 9)
                    .frame(height: 26)
                    .background(Color.primary.opacity(0.06), in: RoundedRectangle(cornerRadius: 6))
                    .overlay(RoundedRectangle(cornerRadius: 6).strokeBorder(Color.primary.opacity(0.10), lineWidth: 1))
                }
                .buttonStyle(.plain)
                .help("快速切换主题")
                .popover(isPresented: $showThemes, arrowEdge: .bottom) {
                    ThemeQuickSwitcher(store: store, library: gallery, onOpenGallery: {
                        showThemes = false
                        onOpenGallery()
                    }, onSaveTheme: {
                        showThemes = false
                        onSaveTheme()
                    }, onPicked: { showThemes = false })
                }

                HStack(spacing: 2) {
                    Button { studio.undo() } label: {
                        Image(systemName: "arrow.uturn.backward")
                            .frame(width: 24, height: 24)
                    }
                    .disabled(!studio.canUndo)
                    .help("撤销（⌘Z）")

                    Button { studio.redo() } label: {
                        Image(systemName: "arrow.uturn.forward")
                            .frame(width: 24, height: 24)
                    }
                    .disabled(!studio.canRedo)
                    .help("重做（⇧⌘Z）")
                }
                .buttonStyle(.borderless)
                .controlSize(.small)
            }
            .padding(.leading, fullScreen ? 0 : 72)   // 让开红绿灯

            transportBar

            HStack(spacing: 8) {
                if isScratch {
                    Button("另存为我的主题…", action: onSaveTheme)
                        .buttonStyle(.borderedProminent)
                        .controlSize(.small)
                } else {
                    HStack(spacing: 5) {
                        Circle()
                            .fill(Color.green.opacity(0.85))
                            .frame(width: 6, height: 6)
                        Text("自动生效")
                            .font(.system(size: 11.5))
                            .foregroundStyle(.secondary)
                    }
                    .padding(.trailing, 2)
                }

                AIConnectButton()

                Menu {
                    Button("去方寸画廊找主题", action: onOpenGallery)
                    Divider()
                    Button("另存为我的主题…", action: onSaveTheme)
                    Button("导入主题包…") { gallery.chooseAndImport(applyAfter: true, to: store) }
                    Button("导出主题包…") { store.exportTheme() }
                    Button("导出预览动画…") { store.exportAnimation() }
                    if store.previousAppearance != nil {
                        Divider()
                        Button("恢复换主题前的样子") { store.restorePreviousAppearance() }
                    }
                } label: {
                    HStack(spacing: 4) {
                        Text("导出")
                            .font(.system(size: 12, weight: .medium))
                        Image(systemName: "chevron.down")
                            .font(.system(size: 9, weight: .semibold))
                            .foregroundStyle(.secondary)
                    }
                    .padding(.horizontal, 9)
                    .frame(height: 26)
                    .background(Color.primary.opacity(0.06), in: RoundedRectangle(cornerRadius: 6))
                    .overlay(RoundedRectangle(cornerRadius: 6).strokeBorder(Color.primary.opacity(0.10), lineWidth: 1))
                    .contentShape(Rectangle())
                }
                .menuStyle(.button)
                .buttonStyle(.plain)
                .menuIndicator(.hidden)
                .fixedSize()
                .disabled(gallery.busy || store.skinBusy || store.themeBusy)
                .help("主题导入与导出")
            }
        }
        .padding(.horizontal, 14)
        .frame(height: StudioTitlebar.height)
        .background(StudioTitlebar(fullScreen: $fullScreen))
        .background(StudioLook.bar)
    }

    /// 左边是场景播放的开关和倍速，右边几个是点一下播一次的动作
    private var transportBar: some View {
        HStack(spacing: 6) {
            if studio.sceneMoves {
                Button { studio.togglePlay() } label: {
                    HStack(spacing: 4) {
                        Image(systemName: studio.playing ? "pause.fill" : "play.fill")
                            .font(.system(size: 10))
                        Text(studio.playing ? "播放中" : "已暂停")
                            .font(.system(size: 11.5, weight: .medium))
                    }
                    .padding(.horizontal, 8)
                    .frame(height: 24)
                    .background(
                        studio.playing ? SyzygyTheme.accent.opacity(0.20) : Color.primary.opacity(0.05),
                        in: RoundedRectangle(cornerRadius: 6)
                    )
                    .overlay(
                        RoundedRectangle(cornerRadius: 6)
                            .strokeBorder(studio.playing ? SyzygyTheme.accent.opacity(0.45) : StudioLook.line, lineWidth: 1)
                    )
                    .foregroundStyle(studio.playing ? SyzygyTheme.accent : .secondary)
                }
                .buttonStyle(.plain)
                .help(studio.playing ? "暂停场景动画" : "播放场景动画")

                Menu {
                    ForEach([0.5, 1.0, 1.5, 2.0], id: \.self) { k in
                        Button("\(k.formatted())×") { studio.speedPercent = k * 100 }
                    }
                } label: {
                    Text(verbatim: "\((studio.speedPercent / 100).formatted(.number.precision(.fractionLength(0...1))))×")
                        .font(.system(size: 11).monospacedDigit())
                        .foregroundStyle(.secondary)
                        .padding(.horizontal, 4)
                        .frame(height: 24)
                }
                .menuStyle(.borderlessButton)
                .menuIndicator(.hidden)
                .fixedSize()
                .help("播放速度")

                Divider().frame(height: 14).padding(.horizontal, 2)
            }

            Text("预览")
                .font(.system(size: 11))
                .foregroundStyle(.tertiary)
            if studio.sceneActive {
                trigger("弹出", help: "播放一次弹出动画") { studio.playAction?(0) }
                trigger("打字", help: "播放一次打字动画") { studio.playAction?(3) }
            }
            trigger("切换", help: "高亮换到下一个候选，播放一次切换动画") {
                studio.previewNextCandidate()
                studio.playAction?(1)
            }
            if studio.sceneActive {
                trigger("翻页", help: "播放一次翻页动画") { studio.playAction?(2) }
            }
        }
        .fixedSize()
        .disabled(store.skinBusy || store.themeBusy)
    }

    private func trigger(_ title: LocalizedStringKey, help: LocalizedStringKey, _ play: @escaping () -> Void) -> some View {
        Button(title) {
            studio.shownState = nil
            play()
        }
        .buttonStyle(TriggerStyle())
        .help(help)
    }
}

/// 点一下播一次：几个按钮平时都一样，按下时亮起，松手后慢慢暗下去，不留选中的样子
private struct TriggerStyle: ButtonStyle {
    @Environment(\.isEnabled) private var enabled

    func makeBody(configuration: Configuration) -> some View {
        let on = configuration.isPressed, shape = RoundedRectangle(cornerRadius: 6)
        configuration.label
            .font(.system(size: 11.5, weight: .medium))
            .foregroundStyle(on ? Color.white : Color.primary)
            .padding(.horizontal, 10)
            .frame(height: 24)
            .background(on ? SyzygyTheme.accent : Color.primary.opacity(0.06), in: shape)
            .overlay(shape.strokeBorder(StudioLook.line, lineWidth: 1))
            .scaleEffect(on ? 0.95 : 1)
            .opacity(enabled ? 1 : 0.45)
            .contentShape(shape)
            .animation(on ? nil : .easeOut(duration: 0.4), value: on)
    }
}

/// 左中右三段。中间的尽量居中，窗口窄了就让到空着的地方，不压住两边
private struct TopBarLayout: Layout {
    private let gap: CGFloat = 12

    func sizeThatFits(proposal: ProposedViewSize, subviews: Subviews, cache: inout ()) -> CGSize {
        let sizes = subviews.map { $0.sizeThatFits(.unspecified) }
        return CGSize(width: proposal.width ?? sizes.reduce(gap * 2) { $0 + $1.width }, height: sizes.map(\.height).max() ?? 0)
    }

    func placeSubviews(in b: CGRect, proposal: ProposedViewSize, subviews: Subviews, cache: inout ()) {
        guard subviews.count == 3 else { return }
        let middle = subviews[1].sizeThatFits(.unspecified).width, right = subviews[2].sizeThatFits(.unspecified).width
        let room = ProposedViewSize(width: max(0, b.width - middle - right - gap * 2), height: b.height)
        let left = subviews[0].sizeThatFits(room).width
        let x = max(b.minX + left + gap, min(b.midX - middle / 2, b.maxX - right - gap - middle))
        subviews[0].place(at: CGPoint(x: b.minX, y: b.midY), anchor: .leading, proposal: room)
        subviews[1].place(at: CGPoint(x: x, y: b.midY), anchor: .leading, proposal: .unspecified)
        subviews[2].place(at: CGPoint(x: b.maxX, y: b.midY), anchor: .trailing, proposal: .unspecified)
    }
}

/// 顶栏主题切换器弹出的快速预览网格
private struct ThemeQuickSwitcher: View {
    @ObservedObject var store: SettingsStore
    @ObservedObject var library: ThemeLibraryStore
    let onOpenGallery: () -> Void
    let onSaveTheme: () -> Void
    let onPicked: () -> Void

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            HStack {
                Text("快速切换主题").font(.headline)
                Spacer()
                Button("方寸画廊…", action: onOpenGallery).controlSize(.small)
                Button("另存为…", action: onSaveTheme).controlSize(.small)
            }
            Divider()
            ScrollView {
                VStack(alignment: .leading, spacing: 10) {
                    section(String(localized: "我的主题"), items: (library.scratch.map { [$0] } ?? []) + library.filteredItems(for: .custom))
                    let imported = library.filteredItems(for: .imported)
                    if !imported.isEmpty {
                        section(String(localized: "主题包（只读）"), items: imported)
                    }
                }
            }
            .frame(maxHeight: 360)
        }
        .padding(12)
        .frame(width: 420)
        .task {
            await library.prepareCards(library.items + (library.scratch.map { [$0] } ?? []))
        }
    }

    @ViewBuilder
    private func section(_ title: String, items: [GalleryThemeItem]) -> some View {
        if !items.isEmpty {
            Text(title).font(.caption.weight(.semibold)).foregroundStyle(.secondary)
            LazyVGrid(columns: [GridItem(.adaptive(minimum: 175), spacing: 8)], spacing: 8) {
                ForEach(items) { item in
                    let media = library.previewCache[item.id] ?? GalleryPreviewMedia()
                    let active = library.activeThemeId == item.id
                    Button {
                        library.apply(item, to: store)
                        onPicked()
                    } label: {
                        VStack(spacing: 4) {
                            CandidateThumbnail(settings: item.settings, background: media.background, widget: media.widget,
                                               frame: media.frame, userDataDir: item.folderURL)
                                .id(item.meta.updatedAt)
                                .frame(height: 58)
                                .background(SyzygyTheme.previewWell, in: RoundedRectangle(cornerRadius: 6))
                                .clipShape(RoundedRectangle(cornerRadius: 6))
                            Text(item.meta.name).font(.caption).lineLimit(1)
                        }
                        .padding(5)
                        .background(Color.primary.opacity(active ? 0.08 : 0.03), in: RoundedRectangle(cornerRadius: 8))
                        .overlay(RoundedRectangle(cornerRadius: 8).strokeBorder(active ? AnyShapeStyle(SyzygyTheme.accent) : AnyShapeStyle(.separator), lineWidth: active ? 1.5 : 0.5))
                    }
                    .buttonStyle(.plain)
                }
            }
        }
    }
}
