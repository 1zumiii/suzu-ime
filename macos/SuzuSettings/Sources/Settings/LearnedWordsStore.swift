import Foundation

struct LearnedWord: Decodable, Identifiable, Sendable {
    let code: String
    let pinyin: String
    let text: String
    let count: Int
    let day: Int

    /// 也是删除时传给核心的一行
    var id: String { "\(code)\t\(text)" }
}

struct LearnedDay: Decodable, Hashable, Sendable {
    let day: Int
    let count: Int
}

/// 日期写成 20261224 这样的整数，0 为不知道
enum LearnedDate {
    static func number(daysAgo: Int, now: Date = Date()) -> Int {
        let date = Calendar(identifier: .gregorian).date(byAdding: .day, value: -daysAgo, to: now) ?? now
        let c = Calendar(identifier: .gregorian).dateComponents([.year, .month, .day], from: date)
        return (c.year ?? 0) * 10000 + (c.month ?? 0) * 100 + (c.day ?? 0)
    }

    static func title(_ day: Int, now: Date = Date()) -> String {
        if day == 0 { return String(localized: "日期未知") }
        if day == number(daysAgo: 0, now: now) { return String(localized: "今天") }
        if day == number(daysAgo: 1, now: now) { return String(localized: "昨天") }
        let month = day / 100 % 100, date = day % 100
        if day / 10000 == number(daysAgo: 0, now: now) / 10000 { return String(localized: "\(month)月\(date)日") }
        return String(localized: "\(String(day / 10000))年\(month)月\(date)日")
    }
}

enum LearnedRange: Hashable {
    case all, recent(Int), day(Int)

    /// 今天算第一天；核心把日期未知的当作第 0 天
    var bounds: (from: Int, to: Int) {
        switch self {
        case .all: return (0, 0)
        case .recent(let days): return (LearnedDate.number(daysAgo: days - 1), 0)
        case .day(let day): return day == 0 ? (0, 1) : (day, day)
        }
    }

    var title: String {
        switch self {
        case .all: return String(localized: "全部日期")
        case .recent(let days): return String(localized: "最近 \(days) 天")
        case .day(let day): return LearnedDate.title(day)
        }
    }
}

struct LearnedFilter: Hashable {
    enum Sort: Int32 { case recent = 0, count = 1 }

    var query = ""
    var range = LearnedRange.all
    var sort = Sort.recent

    /// 换了排序，选中的还在；换了范围或关键词就不算数了
    func sameWords(_ other: LearnedFilter) -> Bool { query == other.query && range == other.range }
}

/// 选中的词。全选时只记不要的，没有加载出来的也算在内
struct LearnedSelection: Equatable {
    private(set) var all = false
    private(set) var marked: Set<String> = []    // all 时是没选的，否则是选了的

    func contains(_ id: String) -> Bool { marked.contains(id) != all }
    func count(total: Int) -> Int { all ? max(0, total - marked.count) : marked.count }
    /// 没加筛选又一条不留，就是要清空重来。不能当成逐条删除：删过的词以后不再学习
    func isEverything(in filter: LearnedFilter) -> Bool { all && marked.isEmpty && filter.sameWords(LearnedFilter()) }

    mutating func set(_ ids: some Sequence<String>, _ on: Bool) {
        if on != all { marked.formUnion(ids) } else { marked.subtract(ids) }
    }
    mutating func setAll(_ on: Bool) {
        all = on
        marked = []
    }
}

@MainActor
final class LearnedWordsStore: ObservableObject {
    private struct Page: Decodable, Sendable {
        let entries: [LearnedWord]
        let days: [LearnedDay]
        let activity: [LearnedDay]
        let total: Int
        let all_total: Int
    }
    private struct Failure: Decodable, Sendable { let error: String? }

