import AppKit
import ApplicationServices
import InputMethodKit
import os

private let swapLog = Logger(subsystem: "izumiii.suzu.inputmethod.Suzu", category: "cursor-swap")

/// 监听宿主的光标移动（事件驱动，不轮询）：AXObserver 订阅焦点变化与当前输入框的选区变化。
/// 区分“用户移动了光标”和“编辑带动光标”靠文字本身：每次记下光标两侧的一小段文字，选区通知到来时按原位置重读，
/// 文字没变而光标变了才算用户移动；文字变了是编辑（打字、上屏、替换、宿主自己改字），只更新基准。
/// 不用编辑计数（按键与通知不一一对应），也不用文字总长（有的宿主报的总长随光标变化）。
/// 注册放在激活回调返回之后：激活回调里宿主正等着输入法，向它注册通知会超时（-25204）。回调在主线程上
@MainActor
final class CaretObserver {
    private static let window = 16

    private let app: AXUIElement
    private let observer: AXObserver
    private let moved: (Int) -> Void
    private(set) var focused: AXUIElement?
    private var baseline: (caret: Int, start: Int, text: String)?
    private var appWatched = false
    private var stopped = false

    init?(pid: pid_t, moved: @escaping (Int) -> Void) {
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
        AXUIElementSetMessagingTimeout(app, 0.1)
        CFRunLoopAddSource(CFRunLoopGetMain(), AXObserverGetRunLoopSource(observer), .commonModes)
        DispatchQueue.main.async { [weak self] in self?.register(retry: true) }
    }

    private var refcon: UnsafeMutableRawPointer { Unmanaged.passUnretained(self).toOpaque() }

