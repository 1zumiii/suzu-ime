import AppKit
import ApplicationServices
import InputMethodKit

/// 光标换词专用的辅助功能线程。所有会话共用这一条线程，同一时刻最多一个跨进程辅助功能调用在等宿主回复；
/// 订阅、通知回调、读取、替换都在这里，主线程从不同步等宿主
final class AXWorker: CaretExecutor, @unchecked Sendable {
    static let shared = AXWorker()

    private let loop: CFRunLoop

    private init() {
        final class Box: @unchecked Sendable { var loop: CFRunLoop? }
        let box = Box()
        let ready = DispatchSemaphore(value: 0)
        let thread = Thread {
            box.loop = CFRunLoopGetCurrent()
            // 没有输入源时运行循环会立即返回，添加一个端口，使运行循环持续等待
            RunLoop.current.add(NSMachPort(), forMode: .default)
            ready.signal()
            RunLoop.current.run()
        }
        thread.name = "suzu.caret-ax"
        thread.qualityOfService = .userInitiated
        thread.start()
        ready.wait()
        loop = box.loop!
    }

    func run(_ work: @escaping @Sendable () -> Void) {
        CFRunLoopPerformBlock(loop, CFRunLoopMode.defaultMode.rawValue, work)
        CFRunLoopWakeUp(loop)
    }

    func run(afterMs ms: Int, _ work: @escaping @Sendable () -> Void) {
        let timer = CFRunLoopTimerCreateWithHandler(kCFAllocatorDefault, CFAbsoluteTimeGetCurrent() + Double(ms) / 1000,
                                                    0, 0, 0) { _ in work() }
        CFRunLoopAddTimer(loop, timer, .defaultMode)
    }
}

/// 用辅助功能读写宿主光标：AXObserver 订阅焦点变化与当前输入框的选区变化（事件驱动，不轮询）。
/// 只在 AXWorker 线程上使用，AX 对象不离开这条线程。每次调用最多等宿主 timeout 秒
final class AXCaretSource: CaretSource {
    private static let timeout: Float = 0.05

    var onEvent: ((CaretEvent) -> Void)?
    private let pid: pid_t
    private let app: AXUIElement
    private var observer: AXObserver?
    private var focused: AXUIElement?

    init(pid: pid_t) {
        self.pid = pid
        app = AXUIElementCreateApplication(pid)
        AXUIElementSetMessagingTimeout(app, Self.timeout)
    }

    private var refcon: UnsafeMutableRawPointer { Unmanaged.passUnretained(self).toOpaque() }

    /// 超时与一般错误算失败；未实现、不支持、没有值、输入框已失效是宿主明确作答，算没有可用的值
    private static func miss<T>(_ status: AXError) -> CaretProbe<T> {
        switch status {
        case .cannotComplete, .failure: return .failed
        default: return .none
        }
    }

    func start() -> CaretProbe<Void> {
        guard AXIsProcessTrusted() else { return .none }
        if observer == nil {
            var created: AXObserver?
            let callback: AXObserverCallback = { _, element, notification, refcon in
                guard let refcon else { return }
                Unmanaged<AXCaretSource>.fromOpaque(refcon).takeUnretainedValue().receive(element, notification as String)
            }
            guard AXObserverCreate(pid, callback, &created) == .success, let created else { return .none }
            observer = created
            CFRunLoopAddSource(CFRunLoopGetCurrent(), AXObserverGetRunLoopSource(created), .defaultMode)
        }
        guard let observer else { return .none }
        let st = AXObserverAddNotification(observer, app, kAXFocusedUIElementChangedNotification as CFString, refcon)
        return st == .success || st == .notificationAlreadyRegistered ? .value(()) : Self.miss(st)
    }

    func refocus() -> CaretProbe<Void> {
        unwatch()
        guard let observer else { return .none }
        var value: CFTypeRef?
        let fs = AXUIElementCopyAttributeValue(app, kAXFocusedUIElementAttribute as CFString, &value)
        guard fs == .success else { return Self.miss(fs) }
        guard let value, CFGetTypeID(value) == AXUIElementGetTypeID() else { return .none }
        let element = value as! AXUIElement
        AXUIElementSetMessagingTimeout(element, Self.timeout)
        var subrole: CFTypeRef?
        let ss = AXUIElementCopyAttributeValue(element, kAXSubroleAttribute as CFString, &subrole)
        if ss == .cannotComplete { return .failed }
        guard subrole as? String != kAXSecureTextFieldSubrole as String else { return .none }
        let st = AXObserverAddNotification(observer, element, kAXSelectedTextChangedNotification as CFString, refcon)
        guard st == .success || st == .notificationAlreadyRegistered else { return Self.miss(st) }
        focused = element
        return .value(())
    }

