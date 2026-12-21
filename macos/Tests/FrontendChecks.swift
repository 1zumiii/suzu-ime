import AppKit
import Carbon
import MachO
import os

@main
struct FrontendChecks {
    static func main() throws {
        let arguments = CommandLine.arguments
        if arguments.count == 4, arguments[1] == "--wait-for-term" {
            try waitForTermination(shared: arguments[2], user: arguments[3])
            return
        }
        try check(arguments.count == 2, "Expected a scratch directory")
        let root = URL(fileURLWithPath: arguments[1]).appendingPathComponent(UUID().uuidString)
        defer { try? FileManager.default.removeItem(at: root) }
        try keys(); try geometry(); try MirrorChecks.run()
        try SkinChecks.run(in: root.appendingPathComponent("skin"))
        try composition()
        try hostEstimate()
        try badges()
        try caretTracker()
        let shared = try fixture(in: root)
        try rime(shared: shared, user: root.appendingPathComponent("user"))
        try termination(shared: shared, user: root.appendingPathComponent("signal"))
        try migration(in: root)
        try updater(in: root)
        try coreSwap(shared: shared, in: root)
        print("Passed: key translation, panel geometry, skins, UTF-16 and host actions, host text estimates, caret tracking, Rime paging and commit, SIGTERM, migration, updater, core swap")
    }

    private struct Failure: LocalizedError {
        let detail: String
        var errorDescription: String? { detail }
    }

    private static func check(_ condition: Bool, _ detail: String) throws {
        if !condition { throw Failure(detail: detail) }
    }

    private static func keys() throws {
        func key(_ code: Int, _ text: String? = nil, flags: NSEvent.ModifierFlags = [],
                 base: String? = nil) -> RimeKey? {
            RimeKeyTranslator.translateKeyDown(UInt16(code), flags: flags, characters: text, unmodified: base)
        }
        try check(key(kVK_ANSI_A, "a") == RimeKey(code: 0x61, modifiers: 0), "ASCII letter")
        try check(key(kVK_ANSI_Slash, "?", flags: .shift, base: "?") == RimeKey(code: 0x3f, modifiers: 1), "Shift punctuation")
        try check(key(kVK_ANSI_J, "\n", flags: .control, base: "j") == RimeKey(code: 0x6a, modifiers: 4), "Control shortcut")
        try check(key(kVK_ANSI_V, "v", flags: .command) == nil, "Pass Command shortcuts through")
        try check(key(kVK_LeftArrow)?.code == 0xff51 && key(kVK_Return)?.code == 0xff0d, "Navigation and return")
        try check(key(kVK_ANSI_KeypadEnter)?.code == 0xff8d && key(kVK_PageDown)?.code == 0xff56, "Keypad and paging")
        try check(key(kVK_ANSI_A, "😀")?.code == 0x0101f600, "Unicode keysym")
        var keys = RimeKeyTranslator()
        // 短按左 Shift（<= 0.35s）且无其他按键：按下不发，松开时补发 press+release 触发切换
        try check(keys.translateModifier(UInt16(kVK_Shift), flags: .shift, now: 10.0).isEmpty, "Shift press deferred")
        try check(keys.translateModifier(UInt16(kVK_Shift), flags: [], now: 10.15) == [
            RimeKey(code: 0xffe1, modifiers: 1),
            RimeKey(code: 0xffe1, modifiers: 1 << 30),
        ], "Short Shift tap emits press+release")
        // Electron/Chromium 按住 Shift 时重复发送相同的 flagsChanged(.shift)：不应误判为松开，也不应破坏短按切换
        try check(keys.translateModifier(UInt16(kVK_Shift), flags: .shift, now: 15.0).isEmpty, "Electron Shift press 1")
        try check(keys.translateModifier(UInt16(kVK_Shift), flags: .shift, now: 15.02).isEmpty, "Electron duplicate Shift press ignored")
        try check(keys.translateModifier(UInt16(kVK_Shift), flags: [], now: 15.15) == [
            RimeKey(code: 0xffe1, modifiers: 1),
            RimeKey(code: 0xffe1, modifiers: 1 << 30),
        ], "Electron short Shift tap still toggles")
        // 长按左 Shift（> 0.35s）松开：不触发语言切换
        try check(keys.translateModifier(UInt16(kVK_Shift), flags: .shift, now: 20.0).isEmpty, "Long Shift press deferred")
        try check(keys.translateModifier(UInt16(kVK_Shift), flags: [], now: 20.5).isEmpty, "Long Shift release suppressed")
        // 按住 Shift 期间打标点（如 ? / !）：松开不触发切换
        try check(keys.translateModifier(UInt16(kVK_Shift), flags: .shift, now: 30.0).isEmpty, "Combo Shift press deferred")
        keys.markModifiersUsed()
        try check(keys.translateModifier(UInt16(kVK_Shift), flags: [], now: 30.1).isEmpty, "Combo Shift release suppressed")
        // 先按 Shift 再按 Command（如 Shift+Command+4 截图热键）时，松开 Shift 不应触发单按释放
        try check(keys.translateModifier(UInt16(kVK_Shift), flags: .shift, now: 40.0).isEmpty, "Chord Shift press")
        _ = keys.translateModifier(UInt16(kVK_Command), flags: [.shift, .command], now: 40.05)
        _ = keys.translateModifier(UInt16(kVK_Command), flags: .shift, now: 40.1)
        try check(keys.translateModifier(UInt16(kVK_Shift), flags: [], now: 40.15).isEmpty, "Chord Shift release suppressed")
        try check(keys.translateModifier(UInt16(kVK_CapsLock), flags: .capsLock, now: 50.0) == [RimeKey(code: 0xffe5, modifiers: 0)], "Caps Lock old mask")
    }

    private static func geometry() throws {
        let left = NSRect(x: -1280, y: -140, width: 1280, height: 900)
        let right = NSRect(x: 0, y: 0, width: 1440, height: 900)
        let anchor = NSRect(x: -16, y: -120, width: 2, height: 18)
        let size = NSSize(width: 260, height: 188)
        let above = PanelPlacement.frame(size: size, anchor: anchor, visible: left, scale: 2)
        try check(PanelPlacement.screenIndex(for: anchor, frames: [left, right]) == 0, "Secondary display")
        try check(left.contains(above) && above.minY > anchor.maxY, "Flip above and clamp at the right edge")
        let top = NSRect(x: 43.2, y: 800, width: 2, height: 18)
        let below = PanelPlacement.frame(size: size, anchor: top, visible: right, scale: 2)
        try check(right.contains(below) && below.maxY < top.minY && below.minX * 2 == 86, "Place below and pixel-align")
        try check(PanelPlacement.screenIndex(for: .zero, frames: [left, right]) == nil, "Invalid host anchor")
    }

