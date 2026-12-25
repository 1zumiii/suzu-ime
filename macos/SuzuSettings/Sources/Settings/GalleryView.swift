import AppKit
import SwiftUI
import UniformTypeIdentifiers

@MainActor
private final class GalleryPager: ObservableObject {
    @Published var shown = 0
    @Published var want = 16
}

private struct PrepKey: Hashable {
    let filter: GalleryFilter
    let want: Int
    let ids: [String]
}

struct GalleryView: View {
    @ObservedObject var store: SettingsStore
    @ObservedObject var library: ThemeLibraryStore
    @ObservedObject var online: OnlineGallery

    @Environment(\.syzygyActive) private var syzygyActive
    /// 右上角“在线”开关：打开时整页改为浏览在线画廊
    @AppStorage(OnlineGallery.modeKey) private var onlineMode = true
    @State private var filter: GalleryFilter = .all
    @State private var showSaveSheet = false
    @State private var showConnect = false
    @State private var task: ThemeTask?
    @State private var isDropTargeted = false
    @State private var draggingId: String?
    /// 已显示的本地卡片数。卡片按滚动位置分批准备（缩略图和官方标识），备好一批才显示一批
    /// 分批显示的进度。放在 ObservableObject 里：在 .task 的 await 之后改 @State，
    /// SwiftUI 有时要等到下一个鼠标或键盘事件才重绘，首屏就一直停在转圈
    @StateObject private var pager = GalleryPager()
    private var shownLimit: Int { pager.shown }
    private var wantLimit: Int { pager.want }
    private static let batchSize = 16

    private var accent: Color { syzygyActive ? SyzygyTheme.accent : Color.accentColor }

