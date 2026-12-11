import Foundation

/// 编辑之后光标前文字的内存推算，不读宿主。读到的宿主快照只覆盖光标前最多 limit 个 UTF-16 单元。
enum HostTextEstimate {
    /// 上屏：文字插在光标处（有选区时替换选区，快照本来就只到选区开头）。
    static func commit(_ before: String, _ text: String, limit: Int) -> String {
        var result = before + text
        while result.utf16.count > limit, !result.isEmpty { result.removeFirst() }
        return result
    }

    /// 普通退格，选区已收拢：删掉最后一个字。最后一个字由多个码位组成（组合表情、附加符号等）时，
    /// 各应用一次删掉多少不一致，返回 nil 表示无法推算。
    static func deleteBackward(_ before: String) -> String? {
        guard let last = before.last else { return before }
        guard last.unicodeScalars.count == 1 else { return nil }
        return String(before.dropLast())
    }
}

/// 读取线程看到的光标前文字及其来源，纯内存，不读宿主。HostContextReader 在锁内持有它。
struct HostSnapshotState: Sendable {
    /// 光标前文字；nil 表示不知道
    private(set) var text: String?
    /// 选区是否收拢；nil 表示不知道
    private(set) var collapsed: Bool?
    /// 本次激活里读到过宿主文字。读得到的宿主里，选区未知不能当作收拢
    private(set) var readable = false
    /// 每采纳一份宿主样本加一，上屏前冻结，用来判断插入前后有没有新样本
    private(set) var published: UInt64 = 0
    /// 推算过、宿主可能还没反映的各层旧文字（连按退格时有多层）
    private var pendingBases: [String] = []
    private var pendingUntil: UInt64 = 0
    private static let maxPending = 16

    /// 普通退格或 Delete 前的选区：读得到的宿主里没读到选区，同选区非空一样无法推算
    var selectionKnownEmpty: Bool {
        collapsed == true || (collapsed == nil && !readable)
    }

    /// 在内存里推算一次编辑，返回推算结果；nil 表示无法推算，已清空
    mutating func estimate(now: UInt64, window: UInt64, _ next: (String, Bool?) -> String?) -> String? {
        guard let before = text, let after = next(before, collapsed) else {
            clear()
            return nil
        }
        pendingBases.append(before)
        if pendingBases.count > Self.maxPending { pendingBases.removeFirst() }
        pendingUntil = now + window
        text = after
        collapsed = true
        return after
    }

    /// 上屏：只在冻结之后没有采纳过新样本时，从冻结时的文字推算一次。
    /// 期间宿主样本可能已含上屏文字，不再拼接，清空等重读。不看文字后缀：用户可能就是连打两个同样的词
    mutating func commit(_ committed: String, since frozen: UInt64, limit: Int, now: UInt64, window: UInt64) -> String? {
        guard published == frozen else {
            clear()
            return nil
        }
        return estimate(now: now, window: window) { before, _ in HostTextEstimate.commit(before, committed, limit: limit) }
    }

    /// 采纳一份宿主样本。返回 false 表示是推算之前某一层的旧文字（宿主还没反映编辑），忽略
    mutating func accept(_ read: (text: String, collapsed: Bool)?, sameFocus: Bool, now: UInt64) -> Bool {
        if let read, sameFocus, now < pendingUntil, read.text != text, pendingBases.contains(read.text) {
            return false
        }
        pendingBases.removeAll()
        if read != nil { readable = true }
        text = read?.text
        collapsed = read?.collapsed
        published &+= 1
        return true
    }

    mutating func clear() {
        text = nil
        collapsed = nil
        pendingBases.removeAll()
    }
}