    @MainActor
    private static func composition() throws {
        let inline = InlinePresenter()
        let value = InlineComposition(text: "😀 ni", caret: 2, selectedStart: 0, selectedEnd: 2)
        let empty = InlineComposition(text: "", caret: 0, selectedStart: 0, selectedEnd: 0)
        try check(value.rawCaret(at: 2, in: "😀ni") == 4, "A surrogate pair maps to four UTF-8 bytes")
        try check(value.rawCaret(at: 3, in: "😀ni") == 4, "Display-only spaces do not advance the raw caret")
        try check(value.rawCaret(at: 1, in: "😀ni") == nil, "Refuse a position inside a surrogate pair")
        try check(value.rawCaret(at: 2, in: "xiaoni") == nil, "Refuse an ambiguous converted span")
        var calls: [String] = []
        let mark: InlinePresenter.Mark = { text, selection, replacement in
            if let attributed = text as? NSAttributedString {
                calls.append("mark:\(attributed.string):\(selection.location):\(replacement.location):\(replacement.length)")
            } else {
                calls.append("clear")
            }
        }
        let insert: (Any, NSRange) -> Void = { text, range in calls.append("commit:\(text):\(range.location):\(range.length)") }
        inline.apply(commit: nil, composition: value, insert: insert, mark: mark)
        inline.apply(commit: nil, composition: value, insert: insert, mark: mark)
        inline.apply(commit: "你好", composition: empty, insert: insert, mark: mark)
        inline.apply(commit: nil, composition: value, insert: insert, mark: mark)
        inline.clear(mark: mark)
        inline.clear(mark: mark)
        let marked = "mark:😀 ni:2:\(NSNotFound):0"
        try check(calls == [marked, "commit:你好:\(NSNotFound):0", marked, "clear"], "Deduplicate marked text and never clear a new commit")
    }

    private static func hostEstimate() throws {
        try check(HostTextEstimate.commit("今天", "天气", limit: 160) == "今天天气", "Append a commit to the known text")
        try check(HostTextEstimate.commit("abc", "😀", limit: 3) == "c😀", "Keep the newest UTF-16 units")
        try check(HostTextEstimate.deleteBackward("今天天气") == "今天天", "Backspace drops one character")
        try check(HostTextEstimate.deleteBackward("") == "", "Backspace at the start keeps nothing")
        try check(HostTextEstimate.deleteBackward("好👍🏻") == nil, "Emoji with a modifier cannot be estimated")
        try check(HostTextEstimate.deleteBackward("e\u{301}") == nil, "Combining marks cannot be estimated")
        try check(HostTextEstimate.deleteBackward("好😀") == "好", "A single-scalar emoji is one character")

        // 插入期间读取线程交来已含上屏词的样本：不再拼接，清空等重读
        let window: UInt64 = 600
        var raced = HostSnapshotState()
        _ = raced.accept((text: "今天", collapsed: true), sameFocus: true, now: 0)
        let frozen = raced.published
        _ = raced.accept((text: "今天天气", collapsed: true), sameFocus: true, now: 1)
        try check(raced.commit("天气", since: frozen, limit: 160, now: 2, window: window) == nil && raced.text == nil,
                  "A sample taken during the insert stops the append")
        // 用户确实连打两个同样的词：照常拼接
        var twice = HostSnapshotState()
        _ = twice.accept((text: "天气", collapsed: true), sameFocus: true, now: 0)
        let base = twice.published
        try check(twice.commit("天气", since: base, limit: 160, now: 1, window: window) == "天气天气",
                  "Two identical commits in a row both count")
        // 连按退格：宿主回报的是两步之前的文字，仍按推算
        var held = HostSnapshotState()
        _ = held.accept((text: "今天天气", collapsed: true), sameFocus: true, now: 0)
        for _ in 0..<2 { _ = held.estimate(now: 1, window: window) { before, _ in HostTextEstimate.deleteBackward(before) } }
        try check(!held.accept((text: "今天天气", collapsed: true), sameFocus: true, now: 2) && held.text == "今天",
                  "A sample two backspaces behind is ignored")
    }

    private static func badges() throws {
        let font = NSFont.systemFont(ofSize: 13)
        func attachments(_ s: NSAttributedString) -> Int {
            var n = 0
            s.enumerateAttribute(.attachment, in: NSRange(location: 0, length: s.length)) { v, _, _ in if v != nil { n += 1 } }
            return n
        }
        let both = BadgeGlyph.attributed(" ❖ ◇", font: font, color: .black)
        try check(attachments(both) == 1 && !both.string.contains("◇") && !both.string.contains("❖"),
                  "Grammar and Suzu badges merge into one glyph")
        let dim = BadgeGlyph.attributed("❖ ◇\u{FE0E}", font: font, color: .black)
        try check(attachments(dim) == 1 && dim.length == 1, "Dim marker is consumed with the merged glyph")
        let single = BadgeGlyph.attributed(" ◇", font: font, color: .black)
        try check(attachments(single) == 0 && single.string == " ◇", "A single badge stays text")
        let box = BadgeGlyph.diamondBox(font: font)
        try check(box.width > 6 && box.height > 6, "Badge box follows the fallback font")
    }