    private let columns = [
        GridItem(.adaptive(minimum: 270, maximum: 420), spacing: 14, alignment: .top),
    ]

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 16) {
                let all = library.filteredItems(for: filter)
                // 有磁盘缓存的卡片当场读出（每张约 2 ms，不发通知），没缓存的才等后台任务
                let limit = max(shownLimit, all.prefix(wantLimit).prefix { library.loadCachedCard($0) }.count)
                let shown = Array(all.prefix(limit)).filter { library.isPrepared($0.id) }
                let hasMore = limit < all.count
                // 本地与在线合成一个列表，下载后位置不跳；本地卡片只显示已备好的前 limit 张
                let shownIds = Set(shown.map(\.id))
                let merged = GalleryOrdering.merge(slots: library.displaySlots, locals: all, remote: onlineOnly(for: filter))
                let entries = Self.visible(merged, shownIds: shownIds, hasMore: hasMore)
                let localIndex = Dictionary(all.enumerated().map { ($0.element.id, $0.offset) }, uniquingKeysWith: { a, _ in a })
                filterBar
                if all.isEmpty && onlineOnly(for: filter).isEmpty {
                    emptyState
                    if onlineMode { OnlineStatusLine(online: online) }
                } else {
                    LazyVGrid(columns: columns, spacing: 14) {
                        ForEach(entries) { entry in
                            switch entry {
                            case .local(let item, _):
                                let index = localIndex[item.id] ?? 0
                                let update = onlineUpdate(for: item)
                                GalleryThemeCard(
                                    item: item,
                                    media: library.isPrepared(item.id) ? library.preview(for: item) : GalleryPreviewMedia(),
                                    loading: !library.isPrepared(item.id),
                                    author: library.displayAuthor(for: item),
                                    isVerified: library.isVerifiedOfficial(item),
                                    isActive: library.activeThemeId == item.id,
                                    isDragging: draggingId == item.id,
                                    busy: library.busy || store.themeBusy || store.skinBusy,
                                    onApply: { library.apply(item, to: store) },
                                    onToggleFavorite: { library.toggleFavorite(item) },
                                    onRename: { task = .rename(item) },
                                    onOverwrite: { task = .update(item) },
                                    onRevert: library.canRevert(item) ? { library.revert(item) } : nil,
                                    onExport: { library.export(item) },
                                    onReveal: { library.revealInFinder(item) },
                                    onDelete: { task = .delete(item) },
                                    updateVersion: update?.version,
                                    onUpdate: {
                                        if let update { Task { await library.installOnline(update, from: online) } }
                                    }
                                )
                                .onAppear {
                                    // 网格是懒加载的，卡片真正滚进视野才触发：离已显示的末尾还有一批时就预先准备下一批
                                    if index >= limit - Self.batchSize {
                                        pager.want = max(wantLimit, min(all.count, limit + Self.batchSize))
                                    }
                                }
                                .onDrag {
                                    if let stale = draggingId, stale != item.id { library.persistOrder() }
                                    draggingId = item.id
                                    return NSItemProvider(object: NSString(string: "suzu-theme:\(item.id)"))
                                }
                                .onDrop(
                                    of: [UTType.text, UTType.plainText],
                                    delegate: GalleryReorderDropDelegate(
                                        targetId: item.id,
                                        draggingId: $draggingId,
                                        library: library
                                    )
                                )
                            case .online(let theme):
                                OnlineThemeCard(
                                    theme: theme,
                                    media: online.media(for: theme),
                                    loading: !online.hasMedia(theme),
                                    status: online.status(of: theme, in: library),
                                    downloading: online.isDownloading(theme),
                                    busy: library.busy || store.themeBusy || store.skinBusy,
                                    onDownload: { Task { await library.installOnline(theme, from: online) } },
                                    onApply: { _ in }
                                )
                            }
                        }
                    }
                    if onlineMode && !hasMore {
                        // 在线外观排在本地之后，读取状态也放在这里，不挡在本地外观前面
                        OnlineStatusLine(online: online)
                    }
                    if hasMore && shown.isEmpty {
                        // 只在第一批还没备好时出现；之后靠卡片提前预取，滚动时不再看到转圈
                        ProgressView()
                            .controlSize(.small)
                            .frame(maxWidth: .infinity)
                            .padding(.vertical, 12)
                    }
                }
            }
            .padding(.horizontal, 24)
            .padding(.vertical, 16)
        }
        .modifier(GalleryRefresh(online: online, enabled: onlineMode))
        .onAppear {
            library.refresh()
        }
        .onReceive(NotificationCenter.default.publisher(for: NSApplication.didBecomeActiveNotification)) { _ in
            if !library.busy { library.refresh() }     // AI 可能刚存了新卡片
        }
        .onChange(of: mergedKeys(), initial: true) { _, keys in
            // 记下这次的顺序；下载后在线外观占回原来的位置
            guard filter == .all else { return }
            library.displaySlots = keys
            library.adoptOrder(keys)
        }
        .onChange(of: filter) { _, _ in
            pager.shown = 0
            pager.want = Self.batchSize
        }
        .task(id: PrepKey(filter: filter, want: wantLimit, ids: library.items.map(\.id))) {
            // 准备前 wantLimit 张（新增、更新、覆盖的外观也在这里补），备好后才显示
            let all = library.filteredItems(for: filter)
            let target = min(all.count, wantLimit)
            await library.prepareCards(Array(all.prefix(target)))
            guard !Task.isCancelled else { return }   // 筛选已切换或又要更多：交给新的一轮
            pager.shown = max(shownLimit, target)
            // 首屏出来之后，再在后台核对其余外观的官方标识（筛选栏的“官方”计数要用），不和首屏抢资源
            if library.prepTask == nil {
                library.prepTask = Task(priority: .utility) {
                    await library.prepareVerification()
                    library.prepTask = nil
                }
            }
        }
        .task(id: onlineMode) {
            if onlineMode && online.phase == .idle { await online.load() }
        }
        .overlay {
            if isDropTargeted && draggingId == nil {
                ZStack {
                    RoundedRectangle(cornerRadius: 14)
                        .fill(accent.opacity(0.10))
                    RoundedRectangle(cornerRadius: 14)
                        .strokeBorder(accent, style: StrokeStyle(lineWidth: 2, dash: [7, 5]))
                    VStack(spacing: 8) {
                        Image(systemName: "arrow.down.doc")
                            .font(.system(size: 30, weight: .medium))
                            .foregroundStyle(accent)
                        Text("松开以导入主题包")
                            .font(.headline)
                            .foregroundStyle(.primary)
                        Text("支持多个 .zip 文件")
                            .font(.caption)
                            .foregroundStyle(.secondary)
                    }
                    .padding(24)
                    .background(.ultraThinMaterial, in: RoundedRectangle(cornerRadius: 12))
                }
                .padding(14)
                .allowsHitTesting(false)
            }
        }
        .onDrop(of: [.fileURL, .text], isTargeted: $isDropTargeted, perform: handleDrop)
        .onChange(of: isDropTargeted) { _, targeted in
            // 卡片拖到卡片之外松手、或拖出窗口后，拖动状态没有回调可清；拖动经过空白处离开时补一次收尾
            if !targeted, draggingId != nil { finishReorder() }
        }
        .saveThemeSheet($showSaveSheet, library, store)
        .themeTasks($task, library, store)
    }

    /// 打开在线画廊时，本地还没有的在线外观（只在“全部”和“官方”里出现）
    private func onlineOnly(for f: GalleryFilter) -> [GalleryCatalog.Theme] {
        guard onlineMode, online.phase == .loaded else { return [] }
        let rest = online.themes.filter { library.localItem(for: $0) == nil }
        switch f {
        case .all: return rest
        case .official: return rest.filter(\.claimsOfficial)
        default: return []
        }
    }

    /// 本地外观在在线画廊里有新版本时，返回那一项
    private func onlineUpdate(for item: GalleryThemeItem) -> GalleryCatalog.Theme? {
        guard onlineMode, online.phase == .loaded else { return nil }
        return online.themes.first { theme in
            if case .updateAvailable(let localId, _) = online.status(of: theme, in: library) { return localId == item.id }
            return false
        }
    }

    private var filterBar: some View {
        HStack(spacing: 6) {
            ForEach(GalleryFilter.allCases) { item in
                let selected = filter == item
                Button {
                    filter = item
                } label: {
                    HStack(spacing: 4) {
                        Text(item.title)
                        Text("\(library.count(for: item) + onlineOnly(for: item).count)")
                            .font(.caption2.monospacedDigit())
                            .foregroundStyle(selected ? Color.white.opacity(0.85) : Color.secondary)
                    }
                    .font(.subheadline.weight(selected ? .semibold : .regular))
                    .foregroundStyle(selected ? Color.white : Color.primary)
                    .padding(.horizontal, 12)
                    .padding(.vertical, 5)
                    .background(Capsule().fill(selected ? accent : Color.primary.opacity(0.08)))
                    .contentShape(Capsule())
                }
                .buttonStyle(.plain)
                .accessibilityAddTraits(selected ? .isSelected : [])
            }
            Spacer(minLength: 8)
            Button {
                showConnect = true
            } label: {
                Label("接入 AI", systemImage: "sparkles")
            }
            .buttonStyle(.bordered)
            .controlSize(.small)
            .sheet(isPresented: $showConnect) { AIConnectSheet() }

            Button {
                showSaveSheet = true
            } label: {
                Label("另存为我的主题", systemImage: "square.and.arrow.down")
            }
            .buttonStyle(.bordered)
            .controlSize(.small)
            .disabled(library.busy || store.skinBusy || store.themeBusy)

            Button {
                library.chooseAndImport(applyAfter: true, to: store)
            } label: {
                Label("导入主题包", systemImage: "plus")
            }
            .buttonStyle(.borderedProminent)
            .controlSize(.small)
            .disabled(library.busy || store.skinBusy || store.themeBusy)
        }
    }

    private var emptyState: some View {
        VStack(spacing: 14) {
            Image(systemName: "square.grid.2x2")
                .font(.system(size: 32, weight: .light))
                .foregroundStyle(.secondary)
            VStack(spacing: 4) {
                Text(emptyTitle)
                    .font(.headline)
                Text(emptySubtitle)
                    .font(.subheadline)
                    .foregroundStyle(.secondary)
                    .multilineTextAlignment(.center)
            }
            HStack(spacing: 10) {
                Button("另存为我的主题") { showSaveSheet = true }
                    .buttonStyle(.bordered)
                Button("导入主题包") { library.chooseAndImport(applyAfter: true, to: store) }
                    .buttonStyle(.borderedProminent)
            }
        }
        .frame(maxWidth: .infinity)
        .padding(.vertical, 48)
        .padding(.horizontal, 24)
        .background(
            RoundedRectangle(cornerRadius: 12)
                .fill(Color.primary.opacity(0.035))
        )
        .overlay(
            RoundedRectangle(cornerRadius: 12)
                .strokeBorder(Color.primary.opacity(0.08), lineWidth: 1)
        )
    }

    private func mergedKeys() -> [String] {
        GalleryOrdering.merge(slots: library.displaySlots, locals: library.filteredItems(for: filter),
                              remote: onlineOnly(for: filter)).map(\.id)
    }

    /// 只显示到最后一张已备好的本地卡片为止；本地还有没备好的，后面的在线卡片先不出现
    private static func visible(_ merged: [GalleryEntry], shownIds: Set<String>, hasMore: Bool) -> [GalleryEntry] {
        var out: [GalleryEntry] = []
        for entry in merged {
            // 分批还没轮到的本地卡片先不出现；已在显示范围内但缩略图还没备好的（刚下载完）照常占位，预览处显示骨架
            if case .local(let item, _) = entry, !shownIds.contains(item.id), hasMore { break }
            out.append(entry)
        }
        return out
    }

    private func finishReorder() {
        draggingId = nil
        library.persistOrder()
    }

    private func handleDrop(_ providers: [NSItemProvider]) -> Bool {
        if draggingId != nil {   // 画廊卡片自己的拖动落在空白处：结束排序，不当作导入
            finishReorder()
            return true
        }
        let valid = providers.filter { $0.hasItemConformingToTypeIdentifier(UTType.fileURL.identifier) }
        guard !valid.isEmpty else { return false }
        let group = DispatchGroup()
        let lock = NSLock()
        nonisolated(unsafe) var collected: [URL] = []
        for provider in valid {
            group.enter()
            provider.loadItem(forTypeIdentifier: UTType.fileURL.identifier, options: nil) { item, _ in
                defer { group.leave() }
                let url: URL?
                if let data = item as? Data {
                    url = URL(dataRepresentation: data, relativeTo: nil)
                } else {
                    url = item as? URL
                }
                if let url {
                    lock.lock()
                    collected.append(url)
                    lock.unlock()
                }
            }
        }
        group.notify(queue: .main) {
            library.importArchives(from: collected, applySingle: true, to: store)
        }
        return true
    }

    private var emptyTitle: String {
        switch filter {
        case .all: return String(localized: "还没有主题")
        case .official: return String(localized: "还没有已验证的官方主题")
        case .scene: return String(localized: "还没有实时渲染的主题")
        case .favorites: return String(localized: "还没有收藏的主题")
        case .imported: return String(localized: "还没有主题包")
        case .custom: return String(localized: "还没有自己的主题")
        }
    }

    private var emptySubtitle: String {
        switch filter {
        case .all: return String(localized: "导入 ZIP 主题包，或把调好的样式另存为我的主题。")
        case .official: return String(localized: "可从在线画廊下载。")
        case .scene: return String(localized: "可从在线画廊下载，或在方寸绘境添加场景效果。")
        case .favorites: return String(localized: "点卡片上的星标收藏。")
        case .imported: return String(localized: "可从在线画廊下载，或导入 ZIP 主题包。")
        case .custom: return String(localized: "在方寸绘境调好样式后保存。")
        }
    }
}

