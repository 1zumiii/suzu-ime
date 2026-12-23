import SwiftUI
import UniformTypeIdentifiers

/// 画布下面的面板：图层、资源库、动画
struct StudioPanel: View {
    enum Tab: String, CaseIterable {
        case structure, library, motion
        var title: LocalizedStringKey {
            switch self { case .structure: "图层"; case .library: "资源库"; case .motion: "动画" }
        }
    }

    @ObservedObject var store: SettingsStore
    let studio: SceneStudio
    let gallery: ThemeLibraryStore
    @AppStorage("studio.tab") private var tab = Tab.structure
    @State private var libraryMounted = false

    var body: some View {
        VStack(spacing: 0) {
            HStack {
                Picker("面板", selection: $tab) {
                    ForEach(Tab.allCases, id: \.self) { Text($0.title).tag($0) }
                }
                .pickerStyle(.segmented)
                .labelsHidden()
                .fixedSize()
                Spacer(minLength: 8)
                AddMenu(store: store, studio: studio)
            }
            .controlSize(.small)
            .padding(.horizontal, 12)
            .padding(.vertical, 7)
            Divider()
            ZStack {
                if tab == .structure {
                    StructureList(store: store, studio: studio)
                }
                if tab == .library || libraryMounted {
                    LibraryView(store: store, library: gallery)
                        .opacity(tab == .library ? 1 : 0)
                        .allowsHitTesting(tab == .library)
                        .accessibilityHidden(tab != .library)
                }
                if tab == .motion {
                    MotionView(store: store, studio: studio)
                }
            }
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .top)
        .onAppear { if tab == .library { libraryMounted = true } }
        .onChange(of: tab) { if tab == .library { libraryMounted = true } }
    }
}

private struct AddMenu: View {
    @ObservedObject var store: SettingsStore
    let studio: SceneStudio

    var body: some View {
        Menu {
            Button("灯光") { studio.addPart(.light) }
            Button("光环") { studio.addPart(.ring) }
            Button("光晕") { studio.addPart(.halo) }
            Menu("3D 模型") {
                Button("金色晶体") { studio.addModel(file: "crystal.glb", name: String(localized: "金色晶体")) }
                Button("紫色宝石") { studio.addModel(file: "faceted_gem.glb", name: String(localized: "紫色宝石")) }
                Divider()
                Button("导入 .glb…", action: importModel)
            }
            Divider()
            Button("背景图片…") { decorate(.background, store.importBackground) }
            Button("挂件…") { decorate(.widget, store.importWidget) }
            Button("边框贴图…") { decorate(.frame, store.importFrame) }
        } label: {
            Label("添加图层", systemImage: "plus")
        }
        .fixedSize()
        .disabled(store.skinBusy || store.themeBusy)
    }

    private func decorate(_ target: CanvasTarget, _ use: @escaping (URL) -> Void) {
        studio.select(target)
        store.chooseSkinImage { url in
            if !store.appearance.decorationsEnabled { studio.setShown(.decor, true) }
            use(url)
        }
    }

    private func importModel() {
        let panel = NSOpenPanel()
        panel.allowedContentTypes = [UTType(filenameExtension: "glb") ?? .data]
        panel.message = String(localized: "选择 .glb 模型，最大 8 MB")
        panel.begin { response in
            guard response == .OK, let url = panel.url else { return }
            Task { await studio.importModel(url) }
        }
    }
}

// MARK: 图层

/// 左栏是候选框、场景、装饰，右栏是选中那一组的子元素。选中子元素时，它所在的组仍然亮着
private struct StructureList: View {
    @ObservedObject var store: SettingsStore
    let studio: SceneStudio

    var body: some View {
        let groups = studio.structureGroups
        let group = groups.first { $0.contains(studio.selected) } ?? groups[0]
        HStack(spacing: 0) {
            ScrollView {
                VStack(spacing: 2) { ForEach(groups) { groupRow($0.head, lit: $0.id == group.id) } }
                    .padding(8)
            }
            .frame(width: 150)
            Divider()
            if group.items.isEmpty {
                Text("可以添加灯光、光环或 3D 模型。")
                    .font(.callout)
                    .foregroundStyle(.secondary)
                    .padding()
                    .frame(maxWidth: .infinity, maxHeight: .infinity)
            } else {
                children(group).id(group.id)     // 换了组就从头显示
            }
        }
        .onDeleteCommand { studio.deletePart() }
    }