    /// 光标换词的光标跟踪：用可控制返回时机的假读取器，只测读写时机与计数，不碰真实宿主
    private static func caretTracker() throws {
        try check(!CaretTracker.swappable(Array("你好".unicodeScalars), cursor: 2), "No swap at the end of a sentence")
        try check(!CaretTracker.swappable(Array("你好，".unicodeScalars), cursor: 2), "No swap before punctuation")
        try check(CaretTracker.swappable(Array("你好".unicodeScalars), cursor: 1), "Swap inside Han text")

        let queue = DispatchQueue(label: "suzu.test.caret")
        let clock = OSAllocatedUnfairLock(initialState: UInt64(10_000))
        let moves = OSAllocatedUnfairLock(initialState: [Int]())
        let results = OSAllocatedUnfairLock(initialState: [String]())
        func advance(_ ms: UInt64) { clock.withLock { $0 += ms } }
        // 处理一个通知可能再投递一轮工作，多等几轮
        func drain() { for _ in 0..<4 { queue.sync {} } }
        func settle(_ ms: Int = 120) {
            Thread.sleep(forTimeInterval: Double(ms) / 1000)
            drain()
        }
        @Sendable func record(_ result: CaretTracker.ContextResult) {
            let line: String
            switch result {
            case .context(let c): line = "ctx:\(c.caret)"
            case .noField: line = "nofield"
            case .skipped: line = "skip"
            }
            results.withLock { $0.append(line) }
        }
        func make(_ source: FakeCaretSource) -> CaretTracker {
            CaretTracker(source: source, executor: QueueExecutor(queue: queue), inputWindowMs: 40,
                         now: { clock.withLock { $0 } }, moved: { caret in moves.withLock { $0.append(caret) } })
        }
        func emit(_ source: FakeCaretSource, _ events: [CaretEvent]) {
            queue.async { for e in events { source.onEvent?(e) } }
            drain()
        }

        let text = "我们今天去公园散步吧，天气很好。"
        let source = FakeCaretSource()
        source.set(text, caret: 5)
        let tracker = make(source)
        tracker.start()
        settle()
        try check(tracker.stats.queries > 0 && moves.withLock { $0 }.isEmpty, "Focus pass reads a baseline off the caller")

        // 正常宿主：鼠标把光标移到句中，文字没变 → 触发换词
        source.set(text, caret: 2)
        emit(source, [.selectionChanged])
        try check(moves.withLock { $0 } == [2], "A user caret move still triggers on a normal host")

        // 连续输入（中文上屏、英文直通都一样）：按键窗口内的选区通知一次也不读宿主
        var typed = text
        var caret = 2
        let beforeTyping = tracker.stats
        for _ in 0..<20 {
            tracker.noteInput()
            typed.insert("a", at: typed.index(typed.startIndex, offsetBy: caret))
            caret += 1
            source.set(typed, caret: caret)
            emit(source, [.selectionChanged])
            advance(10)
        }
        var stats = tracker.stats
        try check(stats.queries == beforeTyping.queries, "Typing does not query the host")
        try check(stats.notifications - beforeTyping.notifications == 20 && stats.skippedForInput > beforeTyping.skippedForInput,
                  "Self-caused caret changes are skipped before any read")
        try check(moves.withLock { $0 } == [2], "Typing never triggers a swap")
        // 停手之后只补读一次基准
        advance(100)
        settle()
        stats = tracker.stats
        try check(stats.queries > beforeTyping.queries && stats.queries <= beforeTyping.queries + 3,
                  "One baseline refresh after the typing burst")
        try check(moves.withLock { $0 } == [2], "The baseline refresh does not trigger")

        // 打完字立刻用鼠标移动光标（宿主不把点击交给输入法，只发选区通知）：这次移动不触发，
        // 停手后的补读只建基准，也不补发。这是有意的取舍：宁可漏触发，不打扰输入；
        // 方向键与输入法收到的点击由调用方直接发起换词，不受影响
        tracker.noteInput()
        source.set(typed, caret: 4)
        emit(source, [.selectionChanged])
        advance(100)
        settle()
        try check(moves.withLock { $0 } == [2], "A mouse move right after typing is skipped on purpose, with no late trigger")

        // 打字之后再用鼠标移动光标：照常触发
        source.set(typed, caret: 1)
        emit(source, [.selectionChanged])
        try check(moves.withLock { $0 } == [2, 1], "A caret move after typing triggers")

        // 宿主自己改了光标附近的文字（没有按键）：算编辑，不触发
        typed.insert("b", at: typed.startIndex)
        source.set(typed, caret: 3)
        emit(source, [.selectionChanged])
        try check(moves.withLock { $0 } == [2, 1], "A host-side edit is not a user move")

        // 高频通知合并成一次处理
        let beforeBurst = tracker.stats
        source.set(typed, caret: 6)
        emit(source, Array(repeating: .selectionChanged, count: 10))
        stats = tracker.stats
        try check(stats.notifications - beforeBurst.notifications == 10 && stats.coalesced - beforeBurst.coalesced == 9,
                  "Bursts of notifications coalesce")
        try check(stats.queries - beforeBurst.queries <= 3 && moves.withLock { $0 } == [2, 1, 6],
                  "A coalesced burst reads the host once")

        // 慢宿主：读取未返回期间，调用方的按键路径立即返回；换词读取只保留最新一个
        source.hold()
        tracker.readContext(before: 40, after: 24) { record($0) }
        try check(source.entered.wait(timeout: .now() + 2) == .success, "The slow read started")
        let begin = DispatchTime.now().uptimeNanoseconds
        for _ in 0..<50 {
            tracker.noteInput()
            tracker.setPaused(false)
        }
        tracker.readContext(before: 40, after: 24) { record($0) }
        tracker.readContext(before: 40, after: 24) { record($0) }
        let spentMs = (DispatchTime.now().uptimeNanoseconds - begin) / 1_000_000
        try check(spentMs < 50, "Key handling never waits for a slow host")
        source.release()
        settle()
        try check(results.withLock { $0 } == ["ctx:6", "skip", "ctx:6"], "One read in flight and only the newest pending")
        try check(tracker.stats.contextReads == 3, "Count swap read requests")

        // 焦点切换后，旧焦点上的核对与替换一律作废
        results.withLock { $0.removeAll() }
        tracker.readContext(before: 40, after: 24) { record($0) }
        drain()
        let oldEpoch = tracker.currentEpoch
        emit(source, [.focusChanged])
        settle()
        let placed = OSAllocatedUnfairLock(initialState: [String]())
        tracker.place(epoch: oldEpoch, caret: 6) { p in
            placed.withLock { if case .placed = p { $0.append("placed") } else { $0.append("moved") } }
        }
        let original = String(decoding: Array(typed.utf16)[4..<6], as: UTF16.self)
        tracker.replace(epoch: oldEpoch, caret: 6, range: NSRange(location: 4, length: 2), original: original, with: "公园")
        drain()
        try check(placed.withLock { $0 } == ["moved"] && source.replaced.isEmpty, "Stale results are dropped after a focus change")
        let epoch = tracker.currentEpoch
        tracker.place(epoch: epoch, caret: 6) { p in
            placed.withLock { if case .placed(let r) = p, r != nil { $0.append("placed") } else { $0.append("moved") } }
        }
        tracker.replace(epoch: epoch, caret: 6, range: NSRange(location: 4, length: 2), original: "不对", with: "公园")
        drain()
        try check(placed.withLock { $0 } == ["moved", "placed"] && source.replaced.isEmpty,
                  "Replacement re-checks the original text")
        tracker.replace(epoch: epoch, caret: 6, range: NSRange(location: 4, length: 2), original: original, with: "公园")
        drain()
        try check(source.replaced == ["公园"], "Replacement on the current focus goes through")

        // 替换前的核对：选词之后有新按键、过了截止时间、焦点变化还没处理，都不写入
        let written = OSAllocatedUnfairLock(initialState: [String]())
        @Sendable func noteWrite(_ result: CaretTracker.ReplaceResult) {
            written.withLock {
                switch result {
                case .replaced: $0.append("replaced")
                case .skipped: $0.append("skipped")
                case .failed: $0.append("failed")
                }
            }
        }
        // 先让执行器停住，在它处理替换之前做 between
        func blocked(_ between: () -> Void) {
            let gate = DispatchSemaphore(value: 0)
            queue.async { gate.wait() }
            between()
            gate.signal()
            drain()
        }
        let swapRange = NSRange(location: 4, length: 2)
        let swapOriginal = String(decoding: Array(source.string.utf16)[4..<6], as: UTF16.self)
        let unchanged = source.string
        let selectsBefore = source.selects
        let writesBefore = tracker.stats
        blocked {
            tracker.replace(epoch: epoch, caret: 6, range: swapRange, original: swapOriginal, with: "工员", done: noteWrite)
            tracker.noteInput()
        }
        try check(written.withLock { $0 } == ["skipped"], "A key press after choosing stops the write")
        blocked {
            tracker.replace(epoch: epoch, caret: 6, range: swapRange, original: swapOriginal, with: "工员", done: noteWrite)
            advance(UInt64(CaretTracker.replaceWindowMs) + 1)
        }
        try check(written.withLock { $0 } == ["skipped", "skipped"], "An expired deadline stops the write")
        blocked {
            queue.async { source.onEvent?(.focusChanged) }
            tracker.replace(epoch: epoch, caret: 6, range: swapRange, original: swapOriginal, with: "工员", done: noteWrite)
        }
        settle()
        try check(written.withLock { $0 } == ["skipped", "skipped", "skipped"], "A pending focus change stops the write")
        try check(source.string == unchanged && source.selects == selectsBefore, "Abandoned writes never touch the host")

        // 两步之间：有新按键时放回光标；用户已把选区改到别处时不再动它；第二步失败时放回光标
        let fresh = tracker.currentEpoch
        // 写入前功能被停用（关闭光标换词或开始组字）：不写
        blocked {
            tracker.replace(epoch: fresh, caret: 6, range: swapRange, original: swapOriginal, with: "工员", done: noteWrite)
            tracker.setPaused(true)
        }
        tracker.setPaused(false)
        drain()
        try check(written.withLock { $0 }.last == "skipped" && source.string == unchanged && source.selects == selectsBefore,
                  "Disabling the feature before the write stops it")
        written.withLock { $0.removeAll() }
        source.betweenSteps { tracker.noteInput() }
        tracker.replace(epoch: fresh, caret: 6, range: swapRange, original: swapOriginal, with: "工员", done: noteWrite)
        drain()
        // 有了新输入，状态已不能确认属于这次替换：不再改动宿主（不写入，也不放回光标）
        try check(written.withLock { $0 } == ["skipped"] && source.string == unchanged
                  && source.currentSelection == swapRange,
                  "A key press between the two steps leaves the host alone")
        source.set(unchanged, caret: 6)
        source.betweenSteps { source.setSelection(NSRange(location: 1, length: 0)) }
        tracker.replace(epoch: fresh, caret: 6, range: swapRange, original: swapOriginal, with: "工员", done: noteWrite)
        drain()
        try check(written.withLock { $0 } == ["skipped", "skipped"] && source.string == unchanged
                  && source.currentSelection == NSRange(location: 1, length: 0),
                  "A selection the user moved between the steps is left alone")
        source.set(unchanged, caret: 6)
        source.setFailInsert(true)
        tracker.replace(epoch: fresh, caret: 6, range: swapRange, original: swapOriginal, with: "工员", done: noteWrite)
        drain()
        source.setFailInsert(false)
        try check(written.withLock { $0 } == ["skipped", "skipped", "failed"] && source.string == unchanged
                  && source.currentSelection == NSRange(location: 6, length: 0), "A failed second step restores the caret")
        // 接着打字：新字插在光标处，原文没有被选中后覆盖
        source.type("x")
        let afterTyping = source.string
        try check(String(decoding: Array(afterTyping.utf16)[4..<6], as: UTF16.self) == swapOriginal
                  && afterTyping.utf16.count == unchanged.utf16.count + 1,
                  "Typing after a failed second step keeps the original word")
        source.set(unchanged, caret: 6)
        tracker.replace(epoch: fresh, caret: 6, range: swapRange, original: swapOriginal, with: "工员", done: noteWrite)
        drain()
        try check(written.withLock { $0 }.last == "replaced" && source.replaced.last == "工员"
                  && source.currentSelection == NSRange(location: 6, length: 0), "A checked write still goes through")
        stats = tracker.stats
        try check(stats.writes - writesBefore.writes == 8 && stats.replaced - writesBefore.replaced == 1
                  && stats.abandoned - writesBefore.abandoned == 6 && stats.restored - writesBefore.restored == 1,
                  "Count writes, abandoned writes and restores")

        // 第一步超时但宿主其实已选中（辅助功能超时不等于没执行）：选区、原文、代次都属于这次替换才放回光标
        source.set(unchanged, caret: 6)
        source.faultSelect(applied: true, thenFailReads: false)
        tracker.replace(epoch: fresh, caret: 6, range: swapRange, original: swapOriginal, with: "工员", done: noteWrite)
        drain()
        try check(written.withLock { $0 }.last == "failed" && source.string == unchanged
                  && source.currentSelection == NSRange(location: 6, length: 0),
                  "A timed-out select that took effect is undone while the state is still ours")
        // 第一步超时，之后宿主读不到：状态不明，不再改动宿主
        source.set(unchanged, caret: 6)
        var selectsBeforeFault = source.selects
        source.faultSelect(applied: true, thenFailReads: true)
        tracker.replace(epoch: fresh, caret: 6, range: swapRange, original: swapOriginal, with: "工员", done: noteWrite)
        drain()
        source.setFailing(false)
        try check(written.withLock { $0 }.last == "failed" && source.string == unchanged
                  && source.currentSelection == swapRange && source.selects - selectsBeforeFault == 1,
                  "An unreadable host after a timed-out select is left alone")
        // 第二步超时但宿主已写入：原文已不在，不放回光标
        source.set(unchanged, caret: 6)
        selectsBeforeFault = source.selects
        source.faultInsert(applied: true)
        tracker.replace(epoch: fresh, caret: 6, range: swapRange, original: swapOriginal, with: "工员", done: noteWrite)
        drain()
        try check(written.withLock { $0 }.last == "failed" && source.replaced.last == "工员"
                  && source.selects - selectsBeforeFault == 1,
                  "A timed-out insert that took effect is not followed by a caret restore")
        // 选区被用户移到别处后第二步才失败：不碰用户的新位置
        source.set(unchanged, caret: 6)
        source.betweenSteps { source.setSelection(NSRange(location: 2, length: 0)) }
        tracker.replace(epoch: fresh, caret: 6, range: swapRange, original: swapOriginal, with: "工员", done: noteWrite)
        drain()
        try check(source.currentSelection == NSRange(location: 2, length: 0) && source.string == unchanged,
                  "A caret the user moved is never overwritten")
        source.set(unchanged, caret: 6)

        // 同一 App 内焦点变化：通知调用方（收起换词面板），第一次订阅不算
        let focusCount = OSAllocatedUnfairLock(initialState: 0)
        let focusSource = FakeCaretSource()
        focusSource.set(text, caret: 3)
        let focusTracker = CaretTracker(source: focusSource, executor: QueueExecutor(queue: queue), inputWindowMs: 40,
                                        now: { clock.withLock { $0 } }, moved: { _ in },
                                        focusChanged: { focusCount.withLock { $0 += 1 } })
        focusTracker.start()
        settle()
        try check(focusCount.withLock { $0 } == 0, "The first focus subscription is not a focus change")
        emit(focusSource, [.focusChanged])
        try check(focusCount.withLock { $0 } == 1, "A focus change inside the app is reported")
        focusTracker.stop()
        drain()

        // 会话结束：已在等宿主的调用返回后结果丢弃
        source.hold()
        results.withLock { $0.removeAll() }
        tracker.readContext(before: 40, after: 24) { record($0) }
        try check(source.entered.wait(timeout: .now() + 2) == .success, "The read before stop started")
        tracker.stop()
        source.release()
        settle()
        try check(results.withLock { $0 } == ["skip"] && tracker.stats.discarded >= 1, "A late result after stop is discarded")
        let afterStop = tracker.stats
        emit(source, [.selectionChanged, .focusChanged])
        try check(tracker.stats.queries == afterStop.queries, "No reads after stop")

        // 连续超时：暂停读取，直到焦点变化再试
        let slow = FakeCaretSource()
        slow.set(text, caret: 3)
        let paused = make(slow)
        paused.start()
        settle()
        moves.withLock { $0.removeAll() }
        advance(1_000)
        slow.setFailing(true)
        for _ in 0..<CaretTracker.failureLimit { emit(slow, [.selectionChanged]) }
        stats = paused.stats
        try check(stats.suspensions == 1, "Repeated timeouts suspend caret reads")
        for _ in 0..<5 { emit(slow, [.selectionChanged]) }
        results.withLock { $0.removeAll() }
        paused.readContext(before: 40, after: 24) { record($0) }
        drain()
        try check(paused.stats.queries == stats.queries && results.withLock { $0 } == ["skip"],
                  "A suspended session stops asking the host")
        slow.setFailing(false)
        emit(slow, [.focusChanged])
        settle()
        slow.set(text, caret: 1)
        emit(slow, [.selectionChanged])
        try check(moves.withLock { $0 } == [1], "A focus change resumes caret reads")
        paused.stop()
        drain()

        // 焦点订阅：订阅中、超时都跳过换词，只有宿主明确作答不支持时才改用 IMK
        func contextOf(_ t: CaretTracker, ticket: CaretTracker.Ticket? = nil) -> String {
            results.withLock { $0.removeAll() }
            t.readContext(ticket: ticket, before: 40, after: 24) { record($0) }
            drain()
            return results.withLock { $0.first ?? "" }
        }
        func tracked(start: [FakeCaretSource.Answer] = [], refocus: [FakeCaretSource.Answer] = []) -> CaretTracker {
            let s = FakeCaretSource()
            s.set(text, caret: 3)
            s.answer(start: start, refocus: refocus)
            let t = make(s)
            t.start()
            drain()
            return t
        }
        let late = tracked(start: [.failed])
        try check(contextOf(late) == "skip", "A field still registering skips the swap")
        settle(400)
        try check(contextOf(late) == "ctx:3", "A retried registration enables swaps")
        let deaf = tracked(start: [.failed, .failed])
        settle(400)
        try check(contextOf(deaf) == "skip", "A registration that timed out skips instead of using IMK")
        let plain = tracked(start: [.none])
        try check(contextOf(plain) == "nofield", "Only a host that answers without an accessible field uses IMK")
        let lagging = tracked(refocus: [.failed])
        try check(contextOf(lagging) == "skip", "A focus subscription that timed out skips the swap")
        settle(400)
        try check(contextOf(lagging) == "ctx:3", "The focus subscription retries once after a timeout")
        let flaky = tracked(refocus: [.failed, .none])
        settle(400)
        try check(contextOf(flaky) == "skip", "A host that timed out never falls back to IMK")
        for t in [late, deaf, plain, lagging, flaky] { t.stop() }
        drain()

        // 写入前会话结束：不写，原文不动
        let ending = FakeCaretSource()
        ending.set(text, caret: 6)
        let endingTracker = make(ending)
        endingTracker.start()
        settle()
        let endingWord = String(decoding: Array(text.utf16)[4..<6], as: UTF16.self)
        written.withLock { $0.removeAll() }
        blocked {
            endingTracker.replace(epoch: endingTracker.currentEpoch, caret: 6, range: NSRange(location: 4, length: 2),
                                  original: endingWord, with: "工员", done: noteWrite)
            endingTracker.stop()
        }
        try check(written.withLock { $0 } == ["skipped"] && ending.string == text && ending.selects == 0,
                  "Stopping the session before the write stops it")

        // 只有某一步一直超时（取锚点），其他读取成功也不清零它的计数：照样暂停
        let edgy = FakeCaretSource()
        edgy.set(text, caret: 3)
        let edgyTracker = make(edgy)
        edgyTracker.start()
        settle()
        edgy.setFailBounds(true)
        for _ in 0..<2 {
            edgyTracker.place(epoch: edgyTracker.currentEpoch, caret: 3) { _ in }
            drain()
        }
        try check(edgyTracker.stats.suspensions == 1, "A step that keeps timing out suspends reads despite other successes")
        edgyTracker.stop()

        // 换词的期限与按键代次：过期或开始后有按键的读取、定位不读宿主；定位只保留最新一个
        let budget = FakeCaretSource()
        budget.set(text, caret: 3)
        let budgetTracker = make(budget)
        budgetTracker.start()
        settle()
        let late1 = budgetTracker.ticket(ms: 100)
        advance(101)
        var before = budgetTracker.stats
        try check(contextOf(budgetTracker, ticket: late1) == "skip" && budgetTracker.stats.queries == before.queries
                  && budgetTracker.stats.expired == before.expired + 1, "A read past its deadline never asks the host")
        let typedAfter = budgetTracker.ticket(ms: 1_000)
        budgetTracker.noteInput()
        before = budgetTracker.stats
        try check(contextOf(budgetTracker, ticket: typedAfter) == "skip" && budgetTracker.stats.queries == before.queries,
                  "A key press after the swap started drops its read")
        try check(contextOf(budgetTracker, ticket: budgetTracker.ticket(ms: 1_000)) == "ctx:3", "A live ticket still reads")
        let places = OSAllocatedUnfairLock(initialState: [String]())
        @Sendable func notePlace(_ tag: String) -> @Sendable (CaretTracker.Placement) -> Void {
            { p in places.withLock { if case .placed = p { $0.append(tag + ":placed") } else { $0.append(tag + ":moved") } } }
        }
        let budgetEpoch = budgetTracker.currentEpoch
        before = budgetTracker.stats
        blocked {
            budgetTracker.place(ticket: budgetTracker.ticket(ms: 1_000), epoch: budgetEpoch, caret: 3, done: notePlace("old"))
            budgetTracker.place(ticket: budgetTracker.ticket(ms: 1_000), epoch: budgetEpoch, caret: 3, done: notePlace("new"))
        }
        try check(places.withLock { $0 } == ["old:moved", "new:placed"]
                  && budgetTracker.stats.coalesced == before.coalesced + 1, "Only the newest placement is served")
        let stalePlace = budgetTracker.ticket(ms: 50)
        advance(51)
        before = budgetTracker.stats
        budgetTracker.place(ticket: stalePlace, epoch: budgetEpoch, caret: 3, done: notePlace("stale"))
        drain()
        try check(places.withLock { $0 }.last == "stale:moved" && budgetTracker.stats.queries == before.queries,
                  "An expired placement never asks the host")
        budgetTracker.stop()
        drain()
    }

