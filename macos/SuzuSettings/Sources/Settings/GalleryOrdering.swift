import Foundation

/// 画廊列表的一项：本地外观或本地还没有的在线外观
enum GalleryEntry: Identifiable {
    case local(GalleryThemeItem, key: String)
    case online(GalleryCatalog.Theme)

    /// 位置键。画廊来的外观不论在本地还是在线都用同一个键（G:在线 id），
    /// 所以下载、删除前后占的是同一个位置；其余本地外观用 L:本地 id
    var id: String {
        switch self {
        case .local(_, let key): return key
        case .online(let theme): return "G:" + theme.id
        }
    }
}

/// 本地与在线外观合在一个列表里，位置在本次打开期间保持稳定：
/// - slots 是上一次显示的顺序，每个位置记着具体是哪一项；
/// - 在线外观下载后、画廊外观删除后（又变回在线外观）都留在原位；
/// - 新导入、新保存的本地外观（slots 里没有）排在最前；
/// - 新出现的在线外观按发布时间从新到旧插进来，和本地外观的加入时间比，没写时间的排在最后；
/// - 拖拽排序由 ThemeLibraryStore.moveItem 同步改 slots。
enum GalleryOrdering {
    static func key(_ item: GalleryThemeItem) -> String {
        if let g = item.meta.galleryId { return "G:" + g }
        return "L:" + item.id
    }

    /// 各本地外观的位置键；两份外观来自同一个在线外观时（手动复制过），后一份改用 L:本地 id，免得键重复
    static func keys(_ locals: [GalleryThemeItem]) -> [String] {
        var seen = Set<String>()
        return locals.map { item in
            let k = key(item)
            return seen.insert(k).inserted ? k : "L:" + item.id
        }
    }

    static func merge(slots: [String], locals: [GalleryThemeItem], remote: [GalleryCatalog.Theme]) -> [GalleryEntry] {
        let localKeys = keys(locals)
        var localByKey: [String: GalleryThemeItem] = [:]
        for (item, k) in zip(locals, localKeys) { localByKey[k] = item }
        let remoteByKey = Dictionary(remote.map { ("G:" + $0.id, $0) }, uniquingKeysWith: { a, _ in a })
        let slotted = Set(slots)
        var out: [GalleryEntry] = zip(locals, localKeys).filter { !slotted.contains($0.1) }.map { .local($0.0, key: $0.1) }
        var placed = Set(out.map(\.id))
        for k in slots where !placed.contains(k) {
            if let item = localByKey[k] {
                out.append(.local(item, key: k))
                placed.insert(k)
            } else if let theme = remoteByKey[k] {
                out.append(.online(theme))
                placed.insert(k)
            }
        }
        let rest = remote.filter { !placed.contains("G:" + $0.id) }.enumerated()
            .sorted { ($1.element.publishedDate, $0.offset) < ($0.element.publishedDate, $1.offset) }   // 同一天的保持索引里的先后
        for (_, theme) in rest {
            let published = theme.publishedDate
            let at = published == .distantPast ? nil : out.firstIndex { time(of: $0) < published }
            out.insert(.online(theme), at: at ?? out.endIndex)
        }
        return out
    }

    private static func time(of entry: GalleryEntry) -> Date {
        switch entry {
        case .local(let item, _): return item.meta.createdAt
        case .online(let theme): return theme.publishedDate
        }
    }
}