private struct GalleryReorderDropDelegate: DropDelegate {
    let targetId: String
    @Binding var draggingId: String?
    let library: ThemeLibraryStore

    /// 只接收画廊卡片自己的拖动；外部拖进来的文字或文件交给外层的导入处理。
    func validateDrop(info: DropInfo) -> Bool {
        draggingId != nil
    }

    func dropEntered(info: DropInfo) {
        guard let sourceId = draggingId, sourceId != targetId else { return }
        withAnimation(.easeInOut(duration: 0.18)) {
            library.moveItem(fromId: sourceId, toId: targetId)
        }
    }

    func dropUpdated(info: DropInfo) -> DropProposal? {
        guard draggingId != nil else { return nil }
        return DropProposal(operation: .move)
    }

    func performDrop(info: DropInfo) -> Bool {
        guard draggingId != nil else { return false }
        draggingId = nil
        library.persistOrder()
        return true
    }
}

private struct GalleryThemeCard: View {
    let item: GalleryThemeItem
    let media: GalleryPreviewMedia
    /// 缩略图还没备好（刚下载完等）：预览处显示骨架，不先画默认外观再换
    var loading = false
    let author: String
    let isVerified: Bool
    let isActive: Bool
    let isDragging: Bool
    let busy: Bool
    let onApply: () -> Void
    let onToggleFavorite: () -> Void
    let onRename: () -> Void
    let onOverwrite: () -> Void
    /// 正在用的“我的主题”改过之后才有
    let onRevert: (() -> Void)?
    let onExport: () -> Void
    let onReveal: () -> Void
    let onDelete: () -> Void
    /// 在线画廊有新版本时显示“更新”
    var updateVersion: String? = nil
    var onUpdate: () -> Void = {}