    private static func fixture(in root: URL) throws -> URL {
        let shared = root.appendingPathComponent("shared")
        try FileManager.default.createDirectory(at: shared, withIntermediateDirectories: true)
        let files = [
            "default.yaml": """
                config_version: '1.0'
                schema_list:
                  - schema: frontend
                """,
            "frontend.schema.yaml": """
                schema: {schema_id: frontend, name: Frontend, version: '1.0'}
                switches:
                  - {name: ascii_mode, reset: 0}
                menu: {page_size: 2}
                engine:
                  processors: [speller, selector, navigator, express_editor]
                  segmentors: [abc_segmentor]
                  translators: [script_translator]
                speller: {alphabet: zyxwvutsrqponmlkjihgfedcba}
                translator: {dictionary: frontend}
                """,
            "frontend.dict.yaml": """
                ---
                name: frontend
                version: '1.0'
                sort: by_weight
                ...
                你好\tni hao\t100
                拟好\tni hao\t50
                你号\tni hao\t30
                """,
        ]
        for (name, contents) in files {
            try (contents + "\n").write(to: shared.appendingPathComponent(name), atomically: true, encoding: .utf8)
        }
        return shared
    }

    private static func rime(shared: URL, user: URL) throws {
        guard let core = CoreHandle(sharedDataDir: shared.path, userDataDir: user.path),
              let session = core.makeSession() else { throw Failure(detail: "Create Rime session") }
        let deadline = ProcessInfo.processInfo.systemUptime + 5
        while core.isDeploying && ProcessInfo.processInfo.systemUptime < deadline { Thread.sleep(forTimeInterval: 0.01) }
        try check(!core.isDeploying, "Rime fixture deployment did not finish")
        try check(session.activate(appID: "com.apple.TextEdit", secureInput: false) != nil, "Activate a test host")
        var result: Snapshot?
        for code in "nihao".utf8 {
            result = session.processKey(keycode: Int32(code), modifiers: 0)
            try check(result?.handled == true, "Rime consumes spelling keys")
        }
        try check(result?.rawInput == "nihao" && result?.composing == true, "Swift sees the original input and composition")
        try check(result?.candidateCount == 2 && result?.page == 0 && result?.isLastPage == false, "First page")
        let first = result?.candidate(at: 0).text
        guard let next = session.command(SUZU_CMD_PAGE_DOWN), next.page == 1, next.isLastPage, next.candidateCount > 0 else {
            throw Failure(detail: "Go to last page")
        }
        try check(next.candidate(at: 0).text != first, "Paging changes the displayed rows")
        try check(session.command(SUZU_CMD_PAGE_UP)?.page == 0, "Return to first page")
        try check(session.command(SUZU_CMD_SET_CARET, 2)?.caret == 2, "Move the Rime caret from a raw byte position")
        _ = session.command(SUZU_CMD_SET_CARET, 5)
        let chosen = session.command(SUZU_CMD_SELECT, 0)
        try check(chosen?.commitText == first && chosen?.candidateCount == 0, "Click selection commits the shown candidate")
        try check(session.command(SUZU_CMD_HOST_EDIT, Int32(SUZU_HOST_EDIT_BACKSPACE.rawValue)) != nil, "Report a host edit")
        try check(session.command(SUZU_CMD_HOST_EDIT, 0) == nil, "Reject an unknown host edit")
        try check(session.deactivate()?.commitText == nil, "Deactivate without duplicate commit")
    }

