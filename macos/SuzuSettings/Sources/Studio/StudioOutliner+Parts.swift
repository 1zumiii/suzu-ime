import SwiftUI

/// 大纲里每一行在窗口里的位置，拖动时用来判断落在哪里。只读不画，不触发刷新
@MainActor
final class OutlineFrames {
    var rows: [String: CGRect] = [:]
    var list = CGRect.zero
}

/// 正在拖的东西、指针位置和会落在哪里
struct OutlineDragState: Equatable {
    var parts: [ScenePartID]
    var title: String
    var symbol: String
    var at: CGPoint
    var drop: OutlineDrop?
}

/// 场景部件一段：分组、部件和候选框的位置。分组只用来收纳，拖动部件改前后，也能放进、移出分组
extension StudioOutliner {
    /// 收起来的组只留标题
    var partRows: [SceneOutlineRow] {
        let all = studio.outlineRows
        if cleanQuery.isEmpty { return all.filter { $0.kind == .group || $0.group.isEmpty || studio.openPartGroups.contains($0.group) } }
        let names = items
        return all.filter { r in
            r.part.flatMap { names[.part($0)] }.map(matches) == true || (r.kind == .part && r.group.lowercased().contains(cleanQuery))
        }
    }
    private var items: [CanvasTarget: StructureItem] {
        Dictionary(studio.structure.filter { $0.target.part != nil }.map { ($0.target, $0) }, uniquingKeysWith: { a, _ in a })
    }
    var canDragParts: Bool { cleanQuery.isEmpty && studio.editable }

    @ViewBuilder
    var partsSection: some View {
        let rows = partRows, names = items
        partsHeader
        ForEach(rows) { row in
            let indent: CGFloat = row.group.isEmpty || !cleanQuery.isEmpty ? 0 : 16
            switch row.kind {
            case .box:
                zPlaneDivider(String(localized: "候选框"))
                    .padding(.leading, indent)
                    .modifier(OutlineSlot(row: row, last: row == rows.last, drag: drag, frames: frames))
                    .modifier(OutlineRowStyle(gap: 3, side: 8))
            case .group:
                partGroupRow(row)
                    .modifier(OutlineSlot(row: row, last: row == rows.last, drag: drag, frames: frames))
                    .modifier(OutlineRowStyle())
                    .id(row.id)
            case .part:
                if let p = row.part, let item = names[.part(p)] {
                    let marked = studio.markedParts.contains(p), many = studio.markedParts.count
                    rowView(item, indent: indent, badge: partBadge(item.target), tint: partTint(item.target), marked: marked,
                            tap: { tapPart(p, rows) }, menu: { partMenu(p) })
                        .modifier(OutlineSlot(row: row, last: row == rows.last, drag: drag, frames: frames))
                        .gesture(dragGesture(marked ? rows.compactMap(\.part).filter(studio.markedParts.contains) : [p],
                                             title: marked && many > 1 ? String(localized: "\(many) 个部件") : item.name, symbol: item.symbol),
                                 including: canDragParts ? .all : .subviews)
                        .modifier(OutlineRowStyle())
                        .id(item.target)
                }
            }
        }
    }

    private var partsHeader: some View {
        HStack {
            Text("场景部件")
                .font(.system(size: 10.5, weight: .semibold))
                .foregroundStyle(.tertiary)
            Spacer()
            if studio.editable, studio.scene?.parts.isEmpty == false {
                Button { startGroup(studio.outlineRows.compactMap(\.part).filter(studio.markedParts.contains)) } label: {
                    Image(systemName: "folder.badge.plus")
                        .font(.system(size: 11.5))
                        .foregroundStyle(.secondary)
                        .frame(width: 22, height: 18)
                        .contentShape(Rectangle())
                }
                .buttonStyle(.borderless)
                .help("新建分组")
            }
        }
        .padding(.horizontal, 8)
        .padding(.top, 6)
        .padding(.bottom, 2)
        .modifier(OutlineRowStyle(gap: 0))
    }

