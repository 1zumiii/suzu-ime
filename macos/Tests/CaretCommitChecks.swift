import CoreGraphics
import Foundation
import os

/// 光标换词：宿主只让设置选区、不接受写入（如微信）时，替换改走上屏通道
enum CaretCommitChecks {
    struct Failure: Error, CustomStringConvertible { let description: String }

    static func run() throws {
        let queue = DispatchQueue(label: "suzu.test.caret-commit")
        let source = FakeCaretSource()
        let text = "该爽完了"
        let swap = NSRange(location: 2, length: 1)
        source.set(text, caret: 2)
        source.setReadOnlySelection(true)
        let tracker = CaretTracker(source: source, executor: QueueExecutor(queue: queue), inputWindowMs: 0, moved: { _ in })
        tracker.start()
        for _ in 0..<50 where tracker.currentEpoch == 0 { usleep(10_000); queue.sync {} }
        queue.sync {}
        let results = OSAllocatedUnfairLock(initialState: [String]())
        func replace(_ commit: CaretTracker.Commit?) {
            tracker.replace(epoch: tracker.currentEpoch, caret: 2, range: swap, original: "完", with: "玩", withinMs: 5000,
                            commit: commit) { r in results.withLock { $0.append("\(r)") } }
            queue.sync {}
            queue.sync {}
        }
        func check(_ ok: Bool, _ what: String) throws {
            guard ok else { throw Failure(description: "\(what)：\(source.string) \(results.withLock { $0 })") }
        }
        replace { owned, _ in if owned() { source.type("玩") } }
        try check(source.string == "该爽玩了" && source.currentSelection == NSRange(location: 3, length: 0), "Commit replaces the selected word")
        source.set(text, caret: 2)
        replace { owned, giveUp in
            tracker.noteInput()
            if owned() { source.type("玩") } else { giveUp() }
        }
        try check(source.string == text && source.currentSelection == NSRange(location: 2, length: 0),
                  "A key press before committing stops the replacement and deselects the word")
        source.set(text, caret: 2)
        replace { _, giveUp in
            source.type("x")                     // 那个键已经写进宿主：不再动光标
            giveUp()
        }
        try check(source.string == "该爽x了" && source.currentSelection == NSRange(location: 3, length: 0), "Text typed over the word is left alone")
        source.set(text, caret: 2)
        replace { _, giveUp in
            source.setSelection(NSRange(location: 4, length: 0))
            giveUp()
        }
        try check(source.currentSelection == NSRange(location: 4, length: 0), "A caret moved by the user is left alone")
        // 宿主接受写入时照旧直接写，不走上屏通道
        source.set(text, caret: 2)
        source.setReadOnlySelection(false)
        replace { _, _ in source.type("错") }
        try check(source.string == "该爽玩了", "A writable host is still written directly")
        try check(results.withLock { $0 } == ["handedOver", "handedOver", "handedOver", "handedOver", "replaced"], "Results tell the two paths apart")
        // 选词的数字漏进了宿主（Qt 5）：连它一起换掉；没漏进去、漏进去的不是它时分别照常替换和放弃
        source.setReadOnlySelection(true)
        func choose(caret: Int, range: NSRange, original: String, leak: String, _ want: String, _ what: String) throws {
            source.set(text, caret: caret)
            tracker.replace(epoch: tracker.currentEpoch, caret: caret, range: range, original: original, with: "玩", typed: "1",
                            withinMs: 5000, commit: { owned, _ in if owned() { source.type("玩") } }) { _ in }
            source.type(leak)
            usleep(120_000)
            queue.sync {}
            try check(source.string == want, what)
        }
        try choose(caret: 2, range: swap, original: "完", leak: "1", "该爽玩了", "A leaked digit is replaced with the word")
        try choose(caret: 2, range: NSRange(location: 1, length: 2), original: "爽完", leak: "1", "该玩了", "A leaked digit inside the range")
        try choose(caret: 2, range: swap, original: "完", leak: "", "该爽玩了", "Nothing leaked")
        try choose(caret: 2, range: swap, original: "完", leak: "2", "该爽2完了", "Other text at the caret stops the replacement")
        tracker.stop()
        try wake(queue)
    }