    /// 组用按钮而不用 List：选着子元素时组已经亮着，再点它要能回到组本身，List 不报告对已选中行的点击
    private func groupRow(_ item: StructureItem, lit: Bool) -> some View {
        HStack(spacing: 8) {
            Button { studio.select(item.target) } label: {
                title(item).frame(maxWidth: .infinity, minHeight: 26, alignment: .leading).contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .accessibilityAddTraits(lit ? .isSelected : [])
            eye(item)
        }
        .padding(.horizontal, 8)
        .background(lit ? Color(nsColor: .unemphasizedSelectedContentBackgroundColor) : .clear, in: RoundedRectangle(cornerRadius: 6))
        .contextMenu { LayerMenuItems(actions: studio.layerActions(item.target)) }
    }

    private func children(_ group: StructureGroup) -> some View {
        ScrollViewReader { reader in
            List(selection: Binding(get: { studio.selected as CanvasTarget? }, set: { t in
                if let t, group.contains(t) { studio.select(t) }
            })) {
                ForEach(group.items) { item in
                    HStack(spacing: 8) {
                        title(item)
                        Spacer(minLength: 4)
                        eye(item)
                    }
                    .contentShape(Rectangle())
                    .contextMenu { LayerMenuItems(actions: item.isDivider ? [] : studio.layerActions(item.target)) }
                    .tag(item.target)
                    .listRowSeparator(.hidden)
                    .selectionDisabled(item.isDivider)
                    .moveDisabled(!item.canDrag || !studio.editable)
                    .foregroundStyle(item.isDivider ? .secondary : .primary)
                }
                .onMove { from, to in
                    if let i = from.first { studio.dropLayer(group.items, from: i, to: to) }
                }
            }
            .listStyle(.inset)
            .scrollContentBackground(.hidden)
            .environment(\.defaultMinListRowHeight, 26)
            .onAppear { reader.scrollTo(studio.selected) }
            .onChange(of: studio.selected) { reader.scrollTo(studio.selected) }
        }
    }

    private func title(_ item: StructureItem) -> some View {
        HStack(spacing: 8) {
            Image(systemName: item.symbol)
                .foregroundStyle(.secondary)
                .frame(width: 18)
            Text(item.name)
                .fontWeight(item.isGroup ? .semibold : .regular)
                .opacity(item.shown == false ? 0.45 : 1)
                .lineLimit(1)
                .layoutPriority(1)
            Text(item.detail)
                .font(.caption)
                .foregroundStyle(.tertiary)
                .lineLimit(1)
        }
    }

    @ViewBuilder
    private func eye(_ item: StructureItem) -> some View {
        if let shown = item.shown {
            Button { studio.setShown(item.target, !shown) } label: {
                Label(shown ? "隐藏" : "显示", systemImage: shown ? "eye" : "eye.slash").labelStyle(.iconOnly).frame(width: 20)
            }
            .buttonStyle(.borderless)
            .help(shown ? "隐藏" : "显示")
            .disabled(item.target.part != nil && !studio.editable)
        }
    }
}

private struct LayerMenuItems: View {
    let actions: [LayerAction]