    private func partGroupRow(_ row: SceneOutlineRow) -> some View {
        let name = row.group, open = studio.openPartGroups.contains(name), over = hoveredGroup == name
        // 收起时，选中的部件在里面就提示一下
        let holds = !open && studio.part.map { studio.group(of: $0) == name } == true
        return HStack(spacing: 6) {
            Image(systemName: "chevron.right")
                .font(.system(size: 9, weight: .semibold))
                .foregroundStyle(.tertiary)
                .rotationEffect(.degrees(open ? 90 : 0))
                .frame(width: 10)
                .opacity(row.count > 0 ? 1 : 0.35)
            Image(systemName: open ? "folder" : "folder.fill")
                .font(.system(size: 12))
                .foregroundStyle(holds ? AnyShapeStyle(SyzygyTheme.accent) : AnyShapeStyle(.secondary))
                .frame(width: 16)
            if renaming == name {
                TextField("分组名称", text: $renameText)
                    .textFieldStyle(.plain)
                    .font(.system(size: 12, weight: .medium))
                    .focused($renameFocus)
                    .onSubmit(finishRename)
                    .onExitCommand { renaming = nil }
                    .onChange(of: renameFocus) { _, on in if !on { finishRename() } }
            } else {
                Text(verbatim: name)
                    .font(.system(size: 12, weight: .medium))
                    .lineLimit(1)
                    .layoutPriority(1)
            }
            Spacer(minLength: 4)
            Text(verbatim: "\(row.count)")
                .font(.system(size: 10).monospacedDigit())
                .foregroundStyle(.tertiary)
                .padding(.horizontal, 5)
                .padding(.vertical, 1)
                .background(Color.primary.opacity(0.055), in: RoundedRectangle(cornerRadius: 4))
        }
        .padding(.horizontal, 7)
        .frame(minHeight: 26)
        .background(rowFill(selected: drag?.drop == .into(name), hovered: over), in: RoundedRectangle(cornerRadius: 6))
        .contentShape(Rectangle())
        .onTapGesture { if renaming != name { toggleGroup(name) } }
        .onHover { on in hoveredGroup = on ? name : (hoveredGroup == name ? nil : hoveredGroup) }
        .contextMenu {
            if studio.editable {
                Button { startRename(name) } label: { Label("重命名", systemImage: "pencil") }
                Button { studio.removeGroup(name, parts: false) } label: { Label("解散分组", systemImage: "folder.badge.minus") }
                Divider()
                Button(role: .destructive) { studio.removeGroup(name, parts: true) } label: { Label("删除分组和部件", systemImage: "trash") }
                    .disabled(row.count == 0)
            }
        }
    }

    private func toggleGroup(_ name: String) {
        if studio.openPartGroups.remove(name) == nil { studio.openPartGroups.insert(name) }
    }

    // MARK: 新建与改名

    private func startGroup(_ parts: [ScenePartID]) { if let name = studio.newGroup(parts) { startRename(name) } }

    private func startRename(_ name: String) {
        renameText = name
        renaming = name
        DispatchQueue.main.async { renameFocus = true }
    }
    private func finishRename() {
        guard let name = renaming else { return }
        renaming = nil
        studio.renameGroup(name, to: renameText)
    }

    // MARK: 选中

    /// 单击选一个，按住 ⌘ 逐个加减，按住 ⇧ 选一段
    private func tapPart(_ p: ScenePartID, _ rows: [SceneOutlineRow]) {
        let keys = NSEvent.modifierFlags, parts = rows.compactMap(\.part)
        if keys.contains(.command) {
            if studio.markedParts.isEmpty, let now = studio.part { studio.markedParts = [now] }
            if studio.markedParts.remove(p) == nil { studio.markedParts.insert(p) }
        } else if keys.contains(.shift), let now = studio.part, let a = parts.firstIndex(of: now), let b = parts.firstIndex(of: p) {
            studio.markedParts = Set(parts[min(a, b)...max(a, b)])
        } else {
            studio.markedParts = []
            studio.select(.part(p))
        }
        focused = true
    }

    /// 右键点在一起选中的几个部件上时，菜单对它们都有效
    @ViewBuilder
    private func partMenu(_ p: ScenePartID) -> some View {
        let marked = studio.markedParts
        let parts = marked.count > 1 && marked.contains(p) ? studio.outlineRows.compactMap(\.part).filter(marked.contains) : [p]
        if parts.count == 1 { OutlinerContextMenu(actions: studio.layerActions(.part(p))) }
        if studio.editable {
            if parts.count == 1 { Divider() }
            Button { startGroup(parts) } label: { Label(parts.count > 1 ? "用 \(parts.count) 个部件新建分组" : "新建分组", systemImage: "folder.badge.plus") }
            if !studio.partGroups.isEmpty {
                Menu {
                    ForEach(studio.partGroups, id: \.self) { g in
                        Button { studio.move(parts, to: g) } label: { Text(verbatim: g) }
                            .disabled(parts.allSatisfy { studio.group(of: $0) == g })
                    }
                } label: { Label("移入分组", systemImage: "folder") }
            }
            if parts.contains(where: { !studio.group(of: $0).isEmpty }) {
                Button { studio.move(parts, to: "") } label: { Label("移出分组", systemImage: "folder.badge.minus") }
            }
            if parts.count > 1 {
                Divider()
                Button(role: .destructive) { studio.deleteParts(parts) } label: { Label("删除 \(parts.count) 个部件", systemImage: "trash") }
            }
        }
    }

