import AppKit
import ApplicationServices
import InputMethodKit
import os

private let swapLog = Logger(subsystem: "izumiii.suzu.inputmethod.Suzu", category: "cursor-swap")

/// 监听宿主的光标移动（事件驱动，不轮询）：AXObserver 订阅焦点变化与当前输入框的选区变化。
/// 选区通知的来源按编辑计数区分（与 Android 用“是不是输入法自己的编辑”区分相同）：输入法每次上屏、替换，
/// 用户每按一个会改文字的键，计数加一。通知到来时计数变过，是编辑带动的光标移动，不算；计数没变而光标位置变了，
/// 才是用户点击移动了光标。不用文字总长判断：有的宿主报的总长随光标变化。回调在主线程上。宿主不发这些通知时什么也不做。
@MainActor
final class CaretObserver {
    private let app: AXUIElement
    private let observer: AXObserver
    private let moved: (Int) -> Void
    private let editSerial: () -> UInt64
    private(set) var focused: AXUIElement?
    private var lastCaret: Int?
    private var lastCount: Int?
    private var seenEdits: UInt64 = 0

    init?(pid: pid_t, editSerial: @escaping () -> UInt64, moved: @escaping (Int) -> Void) {
        guard AXIsProcessTrusted() else { return nil }
        var created: AXObserver?
        let callback: AXObserverCallback = { _, element, notification, refcon in
            guard let refcon else { return }
            let me = Unmanaged<CaretObserver>.fromOpaque(refcon).takeUnretainedValue()
            nonisolated(unsafe) let el = element
            let name = notification as String
            MainActor.assumeIsolated { me.handle(el, name) }
        }
        let status = AXObserverCreate(pid, callback, &created)
        guard status == .success, let created else {
            swapLog.info("observer: create failed \(status.rawValue)")
            return nil
        }
        app = AXUIElementCreateApplication(pid)
        observer = created
        self.moved = moved
        self.editSerial = editSerial
        seenEdits = editSerial()
        AXUIElementSetMessagingTimeout(app, 0.05)
        CFRunLoopAddSource(CFRunLoopGetMain(), AXObserverGetRunLoopSource(observer), .commonModes)
        let added = AXObserverAddNotification(observer, app, kAXFocusedUIElementChangedNotification as CFString, refcon)
        swapLog.info("observer: started, focus notification \(added.rawValue)")
        watchFocused()
    }

    private var refcon: UnsafeMutableRawPointer { Unmanaged.passUnretained(self).toOpaque() }

    func stop() {
        if let focused {
            AXObserverRemoveNotification(observer, focused, kAXSelectedTextChangedNotification as CFString)
        }
        AXObserverRemoveNotification(observer, app, kAXFocusedUIElementChangedNotification as CFString)
        CFRunLoopRemoveSource(CFRunLoopGetMain(), AXObserverGetRunLoopSource(observer), .commonModes)
        focused = nil
    }

    private func watchFocused() {
        if let focused {
            AXObserverRemoveNotification(observer, focused, kAXSelectedTextChangedNotification as CFString)
        }
        focused = nil
        lastCaret = nil
        lastCount = nil
        var value: CFTypeRef?
        let fs = AXUIElementCopyAttributeValue(app, kAXFocusedUIElementAttribute as CFString, &value)
        guard fs == .success, let value, CFGetTypeID(value) == AXUIElementGetTypeID() else {
            swapLog.info("observer: no focused element \(fs.rawValue)")
            return
        }
        let element = value as! AXUIElement
        AXUIElementSetMessagingTimeout(element, 0.05)
        var subrole: CFTypeRef?
        AXUIElementCopyAttributeValue(element, kAXSubroleAttribute as CFString, &subrole)
        guard subrole as? String != kAXSecureTextFieldSubrole as String else { return }
        let st = AXObserverAddNotification(observer, element, kAXSelectedTextChangedNotification as CFString, refcon)
        guard st == .success else {
            swapLog.info("observer: selection notification refused \(st.rawValue)")
            return
        }
        focused = element
        (lastCaret, lastCount) = Self.caret(of: element)
        swapLog.info("observer: watching field, caret \(self.lastCaret ?? -1) count \(self.lastCount ?? -1)")
    }

    private func handle(_ element: AXUIElement, _ name: String) {
        if name == kAXFocusedUIElementChangedNotification as String {
            watchFocused()
            return
        }
        guard name == kAXSelectedTextChangedNotification as String, let focused, CFEqual(element, focused) else { return }
        let (caret, count) = Self.caret(of: focused)
        let edits = editSerial()
        let byEdit = edits != seenEdits
        seenEdits = edits
        swapLog.info("observer: selection changed caret \(caret ?? -1) (was \(self.lastCaret ?? -1)) by edit \(byEdit)")
        defer { (lastCaret, lastCount) = (caret, count) }
        guard !byEdit, let caret, let lastCaret, caret != lastCaret, !IsSecureEventInputEnabled() else { return }
        moved(caret)
    }

