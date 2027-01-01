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
        ZStack {
            HStack(spacing: 8) {
                Button(action: onExit) {
                    Label("设置", systemImage: "chevron.left")
                        .font(.system(size: 12.5, weight: .medium))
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

                Spacer(minLength: 12)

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

            // 居中：实时引擎播放控制与交互事件触发条（宽度充足时显示）
            transportBar
        }
        .padding(.horizontal, 14)
        .frame(height: 42)
        .background(Color.primary.opacity(0.025))
    }

    private var transportBar: some View {
        HStack(spacing: 2) {
            if studio.sceneMoves {
                Button { studio.togglePlay() } label: {
                    HStack(spacing: 4) {
                        Image(systemName: studio.playing ? "pause.fill" : "play.fill")
                            .font(.system(size: 10))
                        Text(studio.playing ? "实时" : "暂停")
                            .font(.system(size: 11.5, weight: .medium))
                    }
                    .padding(.horizontal, 8)
                    .frame(height: 24)
                    .background(
                        studio.playing ? SyzygyTheme.accent.opacity(0.20) : Color.primary.opacity(0.05),
                        in: RoundedRectangle(cornerRadius: 5)
                    )
                    .overlay(
                        RoundedRectangle(cornerRadius: 5)
                            .strokeBorder(studio.playing ? SyzygyTheme.accent.opacity(0.45) : Color.clear, lineWidth: 1)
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
                        .padding(.horizontal, 6)
                        .frame(height: 24)
                }
                .menuStyle(.borderlessButton)
                .menuIndicator(.hidden)
                .fixedSize()
                .help("动画播放倍速")

                Divider().frame(height: 14).padding(.horizontal, 2)
            }

            if studio.sceneActive {
                triggerButton("弹出", event: 0)
                triggerButton("打字", event: 3)
            }
            Button {
                studio.shownState = nil
                studio.previewNextCandidate()
                studio.playAction?(1)
            } label: {
                Text("换选")
                    .font(.system(size: 11.5, weight: .medium))
                    .padding(.horizontal, 8)
                    .frame(height: 24)
                    .background(SyzygyTheme.accent.opacity(0.18), in: RoundedRectangle(cornerRadius: 5))
                    .foregroundStyle(.primary)
            }
            .buttonStyle(.plain)
            .help("切换高亮候选并预览切换动画")

            if studio.sceneActive {
                triggerButton("翻页", event: 2)
            }
        }
        .padding(3)
        .background(Color.primary.opacity(0.05), in: RoundedRectangle(cornerRadius: 8))
        .overlay(RoundedRectangle(cornerRadius: 8).strokeBorder(Color.primary.opacity(0.10), lineWidth: 1))
        .disabled(store.skinBusy || store.themeBusy)
    }

    private func triggerButton(_ title: LocalizedStringKey, event: Int32) -> some View {
        Button {
            studio.shownState = nil
            studio.playAction?(event)
        } label: {
            Text(title)
                .font(.system(size: 11.5))
                .foregroundStyle(.secondary)
                .padding(.horizontal, 7)
                .frame(height: 24)
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .help("触发场景事件")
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