    // MARK: 拖动

    private func dragGesture(_ parts: [ScenePartID], title: String, symbol: String) -> some Gesture {
        DragGesture(minimumDistance: 4, coordinateSpace: .global)
            .updating($pressing) { _, on, _ in on = true }
            .onChanged { g in
                guard canDragParts, renaming == nil else { return }
                let rows = partRows.compactMap { r in frames.rows[r.id].map { (row: r, frame: $0) } }
                // 横着拖出大纲就是不放了
                let inside = frames.list.insetBy(dx: -24, dy: 0).minX...frames.list.insetBy(dx: -24, dy: 0).maxX ~= g.location.x
                drag = OutlineDragState(parts: parts, title: title, symbol: symbol, at: g.location,
                                        drop: inside ? OutlineDrop.at(g.location.y, rows: rows) : nil)
            }
            .onEnded { _ in
                let state = drag
                drag = nil
                if let state, let at = state.drop { studio.drop(state.parts, at) }
            }
    }

    /// 靠近上下边时往那边滚，露出一行是一行
    func scrollWhileDragging(_ reader: ScrollViewProxy) async {
        while !Task.isCancelled, let y = drag?.at.y {
            let rows = partRows, seen = rows.indices.filter { i in
                frames.rows[rows[i].id].map { $0.midY > frames.list.minY && $0.midY < frames.list.maxY } == true
            }
            func id(_ r: SceneOutlineRow) -> AnyHashable { r.part.map { AnyHashable(CanvasTarget.part($0)) } ?? AnyHashable(r.id) }
            if y < frames.list.minY + 22, let i = seen.first, i > 0 { reader.scrollTo(id(rows[i - 1]), anchor: .top) }
            else if y > frames.list.maxY - 22, let i = seen.last, i + 1 < rows.count { reader.scrollTo(id(rows[i + 1]), anchor: .bottom) }
            try? await Task.sleep(for: .milliseconds(90))
        }
    }

    /// 跟着指针的小牌子
    @ViewBuilder
    var dragBadge: some View {
        if let drag {
            GeometryReader { box in
                let origin = box.frame(in: .global).origin
                Label { Text(verbatim: drag.title) } icon: { Image(systemName: drag.symbol) }
                    .font(.system(size: 11.5, weight: .medium))
                    .padding(.horizontal, 9)
                    .frame(height: 24)
                    .background(.regularMaterial, in: RoundedRectangle(cornerRadius: 6))
                    .overlay(RoundedRectangle(cornerRadius: 6).strokeBorder(SyzygyTheme.accent.opacity(0.5)))
                    .shadow(color: .black.opacity(0.25), radius: 6, y: 2)
                    .opacity(drag.drop == nil ? 0.5 : 1)
                    .fixedSize()
                    .offset(x: drag.at.x - origin.x + 10, y: drag.at.y - origin.y + 8)
            }
            .allowsHitTesting(false)
        }
    }
}

/// 行与行、行与两侧的间距
struct OutlineRowStyle: ViewModifier {
    var gap: CGFloat = 1, side: CGFloat = 6
    func body(content: Content) -> some View {
        content
            .frame(maxWidth: .infinity, alignment: .leading)
            .padding(.vertical, gap)
            .padding(.horizontal, side)
    }
}

/// 记下这一行的位置，拖到它旁边时画一条线
private struct OutlineSlot: ViewModifier {
    let row: SceneOutlineRow
    let last: Bool
    let drag: OutlineDragState?
    let frames: OutlineFrames

    private var line: Alignment? {
        switch drag?.drop {
        case .beside(row.id, let above): above ? .top : .bottom
        case .bottom where last: .bottom
        default: nil
        }
    }

    func body(content: Content) -> some View {
        content
            .onGeometryChange(for: CGRect.self) { $0.frame(in: .global) } action: { frames.rows[row.id] = $0 }
            .onDisappear { frames.rows[row.id] = nil }
            .overlay(alignment: line ?? .top) {
                if let line {
                    Capsule().fill(SyzygyTheme.accent).frame(height: 2)
                        .padding(.leading, row.group.isEmpty || row.kind == .group || drag?.drop == .bottom ? 4 : 22)
                        .offset(y: line == .top ? -2 : 2)
                }
            }
    }
}