    /// 光标位置（有选区时为 nil）与文字总长
    static func caret(of element: AXUIElement) -> (Int?, Int?) {
        var sel: CFTypeRef?
        var count: CFTypeRef?
        AXUIElementCopyAttributeValue(element, kAXNumberOfCharactersAttribute as CFString, &count)
        guard AXUIElementCopyAttributeValue(element, kAXSelectedTextRangeAttribute as CFString, &sel) == .success,
              let sel, CFGetTypeID(sel) == AXValueGetTypeID() else { return (nil, count as? Int) }
        var range = CFRange()
        guard AXValueGetValue(sel as! AXValue, .cfRange, &range), range.length == 0 else { return (nil, count as? Int) }
        return (range.location, count as? Int)
    }

    static func string(_ element: AXUIElement, _ range: NSRange) -> String? {
        var r = CFRange(location: range.location, length: range.length)
        guard let param = AXValueCreate(.cfRange, &r) else { return nil }
        var out: CFTypeRef?
        guard AXUIElementCopyParameterizedAttributeValue(element, kAXStringForRangeParameterizedAttribute as CFString,
                                                         param, &out) == .success else { return nil }
        return out as? String
    }

    /// 选中 range 再写入新文字（宿主不支持 IMK 按范围替换时用）
    static func replace(_ element: AXUIElement, _ range: NSRange, with text: String) -> Bool {
        var r = CFRange(location: range.location, length: range.length)
        guard let value = AXValueCreate(.cfRange, &r),
              AXUIElementSetAttributeValue(element, kAXSelectedTextRangeAttribute as CFString, value) == .success else {
            return false
        }
        return AXUIElementSetAttributeValue(element, kAXSelectedTextAttribute as CFString, text as CFString) == .success
    }
}

/// 光标换词：不在打字时，用户把光标移到已输入的文字上，候选窗列出可替换的同音词，
/// 按数字键或点击替换对应的一段。查词和打分在核心里（suzu_core_cursor_swap），这里只读写宿主文字：
/// 先用 IMK，宿主不给文字时改用辅助功能。替换前核对光标没动、原文还在原处，否则什么也不改。
@MainActor
final class CursorSwapper {
    struct Offer {
        let caret: Int                       // 列出候选时的光标位置（宿主文档的 UTF-16 下标）
        let options: [CoreHandle.SwapOption]
        let ranges: [NSRange]                // 各候选在宿主文档里的替换范围
        let originals: [String]              // 各候选替换掉的原文
        let element: AXUIElement?            // 非空：文字是经辅助功能读的，替换也走辅助功能
    }

    private static let readBefore = 40
    private static let readAfter = 24
    private static let delayMs = 60

    private(set) var offer: Offer?
    private(set) var pendingCaret: Int?
    private var token = 0

    /// 作废进行中的查询和已列出的候选
    func cancel() {
        token += 1
        pendingCaret = nil
        if offer != nil { offer = nil }
        SuzuApp.core?.cancelCursorSwap()
    }

    /// 稍等宿主更新选区，再读光标附近的文字去查；查到可列的候选时回调 show
    func schedule(client: IMKTextInput, focused: AXUIElement?, show: @escaping @MainActor (Offer) -> Void) {
        cancel()
        guard SuzuApp.cursorSwapEnabled, let core = SuzuApp.core else {
            swapLog.info("schedule: disabled or no core")
            return
        }
        swapLog.info("schedule")
        let current = token
        nonisolated(unsafe) let host = client
        nonisolated(unsafe) let element = focused
        Task { @MainActor [weak self] in
            try? await Task.sleep(for: .milliseconds(Self.delayMs))
            guard let self, self.token == current else {
                swapLog.info("schedule: superseded before read")
                return
            }
            guard let read = Self.read(host: host, element: element) else { return }
            self.pendingCaret = read.caret
            var before = read.before, after = read.after
            // 读取范围可能切开代理对：去掉开头、结尾不完整的字
            if let first = before.utf16.first, UTF16.isTrailSurrogate(first) { before = String(before.dropFirst()) }
            if let last = after.utf16.last, UTF16.isLeadSurrogate(last) { after = String(after.dropLast()) }
            let text = before + after
            let cursor = before.unicodeScalars.count
            let caret = read.caret
            let base = caret - before.utf16.count
            let scalars = Array(text.unicodeScalars)
            func han(_ i: Int) -> Bool { i >= 0 && i < scalars.count && (0x4E00...0x9FFF).contains(scalars[i].value) }
            guard han(cursor) || han(cursor - 1) else {
                swapLog.info("skip: no Han next to caret (cursor \(cursor) of \(scalars.count))")
                return
            }
            let viaAX = read.viaAX
            DispatchQueue.global(qos: .userInitiated).async {
                let t0 = Date()
                let options = core.cursorSwap(text: text, cursor: cursor)
                let ms = Int(Date().timeIntervalSince(t0) * 1000)
                Task { @MainActor [weak self] in
                    swapLog.info("""
                        core: \(options?.count ?? -1) options in \(ms) ms (cursor \(cursor) of \(scalars.count), \
                        han \(han(cursor - 1)) \(han(cursor)), ax \(viaAX))
                        """)
                    guard let self, self.token == current, let options, !options.isEmpty,
                          Self.read(host: host, element: element)?.caret == caret else { return }
                    self.pendingCaret = nil
                    func utf16(_ n: Int) -> Int { scalars.prefix(n).reduce(0) { $0 + $1.utf16.count } }
                    var ranges: [NSRange] = []
                    var originals: [String] = []
                    for o in options {
                        guard o.start >= 0, o.end <= scalars.count, o.start < o.end else { return }
                        let s = utf16(o.start)
                        ranges.append(NSRange(location: base + s, length: utf16(o.end) - s))
                        originals.append(String(String.UnicodeScalarView(scalars[o.start..<o.end])))
                    }
                    let offer = Offer(caret: caret, options: options, ranges: ranges, originals: originals,
                                      element: viaAX ? element : nil)
                    self.offer = offer
                    show(offer)
                }
            }
        }
    }