    private func unwatch() {
        if let observer, let focused {
            AXObserverRemoveNotification(observer, focused, kAXSelectedTextChangedNotification as CFString)
        }
        focused = nil
    }

    private func receive(_ element: AXUIElement, _ name: String) {
        if name == kAXFocusedUIElementChangedNotification as String {
            onEvent?(.focusChanged)
            return
        }
        guard name == kAXSelectedTextChangedNotification as String, let focused, CFEqual(element, focused) else { return }
        onEvent?(.selectionChanged)
    }

    func caret() -> CaretProbe<Int> {
        switch selection() {
        case .value(let range): return range.length == 0 ? .value(range.location) : .none
        case .none: return .none
        case .failed: return .failed
        }
    }

    func selection() -> CaretProbe<NSRange> {
        guard let focused, !IsSecureEventInputEnabled() else { return .none }
        var sel: CFTypeRef?
        let st = AXUIElementCopyAttributeValue(focused, kAXSelectedTextRangeAttribute as CFString, &sel)
        guard st == .success else { return Self.miss(st) }
        guard let sel, CFGetTypeID(sel) == AXValueGetTypeID() else { return .none }
        var range = CFRange()
        guard AXValueGetValue(sel as! AXValue, .cfRange, &range) else { return .none }
        return .value(NSRange(location: range.location, length: range.length))
    }

    func length() -> CaretProbe<Int> {
        guard let focused else { return .none }
        var v: CFTypeRef?
        let st = AXUIElementCopyAttributeValue(focused, kAXNumberOfCharactersAttribute as CFString, &v)
        guard st == .success else { return Self.miss(st) }
        guard let n = v as? Int else { return .none }
        return .value(n)
    }

    func text(_ range: NSRange) -> CaretProbe<String> {
        guard let focused, !IsSecureEventInputEnabled() else { return .none }
        var r = CFRange(location: range.location, length: range.length)
        guard let param = AXValueCreate(.cfRange, &r) else { return .none }
        var out: CFTypeRef?
        let st = AXUIElementCopyParameterizedAttributeValue(focused, kAXStringForRangeParameterizedAttribute as CFString,
                                                            param, &out)
        guard st == .success else { return Self.miss(st) }
        guard let s = out as? String else { return .none }
        return .value(s)
    }

    func bounds(_ range: NSRange) -> CaretProbe<CGRect> {
        guard let focused else { return .none }
        var r = CFRange(location: range.location, length: range.length)
        guard let param = AXValueCreate(.cfRange, &r) else { return .none }
        var out: CFTypeRef?
        let st = AXUIElementCopyParameterizedAttributeValue(focused, kAXBoundsForRangeParameterizedAttribute as CFString,
                                                            param, &out)
        guard st == .success else { return Self.miss(st) }
        guard let out, CFGetTypeID(out) == AXValueGetTypeID() else { return .none }
        var rect = CGRect.zero
        guard AXValueGetValue(out as! AXValue, .cgRect, &rect), rect.height > 0 else { return .none }
        return .value(rect)
    }

    func select(_ range: NSRange) -> CaretProbe<Void> {
        guard let focused, !IsSecureEventInputEnabled() else { return .none }
        var r = CFRange(location: range.location, length: range.length)
        guard let value = AXValueCreate(.cfRange, &r) else { return .none }
        let st = AXUIElementSetAttributeValue(focused, kAXSelectedTextRangeAttribute as CFString, value)
        return st == .success ? .value(()) : Self.miss(st)
    }

    func insert(_ text: String) -> CaretProbe<Void> {
        guard let focused, !IsSecureEventInputEnabled() else { return .none }
        let st = AXUIElementSetAttributeValue(focused, kAXSelectedTextAttribute as CFString, text as CFString)
        return st == .success ? .value(()) : Self.miss(st)
    }

    func stop() {
        guard let observer else { return }
        unwatch()
        AXObserverRemoveNotification(observer, app, kAXFocusedUIElementChangedNotification as CFString)
        CFRunLoopRemoveSource(CFRunLoopGetCurrent(), AXObserverGetRunLoopSource(observer), .defaultMode)
        self.observer = nil
    }
}