    private func register(retry: Bool) {
        guard !stopped, !appWatched else { return }
        let st = AXObserverAddNotification(observer, app, kAXFocusedUIElementChangedNotification as CFString, refcon)
        appWatched = st == .success || st == .notificationAlreadyRegistered
        swapLog.info("observer: focus notification \(st.rawValue)")
        if appWatched {
            watchFocused()
        } else if retry {
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.3) { [weak self] in self?.register(retry: false) }
        }
    }

    func stop() {
        stopped = true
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
        baseline = nil
        var value: CFTypeRef?
        let fs = AXUIElementCopyAttributeValue(app, kAXFocusedUIElementAttribute as CFString, &value)
        guard fs == .success, let value, CFGetTypeID(value) == AXUIElementGetTypeID() else {
            swapLog.info("observer: no focused element \(fs.rawValue)")
            return
        }
        let element = value as! AXUIElement
        AXUIElementSetMessagingTimeout(element, 0.1)
        var subrole: CFTypeRef?
        AXUIElementCopyAttributeValue(element, kAXSubroleAttribute as CFString, &subrole)
        guard subrole as? String != kAXSecureTextFieldSubrole as String else { return }
        let st = AXObserverAddNotification(observer, element, kAXSelectedTextChangedNotification as CFString, refcon)
        guard st == .success || st == .notificationAlreadyRegistered else {
            swapLog.info("observer: selection notification refused \(st.rawValue)")
            return
        }
        focused = element
        baseline = Self.snapshot(element)
        swapLog.info("observer: watching field, caret \(self.baseline?.caret ?? -1)")
    }

    private func handle(_ element: AXUIElement, _ name: String) {
        if name == kAXFocusedUIElementChangedNotification as String {
            watchFocused()
            return
        }
        guard name == kAXSelectedTextChangedNotification as String, let focused, CFEqual(element, focused) else { return }
        let old = baseline
        let now = Self.snapshot(focused)
        baseline = now
        guard let old, let now, now.caret != old.caret, !IsSecureEventInputEnabled() else { return }
        // 按原位置重读：文字没变才是用户移动了光标
        let same = Self.string(focused, NSRange(location: old.start, length: old.text.utf16.count)) == old.text
        swapLog.info("observer: caret \(old.caret) -> \(now.caret), text unchanged \(same)")
        if same { moved(now.caret) }
    }

    /// 光标位置与两侧各 window 个 UTF-16 单元的文字；有选区或读不到时返回 nil
    private static func snapshot(_ element: AXUIElement) -> (caret: Int, start: Int, text: String)? {
        guard let caret = caret(of: element) else { return nil }
        let start = max(0, caret - window)
        guard let text = string(element, NSRange(location: start, length: caret - start + window))
                ?? string(element, NSRange(location: start, length: caret - start)) else { return nil }
        return (caret, start, text)
    }

    /// 光标位置（有选区时为 nil）
    static func caret(of element: AXUIElement) -> Int? {
        var sel: CFTypeRef?
        guard AXUIElementCopyAttributeValue(element, kAXSelectedTextRangeAttribute as CFString, &sel) == .success,
              let sel, CFGetTypeID(sel) == AXValueGetTypeID() else { return nil }
        var range = CFRange()
        guard AXValueGetValue(sel as! AXValue, .cfRange, &range), range.length == 0 else { return nil }
        return range.location
    }

    static func count(of element: AXUIElement) -> Int? {
        var v: CFTypeRef?
        guard AXUIElementCopyAttributeValue(element, kAXNumberOfCharactersAttribute as CFString, &v) == .success else {
            return nil
        }
        return v as? Int
    }

    static func string(_ element: AXUIElement, _ range: NSRange) -> String? {
        var r = CFRange(location: range.location, length: range.length)
        guard let param = AXValueCreate(.cfRange, &r) else { return nil }
        var out: CFTypeRef?
        guard AXUIElementCopyParameterizedAttributeValue(element, kAXStringForRangeParameterizedAttribute as CFString,
                                                         param, &out) == .success else { return nil }
        return out as? String
    }

    /// range 的屏幕矩形（Cocoa 坐标，原点在主屏左下）；读不到时返回 nil
    static func bounds(_ element: AXUIElement, _ range: NSRange) -> NSRect? {
        var r = CFRange(location: range.location, length: range.length)
        guard let param = AXValueCreate(.cfRange, &r) else { return nil }
        var out: CFTypeRef?
        guard AXUIElementCopyParameterizedAttributeValue(element, kAXBoundsForRangeParameterizedAttribute as CFString,
                                                         param, &out) == .success,
              let out, CFGetTypeID(out) == AXValueGetTypeID() else { return nil }
        var rect = CGRect.zero
        guard AXValueGetValue(out as! AXValue, .cgRect, &rect), rect.height > 0 else { return nil }
        let top = NSScreen.screens.first?.frame.maxY ?? 0
        return NSRect(x: rect.minX, y: top - rect.maxY, width: rect.width, height: rect.height)
    }

    /// 选中 range 再写入新文字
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

    /// 光标前后的文字。有辅助功能输入框时一律用它（通知、读取、替换同一套坐标），没有时才问 IMK
    private static func read(host: IMKTextInput, element: AXUIElement?) -> Read? {
        if let element {
            guard let caret = CaretObserver.caret(of: element) else {
                swapLog.info("skip: AX has no caret")
                return nil
            }
            let count = CaretObserver.count(of: element) ?? (caret + readAfter)
            let start = max(0, caret - readBefore)
            let end = min(max(count, caret), caret + readAfter)
            guard let before = CaretObserver.string(element, NSRange(location: start, length: caret - start)) else {
                swapLog.info("skip: AX gives no text")
                return nil
            }
            let after = end > caret ? CaretObserver.string(element, NSRange(location: caret, length: end - caret)) ?? "" : ""
            return Read(caret: caret, before: before, after: after, viaAX: true)
        }
        let selection = host.selectedRange()
        guard selection.location != NSNotFound, selection.length == 0 else {
            swapLog.info("skip: IMK selection unavailable")
            return nil
        }
        let caret = selection.location
        let start = max(0, caret - readBefore)
        guard let before = host.attributedSubstring(from: NSRange(location: start, length: caret - start))?.string else {
            swapLog.info("skip: host gives no text")
            return nil
        }
        // 光标后的文字不按 length() 截：有的宿主（如 Electron 应用）报的总长不对。按需要的长度读，读不到逐步缩短
        var after = ""
        for n in [readAfter, 8, 4, 2, 1] {
            if let s = host.attributedSubstring(from: NSRange(location: caret, length: n))?.string, !s.isEmpty {
                after = s
                break
            }
        }
        swapLog.info("imk read: before \(before.utf16.count) after \(after.utf16.count) (length() \(host.length()))")
        return Read(caret: caret, before: before, after: after, viaAX: false)
    }

    /// 候选窗的锚点：光标后一个字（行尾时取前一个字）的矩形，候选窗放在这一行下面
    static func anchor(_ offer: Offer, client: IMKTextInput) -> NSRect? {
        if let element = offer.element {
            return CaretObserver.bounds(element, NSRange(location: offer.caret, length: 1))
                ?? (offer.caret > 0 ? CaretObserver.bounds(element, NSRange(location: offer.caret - 1, length: 1)) : nil)
        }
        for r in [NSRange(location: offer.caret, length: 1), NSRange(location: max(0, offer.caret - 1), length: 1)] {
            let rect = client.firstRect(forCharacterRange: r, actualRange: nil)
            if rect.height > 0 { return rect }
        }
        return nil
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
            guard CaretObserver.caret(of: element) == offer.caret,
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

    /// 终端：光标与文字不属于可编辑的文本框，替换没有意义，不做光标换词
    static func unsupported(_ appID: String?) -> Bool {
        guard let appID else { return false }
        return ["com.googlecode.iterm2", "com.apple.Terminal", "dev.warp.Warp-Stable", "net.kovidgoyal.kitty",
                "com.github.wez.wezterm", "org.alacritty", "com.mitchellh.ghostty"].contains(appID)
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
