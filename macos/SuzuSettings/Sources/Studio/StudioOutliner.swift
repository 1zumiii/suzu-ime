import SwiftUI
import UniformTypeIdentifiers

/// 左侧通高「场景大纲」：按“环境与后期 / 场景实体（含 Z=0 分界线）/ 候选框实体”分层展示，支持拖拽改前后与搜索筛选
struct StudioOutliner: View {
    @ObservedObject var store: SettingsStore
    let studio: SceneStudio

    @State private var query = ""
    @State private var collapsed: Set<CanvasTarget> = [.decor]
    @State private var hovered: CanvasTarget?
    @FocusState private var focused: Bool

    private var cleanQuery: String { query.trimmingCharacters(in: .whitespacesAndNewlines).lowercased() }

    private func matches(_ item: StructureItem) -> Bool {
        guard !cleanQuery.isEmpty else { return true }
        return item.name.lowercased().contains(cleanQuery) || item.detail.lowercased().contains(cleanQuery)
    }

    var body: some View {
        let groups = studio.structureGroups
        let sceneGroup = groups.first { $0.id == .scene }
        let uiGroups = groups.filter { $0.id != .scene }
        let entityCount = studio.scene?.parts.count ?? 0

        VStack(spacing: 0) {
            HStack(spacing: 6) {
                Text("场景大纲")
                    .font(.system(size: 12, weight: .semibold))
                    .foregroundStyle(.secondary)
                Spacer()
                StudioAddEntityMenu(store: store, studio: studio)
            }
            .padding(.horizontal, 10)
            .frame(height: 36)
            Divider().opacity(0.6)

            HStack(spacing: 6) {
                Image(systemName: "magnifyingglass")
                    .font(.system(size: 11))
                    .foregroundStyle(.tertiary)
                TextField("搜索图层…", text: $query)
                    .textFieldStyle(.plain)
                    .font(.system(size: 11.5))
                if !query.isEmpty {
                    Button { query = "" } label: {
                        Image(systemName: "xmark.circle.fill")
                            .font(.system(size: 11))
                            .foregroundStyle(.tertiary)
                    }
                    .buttonStyle(.plain)
                }
            }
            .padding(.horizontal, 8)
            .frame(height: 25)
            .studioField()
            .padding(.horizontal, 8)
            .padding(.vertical, 7)

            ScrollViewReader { reader in
                List {
                    // 1. 环境与后期
                    if let sceneGroup, matches(sceneGroup.head) || !cleanQuery.isEmpty {
                        if matches(sceneGroup.head) {
                            sectionHeader(String(localized: "环境与后期"), trailing: String(localized: "全局"))
                            rowView(sceneGroup.head, badge: studio.sceneActive ? String(localized: "场景") : String(localized: "未启用"), tint: .orange)
                                .id(sceneGroup.head.target)
                        }
                    }

                    // 2. 场景实体（保留 Z=0 候选框分界线并支持原生拖拽改前后）
                    if let sceneGroup {
                        let visibleSceneItems = cleanQuery.isEmpty ? sceneGroup.items : sceneGroup.items.filter { !$0.isDivider && matches($0) }
                        if !visibleSceneItems.isEmpty || cleanQuery.isEmpty {
                            sectionHeader(String(localized: "场景部件"), trailing: String(localized: "前后顺序"))
                            if visibleSceneItems.isEmpty {
                                Text("点击右上角「+ 添加」加入灯光、光环、贴图或 3D 模型。")
                                    .font(.caption)
                                    .foregroundStyle(.tertiary)
                                    .padding(.horizontal, 10)
                                    .padding(.vertical, 6)
                                    .listRowSeparator(.hidden)
                                    .listRowBackground(Color.clear)
                                    .listRowInsets(EdgeInsets(top: 1, leading: 6, bottom: 1, trailing: 6))
                            } else {
                                ForEach(visibleSceneItems) { item in
                                    if item.isDivider {
                                        zPlaneDivider(item.name)
                                            .listRowSeparator(.hidden)
                                            .listRowBackground(Color.clear)
                                            .listRowInsets(EdgeInsets(top: 3, leading: 8, bottom: 3, trailing: 8))
                                            .moveDisabled(true)
                                    } else {
                                        rowView(item, badge: partBadge(item.target), tint: partTint(item.target))
                                            .id(item.target)
                                            .moveDisabled(!cleanQuery.isEmpty || !item.canDrag || !studio.editable)
                                    }
                                }
                                .onMove { from, to in
                                    guard cleanQuery.isEmpty, let i = from.first else { return }
                                    studio.dropLayer(sceneGroup.items, from: i, to: to)
                                }
                            }
                        }
                    }

                    // 3. 候选框实体（可折叠树）
                    let anyUIMatch = uiGroups.contains { matches($0.head) || $0.items.contains(where: matches) }
                    if anyUIMatch {
                        sectionHeader(String(localized: "候选框元素"), trailing: nil)
                        ForEach(uiGroups) { group in
                            let headMatch = matches(group.head)
                            let kids = cleanQuery.isEmpty ? group.items : group.items.filter(matches)
                            if headMatch || !kids.isEmpty {
                                let isExpanded = !cleanQuery.isEmpty || !collapsed.contains(group.id)
                                groupHeadRow(group.head, expanded: isExpanded, hasKids: !group.items.isEmpty) {
                                    if collapsed.contains(group.id) { collapsed.remove(group.id) } else { collapsed.insert(group.id) }
                                }
                                .id(group.head.target)
                                if isExpanded {
                                    ForEach(kids) { kid in
                                        rowView(kid, indent: 34, badge: uiBadge(kid.target), tint: nil)
                                            .id(kid.target)
                                    }
                                }
                            }
                        }
                    }
                }
                .listStyle(.plain)
                .scrollContentBackground(.hidden)
                .environment(\.defaultMinListRowHeight, 26)
                .onChange(of: studio.selected) { _, next in
                    // 在画布上选中收起来的图层时展开所在的组。选中组名本身不算，不然收不起来
                    if let g = uiGroups.first(where: { $0.items.contains { $0.target == next } }) { collapsed.remove(g.id) }
                    withAnimation(.easeInOut(duration: 0.15)) { reader.scrollTo(next) }
                }
            }
            .focusable()
            .focused($focused)
            .focusEffectDisabled()
            .onDeleteCommand { studio.deletePart() }

            Divider().opacity(0.6)
            HStack {
                Text(studio.sceneActive ? "上下拖动可调整前后" : "添加部件后自动创建场景")
                    .font(.system(size: 10.5))
                    .foregroundStyle(.tertiary)
                    .lineLimit(1)
                Spacer(minLength: 4)
                if entityCount > 0 {
                    Text("\(entityCount) 个部件")
                        .font(.system(size: 10.5).monospacedDigit())
                        .foregroundStyle(.tertiary)
                }
            }
            .padding(.horizontal, 10)
            .frame(height: 28)
        }
        .background(StudioLook.panel)
    }

