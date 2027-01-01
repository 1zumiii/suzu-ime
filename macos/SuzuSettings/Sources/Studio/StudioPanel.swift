import SwiftUI

/// 画布底部的可折叠引擎抽屉：状态机、动画总览、资产库。默认收起成 31pt 底栏，点任一页签自动展开
struct StudioPanel: View {
    enum Tab: String, CaseIterable {
        case states, motion, library
        var title: LocalizedStringKey {
            switch self {
            case .states: "状态机"
            case .motion: "动画总览"
            case .library: "资产库"
            }
        }
        var symbol: String {
            switch self {
            case .states: "point.3.connected.trianglepath.dotted"
            case .motion: "slider.horizontal.3"
            case .library: "square.grid.2x2"
            }
        }
    }

    @ObservedObject var store: SettingsStore
    let studio: SceneStudio
    let gallery: ThemeLibraryStore
    @Binding var isOpen: Bool
    @AppStorage("studio.tab") private var rawTab = Tab.states.rawValue
    @State private var libraryMounted = false

    private var tab: Tab {
        Tab(rawValue: rawTab) ?? .states
    }

    private var stateCount: Int {
        guard let p = studio.part else { return 0 }
        return studio.scene?.prop(p, ["states"])?.items.count ?? 0
    }

    private var activeTrackCount: Int {
        studio.tracks.filter { $0.speed != 0 }.count
    }