    @Environment(\.syzygyActive) private var syzygyActive
    @State private var hovered = false

    private var accent: Color { syzygyActive ? SyzygyTheme.accent : Color.accentColor }

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            ZStack(alignment: .topLeading) {
                Group {
                    if loading {
                        GallerySkeleton()
                    } else {
                        GalleryMiniPreview(settings: item.settings, media: media, folder: item.folderURL)
                    }
                }
                    .frame(height: GalleryMiniPreview.height)
                    .frame(maxWidth: .infinity)
                    .clipShape(RoundedRectangle(cornerRadius: 9))
                if item.settings.usesScene || (media.animated && !loading) {
                    GalleryKindBadge(kind: item.settings.usesScene ? .scene : .motion)
                        .frame(maxWidth: .infinity, alignment: .topTrailing)
                        .padding(8)
                }
                if isActive {
                    Text("当前使用")
                        .font(.caption2.weight(.semibold))
                        .foregroundStyle(.white)
                        .padding(.horizontal, 7)
                        .padding(.vertical, 3)
                        .background(Capsule().fill(accent.opacity(0.92)))
                        .padding(8)
                }
            }

            HStack(alignment: .center, spacing: 6) {
                Text(item.meta.name)
                    .font(.subheadline.weight(.semibold))
                    .lineLimit(1)
                if isVerified || !author.isEmpty {
                    HStack(spacing: 3) {
                        Image(systemName: isVerified ? "checkmark.seal.fill" : "person.circle")
                            .font(.system(size: 10.5))
                            .foregroundStyle(isVerified ? accent : Color.secondary)
                        Text(author)
                            .font(.caption)
                            .foregroundStyle(isVerified ? Color.primary.opacity(0.82) : Color.secondary)
                            .lineLimit(1)
                    }
                    .padding(.horizontal, 5)
                    .padding(.vertical, 1.5)
                    .background(Capsule().fill(Color.primary.opacity(isVerified ? 0.09 : 0.05)))
                    .help(isVerified ? "官方主题" : "未验证作者身份")
                }
                Spacer(minLength: 4)
                Button(action: onToggleFavorite) {
                    Image(systemName: item.meta.favorite ? "star.fill" : "star")
                        .font(.system(size: 12.5, weight: .semibold))
                        .foregroundStyle(item.meta.favorite ? Color.yellow : Color.secondary.opacity(hovered ? 0.9 : 0.45))
                        .frame(width: 22, height: 22)
                        .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .disabled(busy)   // 覆盖更新会整体替换文件夹，期间写入的收藏状态会丢
                .help(item.meta.favorite ? "取消收藏" : "收藏")
                .accessibilityLabel(item.meta.favorite ? "取消收藏" : "收藏")
                Text(item.meta.source.title)
                    .font(.caption2)
                    .foregroundStyle(.secondary)
                    .padding(.horizontal, 6)
                    .padding(.vertical, 2)
                    .background(Capsule().fill(Color.primary.opacity(0.07)))
            }
            .frame(height: 22)   // 标题行、按钮行都定高，与在线卡片一致，下载前后卡片不变高
            HStack(spacing: 6) {
                Button(isActive ? "重新应用" : "应用", action: onApply)
                    .buttonStyle(.borderedProminent)
                    .controlSize(.small)
                    .disabled(busy)
                if let updateVersion {
                    Button("更新", action: onUpdate)
                        .buttonStyle(.bordered)
                        .controlSize(.small)
                        .disabled(busy)
                        .help("在线画廊有新版本 \(updateVersion)")
                }
                Spacer(minLength: 0)
                Menu {
                    // 主题包只读
                    if item.meta.source == .custom {
                        Button("重命名…", action: onRename)
                        if isActive {
                            Button("恢复到打开时的样子") { onRevert?() }.disabled(onRevert == nil)
                        } else {
                            Button("用当前样式更新…", action: onOverwrite)
                        }
                        Divider()
                    }
                    Button("导出主题包…", action: onExport)
                    if item.meta.source == .custom {
                        // 自制外观：打开画廊仓库，按投稿说明分享
                        Button("去画廊分享…") { NSWorkspace.shared.open(OnlineGallery.shareURL) }
                    }
                    Button("在 Finder 中显示", action: onReveal)
                    Divider()
                    Button("删除", role: .destructive, action: onDelete)
                } label: {
                    Image(systemName: "ellipsis.circle")
                        .font(.system(size: 14))
                        .foregroundStyle(.secondary)
                        .frame(width: 24, height: 24)
                        .contentShape(Rectangle())
                }
                .menuStyle(.borderlessButton)
                .menuIndicator(.hidden)
                .fixedSize()
                .disabled(busy)
                .help("更多操作")
            }
            .frame(height: 24)
        }
        .padding(12)
        .background(
            RoundedRectangle(cornerRadius: 12)
                .fill(SyzygyTheme.galleryCardSurface(hovered: hovered))
        )
        .overlay(
            RoundedRectangle(cornerRadius: 12)
                .strokeBorder(isActive ? accent.opacity(0.75) : SyzygyTheme.galleryCardBorder(hovered: hovered),
                              lineWidth: isActive ? 1.5 : 1)
        )
        .opacity(isDragging ? 0.55 : 1.0)
        .onHover { hovered = $0 }
        .animation(.easeOut(duration: 0.15), value: hovered)
    }
}