    @Published private(set) var entries: [LearnedWord] = []
    @Published private(set) var days: [LearnedDay] = []
    /// 每天学了多少次，不受筛选影响
    @Published private(set) var activity: [LearnedDay] = []
    @Published private(set) var total = 0
    @Published private(set) var allTotal = 0
    @Published private(set) var loading = false
    @Published private(set) var busy = false
    @Published private(set) var error: String?
    @Published var selection = LearnedSelection()

    private let userDataDir: URL
    private var filter = LearnedFilter()
    private var latest = 0

    init(userDataDir: URL) { self.userDataDir = userDataDir }

    var hasMore: Bool { entries.count < total }
    var selectedCount: Int { selection.count(total: total) }
    var selectedEverything: Bool { selection.isEverything(in: filter) }
    /// 词删光了也可能还有学习记录和“不再学习”的词，仍然可以清空
    var canClear: Bool { !busy && (allTotal > 0 || !activity.isEmpty) }

    func load(_ next: LearnedFilter) {
        if !next.sameWords(filter) { selection = LearnedSelection() }
        filter = next
        fetch(append: false, limit: 100)
    }

    func loadMore() {
        if !loading && hasMore { fetch(append: true, limit: 100) }
    }

    func remove(_ word: LearnedWord) {
        change(request("user_dict.phrases.remove", items: word.id)) { $0.selection.set([word.id], false) }
    }

    func removeSelected() {
        let items = selection.marked.joined(separator: "\n")
        change(request(selection.all ? "user_dict.phrases.remove_matching" : "user_dict.phrases.remove", items: items)) { $0.selection = LearnedSelection() }
    }

    func clear() {
        change(request("user_dict.phrases.clear")) { $0.selection = LearnedSelection() }
    }

    private func request(_ action: String, items: String? = nil, offset: Int = 0, limit: Int = 100) -> UserDictControlIPC.Request {
        let b = filter.range.bounds
        return .init(action: action, query: filter.query, offset: Int32(offset), limit: Int32(limit),
                     day_from: Int32(b.from), day_to: Int32(b.to), sort: filter.sort.rawValue, items: items)
    }

    private func fetch(append: Bool, limit: Int) {
        latest += 1
        let mine = latest
        loading = true
        send(request("user_dict.phrases.list", offset: append ? entries.count : 0, limit: limit)) { store, status, json in
            guard mine == store.latest else { return }
            store.loading = false
            guard status == 0, let page = try? JSONDecoder().decode(Page.self, from: json) else {
                store.error = Self.message(json) ?? String(localized: "读取失败，请稍后重试。")
                return
            }
            store.error = nil
            store.total = page.total
            store.allTotal = page.all_total
            store.days = page.days
            store.activity = page.activity
            store.entries = append ? store.entries + page.entries : page.entries
        }
    }

    /// 改完留在原来的位置：已经加载出来多少，就重新读多少
    private func change(_ req: UserDictControlIPC.Request, _ done: @escaping @MainActor @Sendable (LearnedWordsStore) -> Void) {
        guard !busy else { return }
        busy = true
        send(req) { store, status, json in
            store.busy = false
            if status == 0 { done(store) }
            store.fetch(append: false, limit: min(1000, max(100, store.entries.count)))
            if status != 0 { store.error = Self.message(json) ?? String(localized: "没有删除成功，请稍后重试。") }
        }
    }

    private func send(_ req: UserDictControlIPC.Request, _ done: @escaping @MainActor @Sendable (LearnedWordsStore, Int32, Data) -> Void) {
        let dir = userDataDir
        Task.detached(priority: .userInitiated) { [weak self] in
            let status: Int32, json: Data
            switch UserDictControlIPC.send(request: req, userDataDir: dir) {
            case .success(let r): (status, json) = (r.status, Data(r.json.utf8))
            case .failure(let e): (status, json) = (-1, (try? JSONEncoder().encode(["error": e.localizedDescription])) ?? Data())
            }
            guard let self else { return }
            await done(self, status, json)
        }
    }

    private static func message(_ json: Data) -> String? { (try? JSONDecoder().decode(Failure.self, from: json))?.error }
}