    private func sectionHeader(_ title: String, trailing: String?) -> some View {
        HStack {
            Text(title)
                .font(.system(size: 10.5, weight: .semibold))
                .foregroundStyle(.tertiary)
            Spacer()
            if let trailing {
                Text(trailing)
                    .font(.system(size: 10))
                    .foregroundStyle(.quaternary)
            }
        }
        .padding(.horizontal, 8)
        .padding(.top, 8)
        .padding(.bottom, 2)
        .listRowSeparator(.hidden)
        .listRowBackground(Color.clear)
        .listRowInsets(EdgeInsets(top: 0, leading: 6, bottom: 0, trailing: 6))
        .moveDisabled(true)
    }

    private func zPlaneDivider(_ name: String) -> some View {
        HStack(spacing: 6) {
            Rectangle().fill(SyzygyTheme.accent.opacity(0.4)).frame(height: 1)
            Text("\(name)")
                .font(.system(size: 10, weight: .medium))
                .foregroundStyle(SyzygyTheme.accent.opacity(0.85))
                .fixedSize()
            Rectangle().fill(SyzygyTheme.accent.opacity(0.4)).frame(height: 1)
        }
        .help("这条线上面的显示在候选框前面，下面的显示在候选框后面。")
    }

    private func groupHeadRow(_ item: StructureItem, expanded: Bool, hasKids: Bool, toggle: @escaping () -> Void) -> some View {
        let isSelected = studio.selected == item.target
        let isHovered = hovered == item.target
        return HStack(spacing: 5) {
            Button(action: toggle) {
                Image(systemName: "chevron.right")
                    .font(.system(size: 9, weight: .semibold))
                    .foregroundStyle(.tertiary)
                    .rotationEffect(.degrees(expanded ? 90 : 0))
                    .frame(width: 12, height: 18)
                    .opacity(hasKids ? 1 : 0)
                    .padding(.horizontal, 5)
                    .padding(.vertical, 4)
                    .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .padding(.horizontal, -5)
            .padding(.vertical, -4)
            .disabled(!hasKids)
            .help(expanded ? "收起" : "展开")
            .accessibilityLabel(expanded ? "收起" : "展开")
            rowContent(item, active: isSelected, badge: item.shown == false ? String(localized: "已隐藏") : nil, tint: nil, emphasized: isSelected || isHovered)
        }
        .padding(.horizontal, 7)
        .frame(minHeight: 26)
        .background(rowFill(selected: isSelected, hovered: isHovered), in: RoundedRectangle(cornerRadius: 6))
        .overlay(alignment: .leading) { selectionBar(isSelected) }
        .contentShape(Rectangle())
        .onTapGesture {
            if isSelected, hasKids { toggle() } else { studio.select(item.target) }
            focused = true
        }
        .onHover { over in hovered = over ? item.target : (hovered == item.target ? nil : hovered) }
        .contextMenu { OutlinerContextMenu(actions: studio.layerActions(item.target)) }
        .listRowSeparator(.hidden)
        .listRowBackground(Color.clear)
        .listRowInsets(EdgeInsets(top: 1, leading: 6, bottom: 1, trailing: 6))
        .moveDisabled(true)
    }

    private func rowView(_ item: StructureItem, indent: CGFloat = 0, badge: String?, tint: Color?) -> some View {
        let isSelected = studio.selected == item.target
        let isHovered = hovered == item.target
        return rowContent(item, active: isSelected, badge: badge, tint: tint, emphasized: isSelected || isHovered)
            .padding(.leading, indent + 7)
            .padding(.trailing, 7)
            .frame(minHeight: 26)
            .background(rowFill(selected: isSelected, hovered: isHovered), in: RoundedRectangle(cornerRadius: 6))
            .overlay(alignment: .leading) { selectionBar(isSelected) }
            .contentShape(Rectangle())
            .onTapGesture { studio.select(item.target); focused = true }
            .onHover { over in hovered = over ? item.target : (hovered == item.target ? nil : hovered) }
            .contextMenu { OutlinerContextMenu(actions: studio.layerActions(item.target)) }
            .listRowSeparator(.hidden)
            .listRowBackground(Color.clear)
            .listRowInsets(EdgeInsets(top: 1, leading: 6, bottom: 1, trailing: 6))
    }

    private func rowContent(_ item: StructureItem, active: Bool, badge: String?, tint: Color?, emphasized: Bool) -> some View {
        HStack(spacing: 6) {
            Image(systemName: item.symbol)
                .font(.system(size: 12))
                .foregroundStyle(active ? AnyShapeStyle(SyzygyTheme.accent) : tint.map { AnyShapeStyle($0) } ?? AnyShapeStyle(.secondary))
                .frame(width: 16)
            Text(item.name)
                .font(.system(size: 12, weight: active || item.isGroup ? .medium : .regular))
                .opacity(item.shown == false ? 0.5 : 1)
                .lineLimit(1)
                .layoutPriority(1)
            Spacer(minLength: 4)
            if let badge, !badge.isEmpty {
                Text(badge)
                    .font(.system(size: 10))
                    .foregroundStyle(active ? AnyShapeStyle(SyzygyTheme.accent) : AnyShapeStyle(.tertiary))
                    .padding(.horizontal, 5)
                    .padding(.vertical, 1)
                    .background(active ? SyzygyTheme.accent.opacity(0.18) : Color.primary.opacity(0.055), in: RoundedRectangle(cornerRadius: 4))
                    .lineLimit(1)
            }
            if let shown = item.shown {
                Button { studio.setShown(item.target, !shown) } label: {
                    Image(systemName: shown ? "eye" : "eye.slash")
                        .font(.system(size: 11))
                        .foregroundStyle(shown ? AnyShapeStyle(.secondary) : AnyShapeStyle(SyzygyTheme.accent))
                        .opacity(shown ? (emphasized ? 0.85 : 0.25) : 0.95)
                        .frame(width: 20, height: 20)
                        .contentShape(Rectangle())
                }
                .buttonStyle(.borderless)
                .help(shown ? "隐藏" : "显示")
                .disabled(item.target.part != nil && !studio.editable)
            }
        }
    }

    private func rowFill(selected: Bool, hovered: Bool) -> AnyShapeStyle {
        selected ? AnyShapeStyle(SyzygyTheme.accent.opacity(0.19)) : hovered ? AnyShapeStyle(Color.primary.opacity(0.05)) : AnyShapeStyle(.clear)
    }

    @ViewBuilder
    private func selectionBar(_ selected: Bool) -> some View {
        if selected {
            RoundedRectangle(cornerRadius: 1.5)
                .fill(SyzygyTheme.accent)
                .frame(width: 2.5, height: 15)
                .padding(.leading, 2)
        }
    }

    private func partTint(_ target: CanvasTarget) -> Color? {
        guard let kind = target.part?.kind else { return nil }
        switch kind {
        case .light: return Color(red: 0.96, green: 0.73, blue: 0.39)
        case .model: return SyzygyTheme.accent
        case .ring: return Color(red: 0.94, green: 0.75, blue: 0.44)
        case .halo: return Color(red: 0.78, green: 0.65, blue: 0.98)
        case .sprite: return Color(red: 0.35, green: 0.82, blue: 0.91)
        case .particles: return Color(red: 0.98, green: 0.62, blue: 0.72)
        }
    }

    private func partBadge(_ target: CanvasTarget) -> String? {
        guard let kind = target.part?.kind else { return nil }
        switch kind {
        case .light: return String(localized: "灯光")
        case .model: return "3D"
        case .ring: return String(localized: "光环")
        case .halo: return String(localized: "光晕")
        case .sprite: return String(localized: "贴图")
        case .particles: return String(localized: "粒子")
        }
    }

    private func uiBadge(_ target: CanvasTarget) -> String? {
        switch target {
        case .base, .frame:
            switch studio.borderInUse {
            case .line: return String(localized: "线条")
            case .solid: return String(localized: "实体")
            case .image: return String(localized: "贴图")
            case .none: return nil
            }
        default: return nil
        }
    }
}

/// 分组添加实体菜单，供场景大纲右上角使用
struct StudioAddEntityMenu: View {
    @ObservedObject var store: SettingsStore
    let studio: SceneStudio