    var body: some View {
        VStack(spacing: 0) {
            HStack(spacing: 4) {
                ForEach(Tab.allCases, id: \.self) { t in
                    let active = isOpen && tab == t
                    Button {
                        if active {
                            isOpen = false
                        } else {
                            rawTab = t.rawValue
                            isOpen = true
                        }
                    } label: {
                        HStack(spacing: 5) {
                            Image(systemName: t.symbol)
                                .font(.system(size: 10.5))
                            Text(t.title)
                                .font(.system(size: 11.5, weight: active ? .semibold : .regular))
                            if let count = badgeCount(t), count > 0 {
                                Text("\(count)")
                                    .font(.system(size: 10).monospacedDigit())
                                    .padding(.horizontal, 5)
                                    .padding(.vertical, 0.5)
                                    .background(Color.primary.opacity(0.08), in: Capsule())
                            }
                        }
                        .foregroundStyle(active ? AnyShapeStyle(SyzygyTheme.accent) : AnyShapeStyle(.secondary))
                        .padding(.horizontal, 9)
                        .frame(height: 22)
                        .background(active ? SyzygyTheme.accent.opacity(0.18) : Color.clear, in: RoundedRectangle(cornerRadius: 5))
                        .contentShape(Rectangle())
                    }
                    .buttonStyle(.plain)
                }

                Spacer(minLength: 8)

                Button { isOpen.toggle() } label: {
                    HStack(spacing: 4) {
                        Image(systemName: isOpen ? "chevron.down" : "chevron.up")
                            .font(.system(size: 9.5, weight: .semibold))
                        Text(isOpen ? "收起底部工作区" : "展开底部工作区")
                            .font(.system(size: 11))
                    }
                    .foregroundStyle(.secondary)
                    .padding(.horizontal, 7)
                    .frame(height: 22)
                    .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
            }
            .padding(.horizontal, 10)
            .frame(height: 31)
            .background(StudioLook.bar)

            if isOpen {
                Divider().opacity(0.6)
                ZStack {
                    if tab == .states {
                        StateMachineView(studio: studio)
                    }
                    if tab == .motion {
                        MotionView(store: store, studio: studio)
                    }
                    if tab == .library || libraryMounted {
                        LibraryView(store: store, library: gallery)
                            .opacity(tab == .library ? 1 : 0)
                            .allowsHitTesting(tab == .library)
                            .accessibilityHidden(tab != .library)
                    }
                }
                .frame(maxWidth: .infinity, maxHeight: .infinity)
            }
        }
        .frame(maxWidth: .infinity, alignment: .top)
        .background(StudioLook.panel)
        .onAppear { if isOpen, tab == .library { libraryMounted = true } }
        .onChange(of: rawTab) { if isOpen, tab == .library { libraryMounted = true } }
        .onChange(of: isOpen) { _, open in if open, tab == .library { libraryMounted = true } }
    }

    private func badgeCount(_ t: Tab) -> Int? {
        switch t {
        case .states: return stateCount > 0 ? stateCount : nil
        case .motion: return activeTrackCount > 0 ? activeTrackCount : nil
        case .library: return nil
        }
    }
}

// MARK: 资产库

/// “我的主题”是自己存的，“主题包”是下载和导入的，不分静态、动态还是带 3D。
/// “我的主题”点开后改的就是它，自动保存；主题包只读，改动放在临时画布，另存才成为一张卡片
private struct LibraryView: View {
    @ObservedObject var store: SettingsStore
    @ObservedObject var library: ThemeLibraryStore
    @State private var saving = false
    @State private var task: ThemeTask?

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 10) {
                HStack {
                    Text("我的主题").font(.headline)
                    Spacer()
                    Button("另存为我的主题…") { saving = true }.controlSize(.small)
                }
                cards(.custom)
                Divider()
                HStack(alignment: .firstTextBaseline) {
                    Text("主题包").font(.headline)
                    Text("主题包为只读，修改仅作用于临时画布。").font(.caption).foregroundStyle(.secondary)
                }
                cards(.imported)
            }
            .padding(12)
        }
        .disabled(library.busy || store.skinBusy || store.themeBusy)
        .task(id: library.items.map(\.id) + [library.scratch.map { "\($0.meta.updatedAt)" } ?? ""]) {
            await library.prepareCards(library.items + (library.scratch.map { [$0] } ?? []))
        }
        .saveThemeSheet($saving, library, store)
        .themeTasks($task, library, store)
    }

    @ViewBuilder
    private func cards(_ filter: GalleryFilter) -> some View {
        let items = library.filteredItems(for: filter)
        if items.isEmpty, filter != .custom {
            Text("可从方寸画廊下载主题包，或导入本地 ZIP 主题包。").font(.callout).foregroundStyle(.secondary)
        } else {
            LazyVGrid(columns: [GridItem(.adaptive(minimum: 180), spacing: 8)], spacing: 8) {
                if filter == .custom { if let scratch = library.scratch { card(scratch) } else { emptyScratch } }
                ForEach(items) { card($0) }
            }
        }
    }

    private var emptyScratch: some View {
        VStack(spacing: 5) {
            Text("修改主题包后，临时画布将在此处显示。").font(.caption).foregroundStyle(.secondary)
                .frame(maxWidth: .infinity).frame(height: 72)
                .background(RoundedRectangle(cornerRadius: 6).strokeBorder(.separator, style: StrokeStyle(lineWidth: 1, dash: [4, 3])))
            Text("临时画布").font(.callout).foregroundStyle(.secondary)
        }
        .padding(6)
        .accessibilityElement(children: .combine)
    }

    private func card(_ item: GalleryThemeItem) -> some View {
        let media = library.previewCache[item.id] ?? GalleryPreviewMedia(), active = library.activeThemeId == item.id
        return Button { library.apply(item, to: store) } label: {
            VStack(spacing: 5) {
                CandidateThumbnail(settings: item.settings, background: media.background, widget: media.widget,
                                   frame: media.frame, userDataDir: item.folderURL)
                    .id(item.meta.updatedAt)
                    .frame(height: 72)
                    .background(SyzygyTheme.previewWell, in: RoundedRectangle(cornerRadius: 6))
                    .clipShape(RoundedRectangle(cornerRadius: 6))
                Text(item.meta.name).font(.callout).lineLimit(1)
            }
            .padding(6)
            .background(Color.primary.opacity(0.04), in: RoundedRectangle(cornerRadius: 9))
            .overlay(RoundedRectangle(cornerRadius: 9).strokeBorder(active ? AnyShapeStyle(.tint) : AnyShapeStyle(.separator), lineWidth: active ? 1.5 : 0.5))
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .contextMenu {
            if item.id == ThemeLibraryStore.scratchID {
                if active { Button("另存为我的主题…") { saving = true } }
            } else if item.meta.source == .custom {
                if active {
                    Button("恢复到打开时的状态") { library.revert(item) }.disabled(!library.canRevert(item))
                } else {
                    Button("以当前样式更新主题…") { task = .update(item) }
                }
                Button("重命名…") { task = .rename(item) }
            }
            Button("导出…") { library.export(item) }
            if item.id != ThemeLibraryStore.scratchID {
                Divider()
                Button("删除…", role: .destructive) { task = .delete(item) }
            }
        }
        .accessibilityLabel(item.meta.name)
        .accessibilityAddTraits(active ? .isSelected : [])
    }
}