/// 主线程这一侧的光标监听：把请求交给 AXWorker 上的 CaretTracker，结果回到主线程。
/// 判断“用户移动了光标”的规则见 CaretTracker
@MainActor
final class CaretObserver {
    private let tracker: CaretTracker

    init?(pid: pid_t, moved: @escaping @MainActor @Sendable (Int) -> Void) {
        guard AXIsProcessTrusted() else { return nil }
        tracker = CaretTracker(source: AXCaretSource(pid: pid), executor: AXWorker.shared,
                               moved: { caret in Task { @MainActor in moved(caret) } })
        tracker.start()
    }

    func stop() { tracker.stop() }

    /// 每次按键、点击都调用：之后的选区变化当作这次输入带动的
    func noteInput() { tracker.noteInput() }

    func setPaused(_ paused: Bool) { tracker.setPaused(paused) }

    /// 开始一次换词：之后的按键作废这次换词的读取与定位
    func ticket(ms: Int) -> CaretTracker.Ticket { tracker.ticket(ms: ms) }

    func extend(_ ticket: CaretTracker.Ticket, ms: Int) -> CaretTracker.Ticket { tracker.extend(ticket, ms: ms) }

    func context(ticket: CaretTracker.Ticket, before: Int, after: Int) async -> CaretTracker.ContextResult {
        await withCheckedContinuation { c in
            tracker.readContext(ticket: ticket, before: before, after: after) { c.resume(returning: $0) }
        }
    }

    func place(ticket: CaretTracker.Ticket, epoch: UInt64, caret: Int) async -> CaretTracker.Placement {
        await withCheckedContinuation { c in
            tracker.place(ticket: ticket, epoch: epoch, caret: caret) { c.resume(returning: $0) }
        }
    }

    /// 选词时同步调用：按键代次和截止时间从这一刻算起。done 在辅助功能线程上调用
    func replace(epoch: UInt64, caret: Int, range: NSRange, original: String, with word: String,
                 done: @escaping @Sendable (CaretTracker.ReplaceResult) -> Void = { _ in }) {
        tracker.replace(epoch: epoch, caret: caret, range: range, original: original, with: word, done: done)
    }

    /// 辅助功能的屏幕矩形（原点在主屏左上）换成 Cocoa 坐标（原点在主屏左下）
    static func cocoaRect(_ rect: CGRect) -> NSRect {
        let top = NSScreen.screens.first?.frame.maxY ?? 0
        return NSRect(x: rect.minX, y: top - rect.maxY, width: rect.width, height: rect.height)
    }
}

/// 光标换词：不在打字时，用户把光标移到已输入的文字上，候选窗列出可替换的同音词，
/// 按数字键或点击替换对应的一段。查词和打分在核心里（suzu_core_cursor_swap），这里只读写宿主文字：
/// 有辅助功能输入框时经 CaretObserver 在后台读写，没有时才问 IMK。替换前核对光标没动、原文还在原处，否则什么也不改。
@MainActor
final class CursorSwapper {
    struct Offer {
        let caret: Int                       // 列出候选时的光标位置（宿主文档的 UTF-16 下标）
        let options: [CoreHandle.SwapOption]
        let ranges: [NSRange]                // 各候选在宿主文档里的替换范围
        let originals: [String]              // 各候选替换掉的原文
        let epoch: UInt64?                   // 非空：文字是经辅助功能读的，替换也走辅助功能（焦点代次）
        let anchor: NSRect?                  // 经辅助功能读到的候选窗锚点
    }

    private static let readBefore = 40
    private static let readAfter = 24
    private static let delayMs = 60
    /// 从发起换词到读完光标附近文字的期限（含等待宿主更新选区的 delayMs）
    private static let readBudgetMs = 400
    /// 查完词之后核对光标、取锚点的期限
    private static let placeBudgetMs = 200

    private(set) var offer: Offer?
    private(set) var pendingCaret: Int?
    private var token = 0

    /// 作废进行中的查询和已列出的候选
    func cancel() {
        token += 1
        pendingCaret = nil
        if offer != nil { offer = nil }
        if MacInputFeatures.cursorSwapAvailable { SuzuApp.core?.cancelCursorSwap() }
    }