    var body: some View {
        ForEach(actions) { a in
            if a.section { Divider() }
            Button(role: a.destructive ? .destructive : nil) { a.run() } label: { Label(a.title, systemImage: a.symbol) }
                .disabled(!a.enabled)
        }
    }
}

// MARK: 资源库

/// “我的主题”是自己存的，“主题包”是下载和导入的，不分静态、动态还是带 3D。
/// 点一个就把它整套复制到画布上，之后改的是画布，和这个主题无关，所以不标哪个选中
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
                    Button("保存当前主题…") { saving = true }.controlSize(.small)
                }
                cards(.custom, empty: "调好样式后保存，就会出现在这里。")
                Divider()
                Text("主题包").font(.headline)
                cards(.imported, empty: "可以从方寸画廊下载，或导入 ZIP 主题包。")
            }
            .padding(12)
        }
        .disabled(library.busy || store.skinBusy || store.themeBusy)
        .task(id: library.items.map(\.id)) { await library.prepareCards(library.items) }
        .saveThemeSheet($saving, library, store)
        .themeTasks($task, library, store)
    }

    /// 每行放得下几张就放几张，平分整行
    @ViewBuilder
    private func cards(_ filter: GalleryFilter, empty: LocalizedStringKey) -> some View {
        let items = library.filteredItems(for: filter)
        if items.isEmpty {
            Text(empty).font(.callout).foregroundStyle(.secondary)
        } else {
            LazyVGrid(columns: [GridItem(.adaptive(minimum: 180), spacing: 8)], spacing: 8) { ForEach(items) { card($0) } }
        }
    }

    private func card(_ item: GalleryThemeItem) -> some View {
        let media = library.previewCache[item.id] ?? GalleryPreviewMedia()
        return Button { library.apply(item, to: store) } label: {
            VStack(spacing: 5) {
                CandidateThumbnail(settings: item.settings, background: media.background, widget: media.widget,
                                   frame: media.frame, userDataDir: item.folderURL)
                    .frame(height: 72)
                    .background(SyzygyTheme.previewWell, in: RoundedRectangle(cornerRadius: 6))
                    .clipShape(RoundedRectangle(cornerRadius: 6))
                Text(item.meta.name).font(.callout).lineLimit(1)
            }
            .padding(6)
            .background(Color.primary.opacity(0.04), in: RoundedRectangle(cornerRadius: 9))
            .overlay(RoundedRectangle(cornerRadius: 9).strokeBorder(.separator, lineWidth: 0.5))
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .contextMenu {
            // 自己存的可以更新和改名，主题包只能导出和删除
            if item.meta.source == .custom {
                Button("用当前样式更新…") { task = .update(item) }
                Button("重命名…") { task = .rename(item) }
            }
            Button("导出…") { library.export(item) }
            Divider()
            Button("删除…", role: .destructive) { task = .delete(item) }
        }
        .accessibilityLabel(item.meta.name)
    }
}

// MARK: 动画

private struct MotionView: View {
    @ObservedObject var store: SettingsStore
    let studio: SceneStudio
    @State private var followsSystem = false

    var body: some View {
        VStack(spacing: 0) {
            content.frame(maxWidth: .infinity, maxHeight: .infinity)
            Divider()
            followToggle
        }
    }

    /// 不属于外观，换主题时不变
    private var followToggle: some View {
        Toggle(isOn: Binding(get: { followsSystem }, set: { on in
            do { try CalmMotion.setFollowsSystem(on, in: store.userDataDir) } catch {
                store.notice(String(localized: "保存失败：\(error.localizedDescription)"), .error)
            }
            followsSystem = CalmMotion.followsSystem(in: store.userDataDir)
        })) {
            Text("跟随系统减少动画")
            Text("系统打开低电量模式或“减弱动态效果”时，候选窗只显示静止画面。这里的预览不受影响。")
                .font(.caption)
                .foregroundStyle(.secondary)
        }
        .toggleStyle(.switch)
        .controlSize(.small)
        .frame(maxWidth: .infinity, alignment: .leading)
        .padding(.horizontal, 12)
        .padding(.vertical, 8)
        .onAppear { followsSystem = CalmMotion.followsSystem(in: store.userDataDir) }
    }

    @ViewBuilder
    private var content: some View {
        let tracks = studio.tracks, moves = studio.sceneMoves
        if tracks.isEmpty, !moves {
            ContentUnavailableView {
                Label("当前外观没有动画", systemImage: "play.circle")
            } description: {
                Text("可以换带动画的场景主题，或添加光环、3D 模型。")
            }
        } else {
            ScrollView {
                VStack(alignment: .leading, spacing: 8) {
                    if moves { transport }
                    if !tracks.isEmpty {
                        HStack {
                            Text("动画轨道").font(.headline)
                            Spacer()
                            Text("\(tracks.filter { $0.speed != 0 }.count) / \(tracks.count) 条播放中")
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

    /// 整个场景的播放、暂停和倍速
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