    /// Firefox：激活时辅助功能还没开好，只找到读不出文字的外层或什么也没找到；用户移动光标时再找一次就能读到
    private static func wake(_ queue: DispatchQueue) throws {
        for (slow, first) in [(true, FakeCaretSource.Answer.none), (false, .none), (true, .value)] {
            let source = FakeCaretSource(wakesSlowly: slow)
            source.set("该爽完了", caret: 2)
            source.answer(refocus: [first])
            let changes = OSAllocatedUnfairLock(initialState: 0)
            let tracker = CaretTracker(source: source, executor: QueueExecutor(queue: queue), inputWindowMs: 0, moved: { _ in },
                                       focusChanged: { changes.withLock { $0 += 1 } })
            tracker.start()
            for _ in 0..<50 where tracker.currentEpoch == 0 { usleep(10_000); queue.sync {} }
            queue.sync {}
            let read = OSAllocatedUnfairLock(initialState: "")
            tracker.readContext(before: 8, after: 8) { r in
                if case .context(let c) = r { read.withLock { $0 = c.before + "|" + c.after } }
            }
            for _ in 0..<3 { queue.sync {} }
            guard read.withLock({ $0 }) == (slow ? "该爽|完了" : ""), changes.withLock({ $0 }) == 0 else {
                throw Failure(description: "Looking for the field again, slow=\(slow): \(read.withLock { $0 })")
            }
            // 能读到之后每次换词都要重新找，不能沿用上一次找到的元素
            let before = source.refocuses
            tracker.readContext(before: 8, after: 8) { _ in }
            for _ in 0..<3 { queue.sync {} }
            guard source.refocuses == before + (slow ? 1 : 0) else { throw Failure(description: "Refocus before every swap, slow=\(slow)") }
            tracker.stop()
        }
    }
}

/// 可控制返回时机的假读取器：文档、选区、失败与阻塞都由测试设置
final class FakeCaretSource: CaretSource, @unchecked Sendable {
    enum Answer: Sendable { case value, none, failed }

    private struct Doc: Sendable {
        var text: [UInt16] = []
        var selection: NSRange? = NSRange(location: 0, length: 0)
        var failing = false
        var failInsert = false
        var failBounds = false
        var readOnlySelection = false
        /// 下一次设置选区：applied 时宿主照样选中，但回答超时；thenFailReads 时之后的读取全部失败
        var selectFault: (applied: Bool, thenFailReads: Bool)?
        /// 下一次写入：宿主照样写入，但回答超时
        var insertFaultApplied = false
        var holdNext = false
        var replaced: [String] = []
        var selects = 0
        /// 第一步（设置选区）成功之后、第二步之前执行一次，模拟这段时间里用户的操作
        var betweenSteps: (@Sendable () -> Void)?
        /// 依次作为 start、refocus 的回答；用完后 start 回答 value，refocus 按 failing
        var startAnswers: [Answer] = []
        var refocusAnswers: [Answer] = []
        var refocuses = 0
    }

    private let doc = OSAllocatedUnfairLock(initialState: Doc())
    private let gate = DispatchSemaphore(value: 0)
    let entered = DispatchSemaphore(value: 0)
    var onEvent: ((CaretEvent) -> Void)?
    let wakesSlowly: Bool

    init(wakesSlowly: Bool = false) { self.wakesSlowly = wakesSlowly }

    func set(_ text: String, caret: Int?) {
        let units = Array(text.utf16)
        doc.withLock {
            $0.text = units
            $0.selection = caret.map { NSRange(location: $0, length: 0) }
        }
    }

    func setSelection(_ range: NSRange) { doc.withLock { $0.selection = range } }

    func setFailing(_ failing: Bool) { doc.withLock { $0.failing = failing } }

    func setFailInsert(_ fail: Bool) { doc.withLock { $0.failInsert = fail } }

    /// 可以设置选区，但不接受写入
    func setReadOnlySelection(_ on: Bool) { doc.withLock { $0.readOnlySelection = on } }
    func canInsert() -> Bool { doc.withLock { !$0.readOnlySelection } }

    /// 只有取锚点（bounds）一直超时，其他读取正常
    func setFailBounds(_ fail: Bool) { doc.withLock { $0.failBounds = fail } }

    /// 模拟用户在宿主里打字：在当前选区处写入 text（有选区时替换选区，正如真实宿主）
    func type(_ text: String) {
        let units = Array(text.utf16)
        doc.withLock {
            guard let sel = $0.selection else { return }
            $0.text.replaceSubrange(sel.location..<sel.location + sel.length, with: units)
            $0.selection = NSRange(location: sel.location + units.count, length: 0)
        }
    }

    func betweenSteps(_ work: @escaping @Sendable () -> Void) { doc.withLock { $0.betweenSteps = work } }

