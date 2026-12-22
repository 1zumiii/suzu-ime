import SwiftUI
import UniformTypeIdentifiers

/// 画布下面的面板：场景结构、资源库、动画
struct StudioPanel: View {
    enum Tab: String, CaseIterable {
        case structure, library, motion
        var title: LocalizedStringKey {
            switch self { case .structure: "场景结构"; case .library: "资源库"; case .motion: "动画" }
        }
    }

    @ObservedObject var store: SettingsStore
    let studio: SceneStudio
    var gallery: ThemeLibraryStore? = nil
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
                    LibraryView(store: store, studio: studio, gallery: gallery)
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
            Button("小挂件…") { decorate(.widget, store.importWidget) }
            Button("边缘装饰…") { decorate(.frame, store.importFrame) }
        } label: {
            Label("添加元素", systemImage: "plus")
        }
        .fixedSize()
        .disabled(store.skinBusy || store.themeBusy)
        .help("添加灯光、光环、模型或装饰")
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

// MARK: 场景结构

private struct StructureList: View {
    @ObservedObject var store: SettingsStore
    let studio: SceneStudio

    var body: some View {
        ScrollViewReader { reader in
            List(selection: Binding(get: { studio.selected as CanvasTarget? }, set: { if let t = $0 { studio.select(t) } })) {
                ForEach(studio.structure) { row($0).tag($0.target).listRowSeparator(.hidden) }
            }
            .listStyle(.inset)
            .scrollContentBackground(.hidden)
            .environment(\.defaultMinListRowHeight, 26)
            .onChange(of: studio.selected) { reader.scrollTo(studio.selected) }
        }
        .onDeleteCommand { studio.deletePart() }
    }

    private func row(_ item: StructureItem) -> some View {
        HStack(spacing: 8) {
            Image(systemName: item.symbol)
                .foregroundStyle(.secondary)
                .frame(width: 18)
            Text(item.name)
                .fontWeight(item.isGroup ? .semibold : .regular)
                .opacity(item.shown == false ? 0.45 : 1)
                .lineLimit(1)
            Text(item.detail)
                .font(.caption)
                .foregroundStyle(.tertiary)
                .lineLimit(1)
            Spacer(minLength: 4)
            if item.target == .scene, studio.hasParts {
                iconButton(studio.sceneExpanded ? "收起部件" : "展开部件", studio.sceneExpanded ? "chevron.down" : "chevron.right") {
                    studio.sceneExpanded.toggle()
                }
            }
            if let shown = item.shown {
                iconButton(shown ? "隐藏" : "显示", shown ? "eye" : "eye.slash") { studio.setShown(item.target, !shown) }
                    .disabled(item.target.part != nil && !studio.editable)
            }
        }
        .padding(.leading, item.isGroup ? 0 : 14)
        .contextMenu {
            if let p = item.target.part {
                Button("复制") { studio.select(.part(p)); studio.duplicatePart() }
                Button("删除", role: .destructive) { studio.select(.part(p)); studio.deletePart() }
            }
        }
    }

    private func iconButton(_ title: LocalizedStringKey, _ symbol: String, _ action: @escaping () -> Void) -> some View {
        Button(action: action) { Label(title, systemImage: symbol).labelStyle(.iconOnly).frame(width: 20) }
            .buttonStyle(.borderless)
            .help(Text(title))
    }
}

// MARK: 资源库