    private static func termination(shared: URL, user: URL) throws {
        let process = Process()
        process.executableURL = URL(fileURLWithPath: CommandLine.arguments[0])
        process.arguments = ["--wait-for-term", shared.path, user.path]
        try process.run()
        defer { if process.isRunning { kill(process.processIdentifier, SIGKILL) } }
        let ready = user.appendingPathComponent("ready")
        let deadline = ProcessInfo.processInfo.systemUptime + 5
        while process.isRunning && !FileManager.default.fileExists(atPath: ready.path) &&
                ProcessInfo.processInfo.systemUptime < deadline { Thread.sleep(forTimeInterval: 0.01) }
        try check(process.isRunning && FileManager.default.fileExists(atPath: ready.path), "Wait for the SIGTERM handler")
        process.terminate()
        while process.isRunning && ProcessInfo.processInfo.systemUptime < deadline + 2 { Thread.sleep(forTimeInterval: 0.01) }
        try check(!process.isRunning && process.terminationReason == .exit && process.terminationStatus == 0,
                  "SIGTERM should exit cleanly from the background handler")
        let marker = try String(contentsOf: user.appendingPathComponent("suzu_ai_run"), encoding: .utf8)
        try check(marker == "P\n", "Persist the planned-exit marker before exiting")
    }

