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
    @State private var renamingItem: GalleryThemeItem?
    @State private var renameText = ""
    @State private var deletingItem: GalleryThemeItem?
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
                let remote = hasMore ? [] : onlineOnly(for: filter)
                filterBar
                if all.isEmpty && onlineOnly(for: filter).isEmpty {
                    emptyState
                    if onlineMode { OnlineStatusLine(online: online) }
                } else {
                    LazyVGrid(columns: columns, spacing: 14) {
                        ForEach(Array(shown.enumerated()), id: \.element.id) { index, item in
                            let update = onlineUpdate(for: item)
                            GalleryThemeCard(
                                item: item,
                                media: library.preview(for: item),
                                author: library.displayAuthor(for: item),
                                isVerified: library.isVerifiedOfficial(item),
                                isActive: library.activeThemeId == item.id,
                                isDragging: draggingId == item.id,
                                busy: library.busy || store.themeBusy || store.skinBusy,
                                onApply: { library.apply(item, to: store) },
                                onToggleFavorite: { library.toggleFavorite(item) },
                                onRename: {
                                    renameText = item.meta.name
                                    renamingItem = item
                                },
                                onOverwrite: { library.overwrite(item, from: store) },
                                onExport: { library.export(item) },
                                onReveal: { library.revealInFinder(item) },
                                onDelete: { deletingItem = item },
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
                        }
                        // 在线画廊里本地还没有的外观排在后面；本地已有的合并进本地卡片
                        ForEach(remote) { theme in
                            OnlineThemeCard(
                                theme: theme,
                                media: online.media(for: theme),
                                status: online.status(of: theme, in: library),
                                downloading: online.isDownloading(theme),
                                busy: library.busy || store.themeBusy || store.skinBusy,
                                onDownload: { Task { await library.installOnline(theme, from: online) } },
                                onApply: { _ in }
                            )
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
        .onAppear {
            library.refresh()
            library.appearanceChanged(to: store.appearance)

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
        .onChange(of: store.appearance) { _, now in library.appearanceChanged(to: now) }
        .task(id: onlineMode) {
            if onlineMode && online.phase == .idle { await online.load() }
        }
        .overlay(alignment: .bottom) {
            if let toast = library.toast, !toast.isEmpty {
                Text(toast)
                    .font(.caption.weight(.medium))
                    .foregroundStyle(.primary)
                    .padding(.horizontal, 14)
                    .padding(.vertical, 8)
                    .background(.ultraThinMaterial, in: Capsule())
                    .overlay(Capsule().strokeBorder(Color.primary.opacity(0.12), lineWidth: 1))
                    .shadow(color: .black.opacity(0.22), radius: 8, y: 3)
                    .padding(.bottom, 16)
                    .transition(.opacity.combined(with: .move(edge: .bottom)))
                    .allowsHitTesting(false)
            }
        }
        .animation(.easeInOut(duration: 0.2), value: library.toast)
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
                        Text("松开以导入外观包")
                            .font(.headline)
                            .foregroundStyle(.primary)
                        Text("支持一次拖入多个 .zip 文件")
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
        .sheet(isPresented: $showSaveSheet) {
            SaveThemeSheet(
                defaultName: suggestedCurrentName,
                onSave: { name, author in
                    library.saveCurrent(name: name, author: author, from: store)
                }
            )
        }
        .sheet(item: $renamingItem) { item in
            RenameThemeSheet(
                initialName: renameText,
                onConfirm: { newName in
                    library.rename(item, to: newName)
                }
            )
        }
        .alert(
            "删除外观",
            isPresented: Binding(
                get: { deletingItem != nil },
                set: { if !$0 { deletingItem = nil } }
            ),
            presenting: deletingItem
        ) { item in
            Button("取消", role: .cancel) { deletingItem = nil }
            Button("删除", role: .destructive) {
                library.delete(item)
                deletingItem = nil
            }
        } message: { item in
            Text("将从方寸画廊移除“\(item.meta.name)”。当前正在使用的外观不受影响。")
        }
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

    private var suggestedCurrentName: String {
        let idx = library.count(for: .custom) + 1
        return String(localized: "我的外观 \(idx)")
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
                showSaveSheet = true
            } label: {
                Label("保存当前外观", systemImage: "square.and.arrow.down")
            }
            .buttonStyle(.bordered)
            .controlSize(.small)
            .disabled(library.busy || store.skinBusy || store.themeBusy)

            Button {
                library.chooseAndImport(applyAfter: true, to: store)
            } label: {
                Label("导入外观包", systemImage: "plus")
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
                Button("保存当前外观") { showSaveSheet = true }
                    .buttonStyle(.bordered)
                Button("导入外观包") { library.chooseAndImport(applyAfter: true, to: store) }
                    .buttonStyle(.borderedProminent)
            }
            if filter == .all || filter == .imported {
                HStack(spacing: 8) {
                    Text("也可以先收入内置预设：")
                        .font(.caption)
                        .foregroundStyle(.secondary)
                    ForEach(ThemePreset.all) { preset in
                        if let url = preset.url {
                            Button(preset.title) {
                                library.importArchive(from: url, customName: preset.title, applyAfter: false, to: store)
                            }
                            .buttonStyle(.link)
                            .font(.caption)
                        }
                    }
                }
                .padding(.top, 4)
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
        case .all: return String(localized: "还没有收藏的外观")
        case .official: return String(localized: "还没有已验证的官方外观")
        case .favorites: return String(localized: "还没有收藏的外观")
        case .imported: return String(localized: "还没有导入的外观")
        case .custom: return String(localized: "还没有自制外观")
        }
    }

    private var emptySubtitle: String {
        switch filter {
        case .all: return String(localized: "导入 ZIP 外观包，或把方寸绘境中调好的样式保存下来。")
        case .official: return String(localized: "收入内置预设后，通过完整性校验的官方外观会显示在这里。")
        case .favorites: return String(localized: "点击卡片右上角的星标即可收藏常用外观。")
        case .imported: return String(localized: "导入的外观包会独立保存在本地，随时切换。")
        case .custom: return String(localized: "在方寸绘境调整好样式后，保存即可在此管理。")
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
    let author: String
    let isVerified: Bool
    let isActive: Bool
    let isDragging: Bool
    let busy: Bool
    let onApply: () -> Void
    let onToggleFavorite: () -> Void
    let onRename: () -> Void
    let onOverwrite: () -> Void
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
                GalleryMiniPreview(settings: item.settings, media: media)
                    .frame(height: GalleryMiniPreview.height)
                    .frame(maxWidth: .infinity)
                    .clipShape(RoundedRectangle(cornerRadius: 9))
                if media.animated {
                    GalleryMotionBadge()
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
                    .help(isVerified ? "已通过官方完整性校验" : "未验证作者身份")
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
                    Button("重命名…", action: onRename)
                    Button("用当前外观覆盖", action: onOverwrite)
                    Divider()
                    Button("导出外观包…", action: onExport)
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
        }
        .padding(12)
        .background(
            RoundedRectangle(cornerRadius: 12)
                .fill(Color.primary.opacity(hovered ? 0.055 : 0.035))
        )
        .overlay(
            RoundedRectangle(cornerRadius: 12)
                .strokeBorder(isActive ? accent.opacity(0.55) : Color.primary.opacity(hovered ? 0.16 : 0.09),
                              lineWidth: isActive ? 1.5 : 1)
        )
        .opacity(isDragging ? 0.55 : 1.0)
        .onHover { hovered = $0 }
        .animation(.easeOut(duration: 0.15), value: hovered)
    }
}

/// 卡片内的迷你候选框实时缩略预览。
struct GalleryMiniPreview: View {
    /// 预览区高度与内容缩放，本地与在线卡片共用
    static let height: CGFloat = 112
    static let contentScale: CGFloat = 1.21   // 1.1 × 1.1：在原来放大一成的基础上再放大一成

    let settings: AppearanceSettings
    let media: GalleryPreviewMedia

    private func color(_ hex: String, fallback: NSColor) -> Color {
        Color(nsColor: AppearanceSettings.nsColor(hex: hex, fallback: fallback))
    }

    var body: some View {
        let radius = CGFloat(min(12, max(2, settings.cornerRadius * 0.85)))
        let panelBG = color(settings.panelBackgroundHex, fallback: .windowBackgroundColor)
        let highlightBG = color(settings.highlightBackgroundHex, fallback: .controlAccentColor)
        let textCol = color(settings.textColorHex, fallback: .labelColor)
        let highlightText = color(settings.highlightTextColorHex, fallback: .white)
        let labelCol = color(settings.labelColorHex, fallback: .secondaryLabelColor)
        let borderCol = color(settings.borderColorHex, fallback: .separatorColor)
        let hasBorder = settings.borderPerSide
            ? (settings.borderTop > 0 || settings.borderRight > 0 || settings.borderBottom > 0 || settings.borderLeft > 0)
            : settings.borderWidth > 0

        ZStack {
            RoundedRectangle(cornerRadius: 9)
                .fill(Color(red: 0.14, green: 0.14, blue: 0.16))

            VStack(spacing: 0) {
                Spacer(minLength: 18)
                ZStack(alignment: .topTrailing) {
                    // 候选框主体
                    HStack(spacing: 6) {
                        HStack(spacing: 2) {
                            Text("1")
                                .font(.system(size: 8.5))
                                .foregroundStyle(highlightText.opacity(0.85))
                                .fixedSize()
                            Text("方寸")
                                .font(.system(size: 11, weight: settings.boldHighlight ? .semibold : .regular))
                                .foregroundStyle(highlightText)
                                .lineLimit(1)
                                .fixedSize()
                        }
                        .padding(.horizontal, 6.5)
                        .padding(.vertical, 3.5)
                        .background(RoundedRectangle(cornerRadius: max(2, radius - 2)).fill(highlightBG))

                        HStack(spacing: 2) {
                            Text("2").font(.system(size: 8.5)).foregroundStyle(labelCol).fixedSize()
                            Text("画廊").font(.system(size: 11)).foregroundStyle(textCol)
                                .lineLimit(1)
                                .fixedSize()
                        }
                        HStack(spacing: 2) {
                            Text("3").font(.system(size: 8.5)).foregroundStyle(labelCol).fixedSize()
                            Text("输入").font(.system(size: 11)).foregroundStyle(textCol)
                                .lineLimit(1)
                                .fixedSize()
                        }
                    }
                    .padding(.horizontal, 8)
                    .padding(.vertical, 6)
                    .fixedSize()
                    .background {
                        ZStack {
                            panelBG
                            if settings.decorationsEnabled, let bg = media.background {
                                Image(decorative: bg, scale: 1)
                                    .interpolation(settings.backgroundPixelated ? .none : .medium)
                                    .resizable()
                                    .scaledToFill()
                                if settings.backgroundMaskOpacity > 0 {
                                    color(settings.backgroundMaskHex, fallback: .black)
                                        .opacity(settings.backgroundMaskOpacity)
                                }
                            }
                        }
                    }
                    .clipShape(RoundedRectangle(cornerRadius: radius))
                    .overlay(
                        RoundedRectangle(cornerRadius: radius)
                            .strokeBorder(borderCol, lineWidth: hasBorder ? 1 : 0)
                    )
                    .overlay(alignment: .top) {
                        if settings.decorationsEnabled, let top = media.frameTop {
                            let part = settings.part(.top)
                            let h = max(4, min(14, CGFloat(top.height) * CGFloat(part.scale) * 0.9))
                            Image(decorative: top, scale: 1)
                                .interpolation(part.pixelated ? .none : .medium)
                                .resizable()
                                .frame(height: h)
                                .offset(x: CGFloat(part.x) * 0.7, y: -CGFloat(part.y) * 0.7 - h * 0.35)
                        }
                    }
                    .shadow(color: .black.opacity(0.32), radius: 6, y: 3)

                    // 挂件预览
                    if settings.decorationsEnabled, let w = media.widget {
                        let aspect = max(0.35, min(3.0, CGFloat(w.width) / max(1, CGFloat(w.height))))
                        let h: CGFloat = min(40, max(22, CGFloat(settings.widgetSize * 0.85)))
                        Image(decorative: w, scale: 1)
                            .interpolation(settings.widgetPixelated ? .none : .medium)
                            .resizable()
                            .scaledToFit()
                            .scaleEffect(x: settings.widgetFlipped ? -1 : 1, y: 1)
                            .frame(width: h * aspect, height: h)
                            .offset(x: settings.widgetAnchor == 0 ? -150 : -6, y: -h + 8)
                    }
                }
                .padding(.bottom, 16)
            }
            .padding(.horizontal, 12)
            .scaleEffect(Self.contentScale)
        }
    }
}

struct SaveThemeSheet: View {
    let defaultName: String
    let onSave: (String, String) -> Void

    @Environment(\.dismiss) private var dismiss
    @State private var name = ""
    @State private var author = ""

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            Text("保存到方寸画廊")
                .font(.headline)
            Text("将当前样式与引用的图片保存为独立副本，之后修改方寸绘境不会影响已保存的版本。")
                .font(.subheadline)
                .foregroundStyle(.secondary)
            VStack(alignment: .leading, spacing: 8) {
                TextField("外观名称", text: $name)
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
            Text("重命名外观")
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