private struct LibraryView: View {
    @ObservedObject var store: SettingsStore
    let studio: SceneStudio
    var gallery: ThemeLibraryStore?

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 10) {
                HStack {
                    Text("场景主题").font(.headline)
                    Spacer()
                    Button { studio.newScene() } label: { Label("新建空白场景", systemImage: "plus") }
                        .controlSize(.small)
                        .help("从普通样式的候选框开始搭")
                }
                LazyVGrid(columns: [GridItem(.adaptive(minimum: 150, maximum: 220), spacing: 8)], spacing: 8) {
                    card("", String(localized: "无"), look(nil))
                    ForEach(studio.themes) { card($0.id, $0.name, look($0)) }
                }
                if let gallery {
                    GalleryPackagesSection(store: store, library: gallery)
                }
                Divider()
                Text(studio.ownsColors ? "配色预设（会取消场景）" : "配色预设").font(.headline)
                HStack(spacing: 8) {
                    Button("Suzu 默认") { studio.applyPreset(.suzuDefault) }
                    Button("微信键盘") { studio.applyPreset(.wechatDefault) }
                    Button("浅色极简") { studio.applyPreset(.lightMinimal) }
                    Button("深色极简") { studio.applyPreset(.darkMinimal) }
                }
            }
            .padding(12)
        }
        .disabled(store.skinBusy || store.themeBusy)
    }

    /// 缩略图只跟场景和配色有关，调其他设置时不必重画
    private func look(_ theme: SceneThemeInfo?) -> AppearanceSettings {
        var s = AppearanceSettings.suzuDefault
        s.sceneTheme = theme?.id ?? ""
        if theme == nil || theme?.followsUserColors == true {
            let a = store.appearance
            for k in [\AppearanceSettings.panelBackgroundHex, \.highlightBackgroundHex, \.textColorHex, \.highlightTextColorHex,
                      \.labelColorHex, \.commentColorHex] as [WritableKeyPath<AppearanceSettings, String>] { s[keyPath: k] = a[keyPath: k] }
        }
        return s
    }

    private func card(_ id: String, _ name: String, _ look: AppearanceSettings) -> some View {
        let selected = store.appearance.sceneTheme == id
        return Button { studio.selectScene(id) } label: {
            VStack(spacing: 5) {
                CandidateThumbnail(settings: look, userDataDir: store.userDataDir, draft: selected ? studio.draft : nil)
                    .frame(height: 62)
                    .background(SyzygyTheme.previewWell, in: RoundedRectangle(cornerRadius: 6))
                    .clipShape(RoundedRectangle(cornerRadius: 6))
                Text(name).font(.callout).lineLimit(1)
            }
            .padding(6)
            .background(Color.primary.opacity(0.04), in: RoundedRectangle(cornerRadius: 9))
            .overlay {
                RoundedRectangle(cornerRadius: 9)
                    .strokeBorder(selected ? AnyShapeStyle(.tint) : AnyShapeStyle(.separator), lineWidth: selected ? 2 : 0.5)
            }
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityLabel(name)
        .accessibilityAddTraits(selected ? .isSelected : [])
    }
}

/// 资源库里展示已安装的方寸画廊外观包，点击直接套用
private struct GalleryPackagesSection: View {
    @ObservedObject var store: SettingsStore
    @ObservedObject var library: ThemeLibraryStore

    var body: some View {
        if !library.items.isEmpty {
            Divider()
            Text("外观包").font(.headline)
            LazyVGrid(columns: [GridItem(.adaptive(minimum: 150, maximum: 220), spacing: 8)], spacing: 8) {
                ForEach(library.items) { item in
                    let selected = library.activeThemeId == item.id
                    let media = library.previewCache[item.id] ?? GalleryPreviewMedia()
                    Button { library.apply(item, to: store) } label: {
                        VStack(spacing: 5) {
                            CandidateThumbnail(settings: item.settings, background: media.background, widget: media.widget,
                                               frame: media.frame, userDataDir: item.folderURL)
                                .frame(height: 62)
                                .background(SyzygyTheme.previewWell, in: RoundedRectangle(cornerRadius: 6))
                                .clipShape(RoundedRectangle(cornerRadius: 6))
                            Text(item.meta.name).font(.callout).lineLimit(1)
                        }
                        .padding(6)
                        .background(Color.primary.opacity(0.04), in: RoundedRectangle(cornerRadius: 9))
                        .overlay {
                            RoundedRectangle(cornerRadius: 9)
                                .strokeBorder(selected ? AnyShapeStyle(.tint) : AnyShapeStyle(.separator), lineWidth: selected ? 2 : 0.5)
                        }
                        .contentShape(Rectangle())
                    }
                    .buttonStyle(.plain)
                    .accessibilityLabel(item.meta.name)
                    .accessibilityAddTraits(selected ? .isSelected : [])
                }
            }
            .task(id: library.items.map(\.id)) {
                await library.prepareCards(library.items)
            }
        }
    }
}

// MARK: 动画

private struct MotionView: View {
    @ObservedObject var store: SettingsStore
    let studio: SceneStudio

    var body: some View {
        let tracks = studio.tracks, moves = studio.sceneMoves
        if tracks.isEmpty, !moves {
            ContentUnavailableView {
                Label("当前外观没有动态效果", systemImage: "play.circle")
            } description: {
                Text("可以在资源库里选一个会动的场景，或添加 3D 模型、光环、背景图片。")
            }
        } else {
            ScrollView {
                VStack(alignment: .leading, spacing: 8) {
                    if moves { transport }
                    if !tracks.isEmpty {
                        HStack {
                            Text("动态轨道").font(.headline)
                            Spacer()
                            Text("\(tracks.filter { $0.speed != 0 }.count) 条在动，共 \(tracks.count) 条")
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
                .accessibilityLabel("场景动画倍速")
            NumericField(title: String(localized: "场景动画倍速"), value: studio.speedPercent, range: 0...200, step: 5) { studio.speedPercent = $0 }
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
            .help("在画布中选中这个元素")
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