    /// 稍等宿主更新选区，再读光标附近的文字去查；查到可列的候选时回调 show。
    /// 辅助功能读写都在后台，读不到、宿主太慢或结果过期时跳过这次换词，不影响输入。
    /// 读取与定位各有期限（readBudgetMs、placeBudgetMs），选词后的替换另有期限（CaretTracker.replaceWindowMs）；
    /// 核心查词的耗时不计在内
    func schedule(client: IMKTextInput, observer: CaretObserver?, show: @escaping @MainActor (Offer) -> Void) {
        cancel()
        guard SuzuApp.cursorSwapEnabled, let core = SuzuApp.core else {
            return
        }
        let current = token
        nonisolated(unsafe) let host = client
        // 发起时就记下按键代次：之后再有按键，排队中的读取与定位都直接作废
        let ticket = observer?.ticket(ms: Self.readBudgetMs)
        Task { @MainActor [weak self] in
            try? await Task.sleep(for: .milliseconds(Self.delayMs))
            guard let self, self.token == current else {
                return
            }
            let result: CaretTracker.ContextResult
            if let observer, let ticket {
                result = await observer.context(ticket: ticket, before: Self.readBefore, after: Self.readAfter)
            } else {
                // 没有辅助功能权限时才改用 IMK；有权限却没有监听（例如功能是激活之后才打开的）时跳过，
                // 不在主线程上同步读宿主
                result = AXIsProcessTrusted() ? .skipped : .noField
            }
            let read: Read
            switch result {
            case .context(let c):
                read = Read(caret: c.caret, before: c.before, after: c.after, epoch: c.epoch)
            case .noField:
                guard let r = Self.read(host: host) else { return }
                read = r
            case .skipped:
                return
            }
            guard self.token == current else { return }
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
            guard CaretTracker.swappable(scalars, cursor: cursor) else {
                return
            }
            let epoch = read.epoch
            DispatchQueue.global(qos: .userInitiated).async {
                let options = core.cursorSwap(text: text, cursor: cursor)
                Task { @MainActor [weak self] in
                    guard let self, self.token == current, let options, !options.isEmpty else { return }
                    // 核对光标没动；经辅助功能读的顺便取候选窗锚点
                    var anchor: NSRect?
                    if let epoch {
                        guard let observer, let ticket,
                              case .placed(let rect) = await observer.place(
                                  ticket: observer.extend(ticket, ms: Self.placeBudgetMs), epoch: epoch, caret: caret),
                              self.token == current else { return }
                        anchor = rect.map { CaretObserver.cocoaRect($0) }
                    } else {
                        guard Self.read(host: host)?.caret == caret else { return }
                    }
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
                                      epoch: epoch, anchor: anchor)
                    self.offer = offer
                    show(offer)
                }
            }
        }
    }

    private struct Read: Sendable {
        let caret: Int
        let before: String
        let after: String
        let epoch: UInt64?
    }

    /// 经 IMK 读光标前后的文字（宿主没有可用的辅助功能输入框时）
    private static func read(host: IMKTextInput) -> Read? {
        let selection = host.selectedRange()
        guard selection.location != NSNotFound, selection.length == 0 else {
            return nil
        }
        let caret = selection.location
        let start = max(0, caret - readBefore)
        guard let before = host.attributedSubstring(from: NSRange(location: start, length: caret - start))?.string else {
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
        return Read(caret: caret, before: before, after: after, epoch: nil)
    }

    /// 候选窗的锚点：光标后一个字（行尾时取前一个字）的矩形，候选窗放在这一行下面
    static func anchor(_ offer: Offer, client: IMKTextInput) -> NSRect? {
        if offer.epoch != nil { return offer.anchor }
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

    /// 替换第 i 个候选。返回 true 只表示这次选择已处理，不表示宿主已经改动：
    /// 经辅助功能的替换交给后台，在截止时间内核对按键代次、焦点、光标和原文后才写入，结果计入 CaretTracker 的计数；
    /// 经 IMK 的光标动过或原文已不在原处时不替换，返回 false
    @discardableResult
    func choose(_ i: Int, client: IMKTextInput, observer: CaretObserver?) -> Bool {
        guard let offer, i >= 0, i < offer.options.count else { return false }
        cancel()
        let range = offer.ranges[i]
        let word = offer.options[i].text
        if let epoch = offer.epoch {
            guard let observer else { return false }
            observer.replace(epoch: epoch, caret: offer.caret, range: range, original: offer.originals[i], with: word)
            return true
        }
        guard client.selectedRange().location == offer.caret,
              client.attributedSubstring(from: range)?.string == offer.originals[i] else {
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