    private static func waitForTermination(shared: String, user: String) throws {
        guard let core = CoreHandle(sharedDataDir: shared, userDataDir: user) else { throw Failure(detail: "Initialize signal test") }
        let handler = core.handleSIGTERM()
        try Data().write(to: URL(fileURLWithPath: user).appendingPathComponent("ready"), options: .atomic)
        withExtendedLifetime(handler) { _ = DispatchSemaphore(value: 0).wait(timeout: .now() + 10) }
        throw Failure(detail: "SIGTERM was not handled")
    }

    /// 进程内换核心：版本信息与判断、版本目录克隆、两个令牌的核心先后在同一进程里运行且各用各的 librime。
    private static func coreSwap(shared: URL, in root: URL) throws {
        let fm = FileManager.default
        let app = URL(fileURLWithPath: CommandLine.arguments[0]).deletingLastPathComponent()
            .appendingPathComponent("Suzu.app")
        guard let info = CoreRuntime.bundleInfo(at: app) else { throw Failure(detail: "Read SuzuCoreToken from Suzu.app") }
        try check(info.frontendABI >= 1 && CoreRuntime.isValidToken(info.token), "Bundle carries a token and frontend ABI")
        try check(info.token.hasPrefix("c") && info.token != info.version.replacingOccurrences(of: ".", with: "_"),
                  "Core token is a content digest, not the release version")
        try check(info.frontendHash?.isEmpty == false, "Bundle carries a frontend hash")
        try check(fm.fileExists(atPath: app.appendingPathComponent("Contents/Frameworks/librime.\(info.token).dylib").path),
                  "librime is staged under its versioned name")

        // 判断：只看版本信息
        let newer = CoreRuntime.BundleInfo(version: "9.9.9", token: info.token + "_n", frontendABI: info.frontendABI,
                                           frontendHash: info.frontendHash)
        func decide(_ installed: CoreRuntime.BundleInfo, count: Int = 0, pending: Bool = false,
                    failed: Set<String> = []) -> CoreRuntime.SwapDecision {
            CoreRuntime.swapDecision(running: info, installed: installed, swapCount: count, swapLimit: 8,
                                     pending: pending, failedTokens: failed)
        }
        try check(decide(info) == .current, "Same token needs nothing")
        try check(decide(newer) == .swap(newer), "Newer token with the same frontend ABI swaps")
        if case .restart = decide(CoreRuntime.BundleInfo(version: "9.9.9", token: newer.token,
                                                         frontendABI: info.frontendABI + 1,
                                                         frontendHash: info.frontendHash)) {} else {
            throw Failure(detail: "Frontend ABI change restarts")
        }
        // 同一发布版本号也按内容区分：前端变了就重启，核心令牌相同也一样；读不到前端摘要时不自动替换
        if case .restart = decide(CoreRuntime.BundleInfo(version: info.version, token: info.token,
                                                         frontendABI: info.frontendABI, frontendHash: "other")) {} else {
            throw Failure(detail: "Frontend change restarts even with the same core token")
        }
        if case .unknown = decide(CoreRuntime.BundleInfo(version: info.version, token: newer.token,
                                                         frontendABI: info.frontendABI, frontendHash: nil)) {} else {
            throw Failure(detail: "Missing frontend hash is unknown")
        }
        if case .restart = decide(newer, count: 8) {} else { throw Failure(detail: "Swap limit restarts") }
        if case .restart = decide(newer, pending: true) {} else { throw Failure(detail: "Pending swap restarts") }
        if case .restart = decide(newer, failed: [newer.token]) {} else { throw Failure(detail: "Failed token restarts") }
        if case .restart = CoreRuntime.swapDecision(running: nil, installed: newer, swapCount: 0, swapLimit: 8,
                                                    pending: false, failedTokens: []) {} else {
            throw Failure(detail: "Running from the bundle restarts")
        }

        // 版本目录：克隆、重复准备、清理
        let runtimeRoot = root.appendingPathComponent("runtime", isDirectory: true)
        let a = try CoreRuntime.prepare(bundleURL: app, token: info.token, root: runtimeRoot)
        try check(fm.fileExists(atPath: a.coreURL.path)
                  && fm.fileExists(atPath: a.directory.appendingPathComponent(CoreRuntime.completeMarker).path),
                  "Clone the bundle into a complete runtime directory")
        try check(try CoreRuntime.prepare(bundleURL: app, token: info.token, root: runtimeRoot) == a,
                  "Reuse a complete runtime directory")

        // 版本 B：A 的库改成另一个令牌的 install name（与 stage_frameworks.sh 相同）
        let bToken = info.token + "_swaptest"
        let b = CoreRuntime(token: bToken, directory: runtimeRoot.appendingPathComponent(bToken, isDirectory: true))
        let bFW = b.directory.appendingPathComponent("Frameworks", isDirectory: true)
        try fm.createDirectory(at: bFW, withIntermediateDirectories: true)
        let fwA = a.directory.appendingPathComponent("Frameworks")
        let rimeA = "librime.\(info.token).dylib", octA = "librime-octagram.\(info.token).dylib"
        let rimeB = "librime.\(bToken).dylib", octB = "librime-octagram.\(bToken).dylib"
        try fm.copyItem(at: fwA.appendingPathComponent(rimeA), to: bFW.appendingPathComponent(rimeB))
        try fm.copyItem(at: fwA.appendingPathComponent(octA), to: bFW.appendingPathComponent(octB))
        try fm.copyItem(at: fwA.appendingPathComponent("libsuzu_input_core.dylib"),
                        to: bFW.appendingPathComponent("libsuzu_input_core.dylib"))
        func tool(_ args: [String]) throws {
            let p = Process()
            p.executableURL = URL(fileURLWithPath: "/usr/bin/xcrun")
            p.arguments = args
            p.standardError = FileHandle.nullDevice
            try p.run()
            p.waitUntilExit()
            try check(p.terminationStatus == 0, "Run \(args.prefix(2).joined(separator: " "))")
        }
        try tool(["install_name_tool", "-id", "@rpath/\(rimeB)", bFW.appendingPathComponent(rimeB).path])
        try tool(["install_name_tool", "-id", "@rpath/\(octB)", "-change", "@rpath/\(rimeA)", "@rpath/\(rimeB)",
                  bFW.appendingPathComponent(octB).path])
        try tool(["install_name_tool", "-change", "@rpath/\(rimeA)", "@rpath/\(rimeB)", "-change", "@rpath/\(octA)",
                  "@rpath/\(octB)", bFW.appendingPathComponent("libsuzu_input_core.dylib").path])
        for name in [rimeB, octB, "libsuzu_input_core.dylib"] {
            try tool(["codesign", "--force", "--sign", "-", bFW.appendingPathComponent(name).path])
        }

        // 在 A 上打字，再放下全部引用：旧核心随最后一个引用销毁，用户词库的锁随之释放
        let user = root.appendingPathComponent("swap-user", isDirectory: true)
        func type(_ lib: CoreLibrary) throws -> String? {
            guard let core = CoreHandle(library: lib, sharedDataDir: shared.path, userDataDir: user.path),
                  let session = core.makeSession() else { throw Failure(detail: "Create core from \(lib.url.path)") }
            let deadline = ProcessInfo.processInfo.systemUptime + 5
            while core.isDeploying && ProcessInfo.processInfo.systemUptime < deadline { Thread.sleep(forTimeInterval: 0.01) }
            _ = session.activate(appID: "com.apple.TextEdit", secureInput: false)
            for code in "nihao".utf8 { _ = session.processKey(keycode: Int32(code), modifiers: 0) }
            return session.command(SUZU_CMD_SELECT, 0)?.commitText
        }
        weak var released: CoreHandle?
        try autoreleasepool {
            let libA = try CoreLibrary.load(at: a.coreURL)
            guard let core = CoreHandle(library: libA, sharedDataDir: shared.path, userDataDir: user.path) else {
                throw Failure(detail: "Create core A")
            }
            released = core
            _ = core.makeSession()?.activate(appID: "com.apple.TextEdit", secureInput: false)
        }
        try check(released == nil, "Old core is destroyed once its sessions and snapshots are gone")
        try check(try type(try CoreLibrary.load(at: a.coreURL)) == "你好", "Core A types and commits")

        let libB = try CoreLibrary.load(at: b.coreURL)
        try check(libB.handshake().status == SUZU_OK, "Core B passes the handshake")
        var loadedFromB = false
        for i in 0..<_dyld_image_count() {
            let name = String(cString: _dyld_get_image_name(i))
            if name.hasSuffix("/\(bToken)/Frameworks/\(rimeB)") { loadedFromB = true }
        }
        try check(loadedFromB, "Core B loads its own librime instead of reusing A's")
        try check(try type(libB) == "你好", "Core B opens the same user data after A released it")

        CoreRuntime.cleanup(root: runtimeRoot, keep: [bToken])
        try check(!fm.fileExists(atPath: a.directory.path) && fm.fileExists(atPath: b.directory.path),
                  "Cleanup keeps only the running version")
    }