    func faultSelect(applied: Bool, thenFailReads: Bool) {
        doc.withLock { $0.selectFault = (applied, thenFailReads) }
    }

    func faultInsert(applied: Bool) { doc.withLock { $0.insertFaultApplied = applied } }

    func answer(start: [Answer] = [], refocus: [Answer] = []) {
        doc.withLock {
            $0.startAnswers = start
            $0.refocusAnswers = refocus
        }
    }

    /// 下一次读取停在宿主里，直到 release
    func hold() { doc.withLock { $0.holdNext = true } }

    func release() { gate.signal() }

    var replaced: [String] { doc.withLock { $0.replaced } }
    var string: String { doc.withLock { String(decoding: $0.text, as: UTF16.self) } }
    var currentSelection: NSRange? { doc.withLock { $0.selection } }
    var refocuses: Int { doc.withLock { $0.refocuses } }
    var selects: Int { doc.withLock { $0.selects } }

    private func current() -> Doc {
        let hold = doc.withLock { d -> Bool in
            let h = d.holdNext
            d.holdNext = false
            return h
        }
        if hold {
            entered.signal()
            gate.wait()
        }
        return doc.withLock { $0 }
    }

    private static func probe(_ answer: Answer) -> CaretProbe<Void> {
        switch answer {
        case .value: return .value(())
        case .none: return .none
        case .failed: return .failed
        }
    }

    func start() -> CaretProbe<Void> {
        let answer = doc.withLock { d -> Answer in d.startAnswers.isEmpty ? .value : d.startAnswers.removeFirst() }
        return Self.probe(answer)
    }

    func refocus() -> CaretProbe<Void> {
        let scripted = doc.withLock { d -> Answer? in d.refocuses += 1; return d.refocusAnswers.isEmpty ? nil : d.refocusAnswers.removeFirst() }
        if let scripted { return Self.probe(scripted) }
        return current().failing ? .failed : .value(())
    }

    func caret() -> CaretProbe<Int> {
        let d = current()
        if d.failing { return .failed }
        guard let sel = d.selection, sel.length == 0 else { return .none }
        return .value(sel.location)
    }

    func selection() -> CaretProbe<NSRange> {
        let d = current()
        if d.failing { return .failed }
        guard let sel = d.selection else { return .none }
        return .value(sel)
    }

    func length() -> CaretProbe<Int> {
        let d = current()
        return d.failing ? .failed : .value(d.text.count)
    }

    func text(_ range: NSRange) -> CaretProbe<String> {
        let d = current()
        if d.failing { return .failed }
        guard range.location >= 0, range.length >= 0, range.location + range.length <= d.text.count else { return .none }
        return .value(String(decoding: d.text[range.location..<range.location + range.length], as: UTF16.self))
    }

    func bounds(_ range: NSRange) -> CaretProbe<CGRect> {
        let d = current()
        return d.failing || d.failBounds ? .failed : .value(CGRect(x: Double(range.location) * 10, y: 0, width: 10, height: 20))
    }

    func select(_ range: NSRange) -> CaretProbe<Void> {
        let d = current()
        if d.failing { return .failed }
        guard range.location >= 0, range.length >= 0, range.location + range.length <= d.text.count else { return .none }
        let faulted = doc.withLock { doc -> Bool in
            guard let fault = doc.selectFault else { return false }
            doc.selectFault = nil
            if fault.applied {
                doc.selection = range
                doc.selects += 1
            }
            if fault.thenFailReads { doc.failing = true }
            return true
        }
        if faulted { return .failed }
        let hook = doc.withLock { doc -> (@Sendable () -> Void)? in
            doc.selection = range
            doc.selects += 1
            let hook = range.length > 0 ? doc.betweenSteps : nil
            if hook != nil { doc.betweenSteps = nil }
            return hook
        }
        hook?()
        return .value(())
    }

    func insert(_ text: String) -> CaretProbe<Void> {
        let d = current()
        if d.failing || d.failInsert { return .failed }
        guard let sel = d.selection else { return .none }
        let units = Array(text.utf16)
        let faulted = doc.withLock { doc -> Bool in
            doc.text.replaceSubrange(sel.location..<sel.location + sel.length, with: units)
            doc.selection = NSRange(location: sel.location + units.count, length: 0)
            doc.replaced.append(text)
            let f = doc.insertFaultApplied
            doc.insertFaultApplied = false
            return f
        }
        return faulted ? .failed : .value(())
    }

    func stop() {}
}
