import Foundation

/// 画廊列表的一项：本地外观或本地还没有的在线外观
enum GalleryEntry: Identifiable {
    case local(GalleryThemeItem)
    case online(GalleryCatalog.Theme)

    var id: String {
        switch self {
        case .local(let item): return "L:" + item.id
        case .online(let theme): return "O:" + theme.id
        }
    }
}

/// 本地与在线外观合在一个列表里，位置在本次打开期间保持稳定：
/// - slots 是上一次显示的顺序（"L:本地 id" / "O:在线 id"）。本地的位置按 slots 依次填入当前本地顺序，
///   所以拖拽排序照常生效；
/// - 在线外观下载完成后变成本地外观，占回它原来那个 "O:" 位置，不会跳到最前或最后；
/// - 新导入、新保存的本地外观（slots 里没有）排在最前，新出现的在线外观排在最后。
enum GalleryOrdering {
    static func merge(slots: [String], locals: [GalleryThemeItem], remote: [GalleryCatalog.Theme]) -> [GalleryEntry] {
        let remoteById = Dictionary(remote.map { ($0.id, $0) }, uniquingKeysWith: { a, _ in a })
        let slotted = Set(slots)
        // 刚下载的：在线位置还在，但已经变成本地外观
        var adopted: [String: GalleryThemeItem] = [:]
        for item in locals where !slotted.contains("L:" + item.id) {
            if let g = item.meta.galleryId, slotted.contains("O:" + g), remoteById[g] == nil { adopted[g] = item }
        }
        let adoptedIds = Set(adopted.values.map(\.id))
        let fresh = locals.filter { !slotted.contains("L:" + $0.id) && !adoptedIds.contains($0.id) }
        var queue = locals.filter { slotted.contains("L:" + $0.id) }[...]
        var out: [GalleryEntry] = fresh.map { .local($0) }
        var placed = Set<String>()
        for key in slots {
            if key.hasPrefix("L:") {
                if let next = queue.popFirst() { out.append(.local(next)) }
            } else {
                let g = String(key.dropFirst(2))
                if let item = adopted[g] {
                    out.append(.local(item))
                } else if let theme = remoteById[g], !placed.contains(g) {
                    out.append(.online(theme))
                    placed.insert(g)
                }
            }
        }
        out.append(contentsOf: queue.map { .local($0) })
        out.append(contentsOf: remote.filter { !placed.contains($0.id) }.map { .online($0) })
        return out
    }
}