    private static func migration(in root: URL) throws {
        let fm = FileManager.default
        let fakeRime = root.appendingPathComponent("fake-rime", isDirectory: true)
        let fakeSuzu = root.appendingPathComponent("fake-suzu", isDirectory: true)
        let db = fakeRime.appendingPathComponent("rime_ice.userdb", isDirectory: true)
        try fm.createDirectory(at: db, withIntermediateDirectories: true)
        try "ldb".write(to: db.appendingPathComponent("000001.ldb"), atomically: true, encoding: .utf8)
        try "CURRENT".write(to: db.appendingPathComponent("CURRENT"), atomically: true, encoding: .utf8)
        try "".write(to: db.appendingPathComponent("LOCK"), atomically: true, encoding: .utf8)
        try "pair\t1\n".write(to: fakeRime.appendingPathComponent("recent_pairs.tsv"), atomically: true, encoding: .utf8)
        try "gguf".write(to: fakeRime.appendingPathComponent("suzu.gguf"), atomically: true, encoding: .utf8)
        try "vocab\n".write(to: fakeRime.appendingPathComponent("suzu.vocab.txt"), atomically: true, encoding: .utf8)

        let info = SquirrelMigrator.inspect(rimeDir: fakeRime, suzuDir: fakeSuzu)
        try check(info.rimeDirExists && info.hasUserDB && info.userDBEntryCount == 2, "Inspect userdb excluding LOCK")
        try check(info.habitFiles == ["recent_pairs.tsv"] && info.hasModel && info.hasVocab, "Inspect habits and model")

        let report = SquirrelMigrator.migrate(rimeDir: fakeRime, suzuDir: fakeSuzu, options: SquirrelMigrationOptions())
        try check(report.succeeded && report.migrated.count == 3, "Migrate userdb, habits, and model files")
        let dstDB = fakeSuzu.appendingPathComponent("rime_ice.userdb", isDirectory: true)
        try check(fm.fileExists(atPath: dstDB.appendingPathComponent("000001.ldb").path), "Copied ldb")
        try check(!fm.fileExists(atPath: dstDB.appendingPathComponent("LOCK").path), "Skipped LOCK file")
        try check(fm.fileExists(atPath: fakeSuzu.appendingPathComponent("recent_pairs.tsv").path), "Copied habits")
        let copiedModel = fakeSuzu.appendingPathComponent("suzu.gguf")
        try check((try? fm.destinationOfSymbolicLink(atPath: copiedModel.path)) == nil
                  && fm.contentsEqual(atPath: copiedModel.path, andPath: fakeRime.appendingPathComponent("suzu.gguf").path),
                  "Copied model into Suzu")

        // 早先迁移留下的软链要换成实体文件
        let vocab = fakeSuzu.appendingPathComponent("suzu.vocab.txt")
        try fm.removeItem(at: vocab)
        try fm.createSymbolicLink(at: vocab, withDestinationURL: fakeRime.appendingPathComponent("suzu.vocab.txt"))
        _ = SquirrelMigrator.migrate(rimeDir: fakeRime, suzuDir: fakeSuzu,
                                     options: SquirrelMigrationOptions(copyUserDB: false, copyHabits: false, linkModel: true))
        try check((try? fm.destinationOfSymbolicLink(atPath: vocab.path)) == nil
                  && fm.contentsEqual(atPath: vocab.path, andPath: fakeRime.appendingPathComponent("suzu.vocab.txt").path),
                  "Replaced model symlink with a copy")
    }