/// 对画廊里一个主题要再问一句的操作
enum ThemeTask: Equatable { case rename(GalleryThemeItem), update(GalleryThemeItem), delete(GalleryThemeItem) }

extension View {
    /// 把画布上的样子存进“我的主题”。画布菜单、资源库和画廊共用
    func saveThemeSheet(_ shown: Binding<Bool>, _ library: ThemeLibraryStore, _ store: SettingsStore) -> some View {
        sheet(isPresented: shown) {
            SaveThemeSheet(defaultName: String(localized: "我的主题 \(library.count(for: .custom) + 1)")) { name, author in
                library.saveCurrent(name: name, author: author, from: store)
            }
        }
    }

    func themeTasks(_ task: Binding<ThemeTask?>, _ library: ThemeLibraryStore, _ store: SettingsStore) -> some View {
        modifier(ThemeTaskDialogs(task: task, library: library, store: store))
    }
}

private struct ThemeTaskDialogs: ViewModifier {
    @Binding var task: ThemeTask?
    let library: ThemeLibraryStore
    let store: SettingsStore

    private func item(_ pick: (ThemeTask) -> GalleryThemeItem?) -> Binding<GalleryThemeItem?> {
        let now = task.flatMap(pick)
        return Binding(get: { now }, set: { if $0 == nil { task = nil } })
    }
    private func shown(_ item: GalleryThemeItem?) -> Binding<Bool> { Binding(get: { item != nil }, set: { if !$0 { task = nil } }) }