    private struct Read {
        let caret: Int
        let before: String
        let after: String
        let viaAX: Bool
    }

    /// 光标前后的文字：先问 IMK，宿主不给时改用辅助功能
    private static func read(host: IMKTextInput, element: AXUIElement?) -> Read? {
        let selection = host.selectedRange()
        if selection.location != NSNotFound, selection.length == 0 {
            let caret = selection.location
            let start = max(0, caret - readBefore)
            if let before = host.attributedSubstring(from: NSRange(location: start, length: caret - start))?.string,
               !before.isEmpty || caret == 0 {
                let total = host.length()
                let end = total > caret ? min(total, caret + readAfter) : caret
                let after = end > caret
                    ? host.attributedSubstring(from: NSRange(location: caret, length: end - caret))?.string ?? "" : ""
                return Read(caret: caret, before: before, after: after, viaAX: false)
            }
        }
        guard let element else {
            swapLog.info("skip: host gives no text and no AX element")
            return nil
        }
        let (caretAX, countAX) = CaretObserver.caret(of: element)
        guard let caret = caretAX, let count = countAX else {
            swapLog.info("skip: AX has no caret")
            return nil
        }
        let start = max(0, caret - readBefore)
        let end = min(count, caret + readAfter)
        guard let before = CaretObserver.string(element, NSRange(location: start, length: caret - start)) else {
            swapLog.info("skip: AX gives no text")
            return nil
        }
        let after = end > caret ? CaretObserver.string(element, NSRange(location: caret, length: end - caret)) ?? "" : ""
        return Read(caret: caret, before: before, after: after, viaAX: true)
    }

    /// 候选窗内容：替换范围不全相同时在注释里标出各自替换的原文
    func page(_ offer: Offer) -> CandidatePage {
        let mixed = Set(offer.ranges.map { "\($0.location):\($0.length)" }).count > 1
        let rows = offer.options.indices.map { i in
            CandidatePage.Row(text: offer.options[i].text, comment: mixed ? "替 \(offer.originals[i])" : nil,
                              label: "\(i + 1)")
        }
        return CandidatePage(rows: rows, highlighted: 0, number: 0, last: true)
    }

    /// 替换第 i 个候选。光标动过或原文已不在原处时不替换，返回 false
    @discardableResult
    func choose(_ i: Int, client: IMKTextInput) -> Bool {
        guard let offer, i >= 0, i < offer.options.count else { return false }
        cancel()
        let range = offer.ranges[i]
        let word = offer.options[i].text
        if let element = offer.element {
            guard CaretObserver.caret(of: element).0 == offer.caret,
                  CaretObserver.string(element, range) == offer.originals[i] else {
                swapLog.info("choose: text changed, not replaced (ax)")
                return false
            }
            let ok = CaretObserver.replace(element, range, with: word)
            if !ok { swapLog.info("choose: AX replace failed") }
            return ok
        }
        guard client.selectedRange().location == offer.caret,
              client.attributedSubstring(from: range)?.string == offer.originals[i] else {
            swapLog.info("choose: text changed, not replaced")
            return false
        }
        client.insertText(word, replacementRange: range)
        return true
    }

    /// 键盘上的数字 1～9 对应的下标；不是时返回 nil
    static func digitIndex(_ event: NSEvent) -> Int? {
        guard event.type == .keyDown,
              event.modifierFlags.intersection([.command, .control, .option, .shift]).isEmpty,
              let ch = event.charactersIgnoringModifiers, ch.count == 1, let d = Int(ch), d >= 1 else { return nil }
        return d - 1
    }

    /// 只移动光标的键：方向键、Home、End、Page Up、Page Down
    static func movesCaret(_ event: NSEvent) -> Bool {
        event.type == .keyDown && [123, 124, 125, 126, 115, 119, 116, 121].contains(event.keyCode)
    }
}