    private static func updater(in root: URL) throws {
        // 语义化版本解析与比较
        let v1 = SemanticVersion.parse("0.2.1")
        let v2 = SemanticVersion.parse("macos-v0.2.10")
        let v3 = SemanticVersion.parse("suzu-macos-0.3.0-arm64.pkg")
        try check(v1 != nil && v2 != nil && v3 != nil, "Parse semantic versions")
        try check(v1! < v2! && v2! < v3!, "Compare semantic versions numerically")

        // 从混合多平台 GitHub Releases 中筛选最新 macOS 正式版
        let json = """
        [
          {
            "tag_name": "android-v0.9.0",
            "name": "Android v0.9.0",
            "body": "Android release",
            "html_url": "https://github.com/1zumiii/suzu-ime/releases/tag/android-v0.9.0",
            "draft": false,
            "prerelease": false,
            "assets": [
              {"name": "suzu-android-0.9.0.apk", "size": 1024, "browser_download_url": "https://example.com/a.apk"}
            ]
          },
          {
            "tag_name": "macos-v0.4.0-beta1",
            "name": "macOS Beta",
            "body": "Pre-release",
            "html_url": "https://github.com/1zumiii/suzu-ime/releases/tag/macos-v0.4.0-beta1",
            "draft": false,
            "prerelease": true,
            "assets": [
              {"name": "suzu-macos-0.4.0.pkg", "size": 2048, "browser_download_url": "https://example.com/beta.pkg"}
            ]
          },
          {
            "tag_name": "macos-v0.3.0",
            "name": "Suzu macOS v0.3.0",
            "body": "修复若干问题",
            "html_url": "https://github.com/1zumiii/suzu-ime/releases/tag/macos-v0.3.0",
            "draft": false,
            "prerelease": false,
            "assets": [
              {
                "name": "suzu-macos-0.3.0.pkg",
                "size": 12345678,
                "digest": "sha256:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef",
                "browser_download_url": "https://example.com/suzu-macos-0.3.0.pkg"
              }
            ]
          }
        ]
        """
        let picked = try AppUpdater.selectLatestMacRelease(from: Data(json.utf8))
        try check(picked?.version == SemanticVersion(major: 0, minor: 3, patch: 0), "Pick latest stable macOS release")
        try check(picked?.assetName == "suzu-macos-0.3.0.pkg", "Pick macOS pkg asset")
        try check(picked?.assetSHA256?.count == 64, "Extract sha256 digest")

        // API 限流时的备用路径：从发布页跳转地址取 tag，按版本号拼出安装包地址，哈希读 .sha256 文件
        let page = URL(string: "https://github.com/1zumiii/suzu-ime/releases/tag/Suzu-ime-v1.9.0")!
        try check(AppUpdater.tagOfReleaseURL(page) == "Suzu-ime-v1.9.0", "Tag from latest-release redirect")
        try check(AppUpdater.tagOfReleaseURL(URL(string: "https://github.com/other/repo/releases/tag/v9.0.0")!) == nil,
                  "Ignore other repositories")
        try check(AppUpdater.tagOfReleaseURL(URL(string: "https://github.com/1zumiii/suzu-ime/releases")!) == nil,
                  "Ignore release list page")
        let hex = String(repeating: "ab", count: 32)
        try check(AppUpdater.sha256FromChecksumFile("\(hex.uppercased())  suzu-macos-v1.9.0.pkg\n") == hex, "Parse .sha256 file")
        try check(AppUpdater.sha256FromChecksumFile("not-a-hash  x.pkg") == nil, "Reject malformed .sha256 file")
        let fb = AppUpdater.fallbackRelease(tag: "Suzu-ime-v1.9.0", pageURL: page, sha256: hex, size: 42)
        try check(fb?.version == SemanticVersion(major: 1, minor: 9, patch: 0) && fb?.assetName == "suzu-macos-v1.9.0.pkg",
                  "Fallback release version and asset name")
        try check(fb?.assetURL.absoluteString == "https://github.com/1zumiii/suzu-ime/releases/download/Suzu-ime-v1.9.0/suzu-macos-v1.9.0.pkg",
                  "Fallback asset download URL")
        try check(fb?.assetURL.appendingPathExtension("sha256").lastPathComponent == "suzu-macos-v1.9.0.pkg.sha256",
                  "Fallback checksum URL")

        // 节流与通知频控：每 6 小时自动检查，应用内持续显示，同版本系统通知 3 天冷却，跳过后静默
        let t0 = Date(timeIntervalSince1970: 1_700_000_000)
        var st = UpdateState()
        try check(AppUpdater.shouldAutoCheck(state: st, now: t0), "First auto check due")
        st.lastCheckedAt = t0
        st.cachedLatest = picked
        try check(!AppUpdater.shouldAutoCheck(state: st, now: t0.addingTimeInterval(5 * 3600)), "Skip within 6 hours")
        try check(AppUpdater.shouldAutoCheck(state: st, now: t0.addingTimeInterval(6 * 3600 + 1)), "Due after 6 hours")

        let cur = SemanticVersion(major: 0, minor: 2, patch: 1)
        try check(AppUpdater.shouldNotify(release: picked!, current: cur, state: st, now: t0), "Notify first time")
        st.lastNotifiedVersion = picked!.version.description
        st.lastNotifiedAt = t0
        try check(!AppUpdater.shouldNotify(release: picked!, current: cur, state: st, now: t0.addingTimeInterval(2 * 24 * 3600)), "Mute system notification within 3 days")
        try check(AppUpdater.hasAvailableUpdate(state: st, current: cur)?.version == picked!.version, "Still show in-app update during notify cooldown")
        try check(AppUpdater.shouldNotify(release: picked!, current: cur, state: st, now: t0.addingTimeInterval(3 * 24 * 3600 + 1)), "Allow notification reminder after 3 days")

        st.skippedVersion = picked!.version.description
        try check(!AppUpdater.shouldNotify(release: picked!, current: cur, state: st, now: t0.addingTimeInterval(30 * 24 * 3600)), "Never notify skipped version")
        try check(AppUpdater.hasAvailableUpdate(state: st, current: cur) == nil, "Hide skipped version in-app")

        // 持久化读写
        let dir = root.appendingPathComponent("updater-state", isDirectory: true)
        st.cachedLatest = picked
        st.save(to: dir)
        let reloaded = UpdateState.load(from: dir)
        try check(reloaded.skippedVersion == "0.3.0" && reloaded.cachedLatest?.assetName == "suzu-macos-0.3.0.pkg", "Persist update state")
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
    }

    private let doc = OSAllocatedUnfairLock(initialState: Doc())
    private let gate = DispatchSemaphore(value: 0)
    let entered = DispatchSemaphore(value: 0)
    var onEvent: ((CaretEvent) -> Void)?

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
        let scripted = doc.withLock { d -> Answer? in d.refocusAnswers.isEmpty ? nil : d.refocusAnswers.removeFirst() }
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