    func body(content: Content) -> some View {
        let updating = item { if case .update(let i) = $0 { i } else { nil } }.wrappedValue
        let deleting = item { if case .delete(let i) = $0 { i } else { nil } }.wrappedValue
        content
            .sheet(item: item { if case .rename(let i) = $0 { i } else { nil } }) { item in
                RenameThemeSheet(initialName: item.meta.name) { library.rename(item, to: $0) }
            }
            .alert("更新主题", isPresented: shown(updating), presenting: updating) { item in
                Button("取消", role: .cancel) {}
                Button("更新", role: .destructive) { library.overwrite(item, from: store) }
            } message: { item in
                Text("将用画布上的样式覆盖“\(item.meta.name)”，无法撤销。")
            }
            .alert("删除主题", isPresented: shown(deleting), presenting: deleting) { item in
                Button("取消", role: .cancel) {}
                Button("删除", role: .destructive) { library.delete(item) }
            } message: { item in
                Text("将删除“\(item.meta.name)”。正在使用的样式不受影响。")
            }
    }
}

private struct SaveThemeSheet: View {
    let defaultName: String
    let onSave: (String, String) -> Void

    @Environment(\.dismiss) private var dismiss
    @State private var name = ""
    @State private var author = ""

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            Text("保存为我的主题")
                .font(.headline)
            Text("之后的改动会自动存进这个主题。")
                .font(.subheadline)
                .foregroundStyle(.secondary)
            VStack(alignment: .leading, spacing: 8) {
                TextField("主题名称", text: $name)
                    .textFieldStyle(.roundedBorder)
                TextField("作者（可选）", text: $author)
                    .textFieldStyle(.roundedBorder)
            }
            HStack {
                Spacer()
                Button("取消") { dismiss() }
                    .keyboardShortcut(.cancelAction)
                Button("保存") {
                    onSave(name, author)
                    dismiss()
                }
                .buttonStyle(.borderedProminent)
                .keyboardShortcut(.defaultAction)
                .disabled(name.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty)
            }
        }
        .padding(20)
        .frame(width: 360)
        .onAppear { name = defaultName }
    }
}

private struct RenameThemeSheet: View {
    let initialName: String
    let onConfirm: (String) -> Void

    @Environment(\.dismiss) private var dismiss
    @State private var name = ""

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            Text("重命名主题")
                .font(.headline)
            TextField("新名称", text: $name)
                .textFieldStyle(.roundedBorder)
            HStack {
                Spacer()
                Button("取消") { dismiss() }
                    .keyboardShortcut(.cancelAction)
                Button("确定") {
                    onConfirm(name)
                    dismiss()
                }
                .buttonStyle(.borderedProminent)
                .keyboardShortcut(.defaultAction)
                .disabled(name.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty)
            }
        }
        .padding(20)
        .frame(width: 320)
        .onAppear { name = initialName }
    }
}