// MARK: 动画总览

private struct MotionView: View {
    @ObservedObject var store: SettingsStore
    let studio: SceneStudio

    var body: some View { content.frame(maxWidth: .infinity, maxHeight: .infinity) }

    @ViewBuilder
    private var content: some View {
        let tracks = studio.tracks, moves = studio.sceneMoves
        if tracks.isEmpty, !moves {
            ContentUnavailableView {
                Label("当前外观无动画", systemImage: "play.circle")
            } description: {
                Text("可切换到带动画的主题，或添加光环、3D 模型。")
            }
        } else {
            ScrollView {
                VStack(alignment: .leading, spacing: 8) {
                    if moves { transport }
                    if !tracks.isEmpty {
                        HStack {
                            Text("动画轨道").font(.headline)
                            Spacer()
                            Text("播放中：\(tracks.filter { $0.speed != 0 }.count) / \(tracks.count) 条")
                                .font(.caption)
                                .foregroundStyle(.secondary)
                        }
                        ForEach(tracks) { track in
                            TrackRow(track: track, selected: studio.selected == track.target,
                                     select: { studio.select(track.target) }, set: { studio.setSpeed(track.id, $0) })
                        }
                    }
                }
                .padding(12)
            }
        }
    }

    private var transport: some View {
        HStack(spacing: 10) {
            Button { studio.togglePlay() } label: {
                Label(studio.playing ? "暂停" : "播放", systemImage: studio.playing ? "pause.fill" : "play.fill")
                    .frame(minWidth: 52)
            }
            .buttonStyle(.borderedProminent)
            Slider(value: Binding(get: { studio.speedPercent }, set: { studio.speedPercent = ($0 / 5).rounded() * 5 }), in: 0...200)
                .accessibilityLabel("播放速度")
            NumericField(title: String(localized: "播放速度"), value: studio.speedPercent, range: 0...200, step: 5) { studio.speedPercent = $0 }
            Text("%").foregroundStyle(.secondary)
            ForEach([0.5, 1, 1.5, 2], id: \.self) { k in
                Button("\(k.formatted())×") { studio.speedPercent = k * 100 }.buttonStyle(.borderless)
            }
        }
        .controlSize(.small)
        .disabled(store.skinBusy || store.themeBusy)
        .padding(9)
        .background(Color.primary.opacity(0.04), in: RoundedRectangle(cornerRadius: 8))
    }
}

private struct TrackRow: View {
    let track: MotionTrack
    let selected: Bool
    let select: () -> Void
    let set: (Double) -> Void

    var body: some View {
        HStack(spacing: 8) {
            Button(action: select) {
                HStack(spacing: 7) {
                    Image(systemName: track.symbol).foregroundStyle(track.speed != 0 ? AnyShapeStyle(.tint) : AnyShapeStyle(.secondary)).frame(width: 18)
                    VStack(alignment: .leading, spacing: 0) {
                        Text(track.name).lineLimit(1)
                        Text(track.subtitle).font(.caption2).foregroundStyle(.secondary).lineLimit(1)
                    }
                    Spacer(minLength: 0)
                }
                .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .frame(width: 128)
            Group {
                Slider(value: Binding(get: { track.speed }, set: {
                    let v = (($0 / track.step).rounded() * track.step).clamped(to: track.range)
                    if v != track.speed { set(v) }
                }), in: track.range)
                .accessibilityLabel(track.name)
                NumericField(title: track.name, value: track.speed, range: track.range, step: 1, commit: set)
                Text(track.unit).font(.caption).foregroundStyle(.secondary).frame(width: 26, alignment: .leading)
                if track.canReverse {
                    Button { set(-track.speed) } label: { Label("反向", systemImage: "arrow.left.arrow.right").labelStyle(.iconOnly) }
                        .disabled(track.speed == 0)
                        .help("反向")
                }
                Button { set(0) } label: { Label("停止", systemImage: "stop.fill").labelStyle(.iconOnly) }
                    .disabled(track.speed == 0)
                    .help("停止")
            }
            .buttonStyle(.borderless)
            .disabled(!track.canEdit)
        }
        .controlSize(.small)
        .padding(.horizontal, 8)
        .padding(.vertical, 5)
        .background(Color.primary.opacity(selected ? 0.09 : 0.04), in: RoundedRectangle(cornerRadius: 8))
    }
}