    var body: some View {
        Menu {
            Section("光源与光效") {
                Button { studio.addPart(.light) } label: { Label("灯光", systemImage: "lightbulb") }
                Button { studio.addPart(.ring) } label: { Label("光环", systemImage: "circle.dashed") }
                Button { studio.addPart(.halo) } label: { Label("光晕", systemImage: "sun.haze") }
                Menu {
                    ForEach(ParticlePreset.allCases) { p in Button(p.title) { studio.addParticles(p) } }
                } label: { Label("粒子", systemImage: "sparkles") }
            }
            Section("3D 模型与贴图") {
                Menu {
                    Button("金色晶体") { studio.addModel(file: "crystal.glb", name: String(localized: "金色晶体")) }
                    Button("紫色宝石") { studio.addModel(file: "faceted_gem.glb", name: String(localized: "紫色宝石")) }
                    Divider()
                    Button("导入 .glb…", action: importModel)
                } label: { Label("3D 模型", systemImage: "cube") }
                Menu {
                    Button("像素星星") { studio.addPart(.sprite) }
                    Button("导入图片…") { AppearanceForm.pickSprite(studio, replacing: false) }
                } label: { Label("贴图", systemImage: "photo") }
            }
            Section("装饰图片") {
                Button("背景图片…") { decorate(.background, store.importBackground) }
                Button("挂件…") { decorate(.widget, store.importWidget) }
                Button("边框贴图…") { decorate(.frame, store.importFrame) }
            }
        } label: {
            Label("添加", systemImage: "plus")
                .font(.system(size: 11.5, weight: .medium))
                .padding(.horizontal, 8)
                .frame(height: 22)
                .background(SyzygyTheme.accent.opacity(0.18), in: RoundedRectangle(cornerRadius: 5))
                .overlay(RoundedRectangle(cornerRadius: 5).strokeBorder(SyzygyTheme.accent.opacity(0.42), lineWidth: 1))
                .foregroundStyle(SyzygyTheme.accent)
        }
        .menuStyle(.button)
        .buttonStyle(.plain)
        .menuIndicator(.hidden)
        .fixedSize()
        .disabled(store.skinBusy || store.themeBusy)
        .help("添加部件或装饰")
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
        panel.message = String(localized: "请选择大小不超过 8 MB 的 .glb 模型。")
        panel.begin { response in
            guard response == .OK, let url = panel.url else { return }
            Task { await studio.importModel(url) }
        }
    }
}

private struct OutlinerContextMenu: View {
    let actions: [LayerAction]
    var body: some View {
        ForEach(actions) { a in
            if a.section { Divider() }
            Button(role: a.destructive ? .destructive : nil) { a.run() } label: { Label(a.title, systemImage: a.symbol) }
                .disabled(!a.enabled)
        }
    }
}
