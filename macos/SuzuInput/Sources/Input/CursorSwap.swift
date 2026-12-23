import AppKit
import ApplicationServices
import InputMethodKit

/// 光标换词专用的辅助功能线程。所有会话共用这一条线程，同一时刻最多一个跨进程辅助功能调用在等宿主回复；
/// 订阅、通知回调、读取、替换都在这里，主线程从不同步等宿主
final class AXWorker: CaretExecutor, @unchecked Sendable {
    private static let lock = NSLock()
    nonisolated(unsafe) private static var current: AXWorker?
    static var shared: AXWorker {
        lock.withLock {
            if let current { return current }
            let made = AXWorker()
            current = made
            return made
        }
    }

    /// 结束这条线程。已经排队的工作先做完；停用前端时调用
    static func stopShared() {
        guard let worker = lock.withLock({ let w = current; current = nil; return w }) else { return }
        worker.run {
            worker.flag.stopped = true
            CFRunLoopStop(worker.loop)
        }
    }

    private final class Flag: @unchecked Sendable { var stopped = false }   // 只在这条线程上读写
    private let flag = Flag()
    private let loop: CFRunLoop

    private init() {
        final class Box: @unchecked Sendable { var loop: CFRunLoop? }
        let box = Box()
        let ready = DispatchSemaphore(value: 0)
        let flag = self.flag
        let thread = Thread {
            box.loop = CFRunLoopGetCurrent()
            // 没有输入源时运行循环会立即返回，添加一个端口，使运行循环持续等待
            RunLoop.current.add(NSMachPort(), forMode: .default)
            ready.signal()
            while !flag.stopped { _ = RunLoop.current.run(mode: .default, before: .distantFuture) }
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

    let wakesSlowly: Bool

    init(pid: pid_t) {
        self.pid = pid
        wakesSlowly = CursorSwapper.isFirefox(NSRunningApplication(processIdentifier: pid)?.bundleIdentifier)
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
        if wakesSlowly {
            // Firefox 平时不开辅助功能，有程序查询应用的角色时才开；没开时焦点只能取到窗口
            var role: CFTypeRef?
            _ = AXUIElementCopyAttributeValue(app, kAXRoleAttribute as CFString, &role)
        }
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

    func canInsert() -> Bool {
        // Firefox 自称可写，实际只插入、不删掉选中的原文
        guard let focused, !wakesSlowly else { return false }
        var settable = DarwinBoolean(false)
        // 问不到时照旧直接写，由写入的结果说明
        return AXUIElementIsAttributeSettable(focused, kAXSelectedTextAttribute as CFString, &settable) != .success || settable.boolValue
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

    init?(pid: pid_t, moved: @escaping @MainActor @Sendable (Int) -> Void,
          focusChanged: @escaping @MainActor @Sendable () -> Void) {
        guard AXIsProcessTrusted() else { return nil }
        tracker = CaretTracker(source: AXCaretSource(pid: pid), executor: AXWorker.shared,
                               moved: { caret in Task { @MainActor in moved(caret) } },
                               focusChanged: { Task { @MainActor in focusChanged() } })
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
    func replace(epoch: UInt64, caret: Int, range: NSRange, original: String, with word: String, typed: String?,
                 commit: @escaping @MainActor @Sendable () -> Bool) {
        tracker.replace(epoch: epoch, caret: caret, range: range, original: original, with: word, typed: typed, commit: { stillOwned, giveUp in
            Task { @MainActor in if !stillOwned() || !commit() { giveUp() } }
        })
    }

    /// 辅助功能的屏幕矩形（原点在主屏左上）换成 Cocoa 坐标（原点在主屏左下）
    static func cocoaRect(_ rect: CGRect) -> NSRect {
        let top = NSScreen.screens.first?.frame.maxY ?? 0
        return NSRect(x: rect.minX, y: top - rect.maxY, width: rect.width, height: rect.height)
    }
}

/// 光标换词：不在打字时，用户把光标移到已输入的文字上，候选窗列出可替换的同音词，
/// 按数字键或点击替换对应的一段。查词和打分在核心里（suzu_core_cursor_swap），这里只读写宿主文字。
/// 读写只走辅助功能（CaretObserver，在后台线程上）：没有权限、监听还没建好或宿主不支持时不做换词，
/// 主线程从不为换词同步读宿主。替换前核对光标没动、原文还在原处，否则什么也不改。
@MainActor
final class CursorSwapper {
    struct Offer {
        let caret: Int                       // 列出候选时的光标位置（宿主文档的 UTF-16 下标）
        let options: [CoreHandle.SwapOption]
        let ranges: [NSRange]                // 各候选在宿主文档里的替换范围
        let originals: [String]              // 各候选替换掉的原文
        let epoch: UInt64                    // 读取时的焦点代次，替换时核对
        let anchor: NSRect?                  // 候选窗锚点（Cocoa 坐标）
        let writable: Bool                   // 宿主能否直接写入选区；不能时选词按的键可能漏进宿主
    }

    private static let readBefore = 40
    private static let readAfter = 24
    private static let delayMs = 60
    /// 从发起换词到读完光标附近文字的期限（含等待宿主更新选区的 delayMs）
    private static let readBudgetMs = 400
    /// 查完词之后核对光标、取锚点的期限（不超过整次期限的剩余时间）
    private static let placeBudgetMs = 200
    /// 整次换词（读取、查词、定位）共用的绝对期限，从发起时算。到期还没列出候选就作废，
    /// 并通知核心撤掉排队中的打分；核心里已经在算的一批算完才释放（核心另有自己的整次期限）
    private static let totalBudgetMs = 900

    private(set) var offer: Offer?
    private(set) var pendingCaret: Int?
    private var token = 0
    /// 核心里有这次换词的查词在跑：作废时才通知核心，平时按键不碰推理引擎
    private var querying = false

    /// 作废进行中的查询和已列出的候选（候选窗由调用方收起）
    func cancel() {
        token += 1
        pendingCaret = nil
        if offer != nil { offer = nil }
        if querying {
            querying = false
            SuzuApp.core?.cancelCursorSwap()
        }
    }

    /// 稍等宿主更新选区，再读光标附近的文字去查；查到可列的候选时回调 show。
    /// 辅助功能读写都在后台，读不到、宿主太慢或结果过期时跳过这次换词，不影响输入
    func schedule(observer: CaretObserver?, show: @escaping @MainActor (Offer) -> Void) {
        cancel()
        guard SuzuApp.cursorSwapEnabled, let core = SuzuApp.core, let observer else {
            return
        }
        let current = token
        let deadline = Self.nowMs() + UInt64(Self.totalBudgetMs)
        // 发起时就记下按键代次：之后再有按键，排队中的读取与定位都直接作废
        let ticket = observer.ticket(ms: Self.readBudgetMs)
        Task { @MainActor [weak self] in
            try? await Task.sleep(for: .milliseconds(Self.totalBudgetMs))
            guard let self, self.token == current, self.offer == nil else { return }
            self.cancel()
        }
        Task { @MainActor [weak self] in
            try? await Task.sleep(for: .milliseconds(Self.delayMs))
            guard let self, self.token == current else {
                return
            }
            guard case .context(let read) = await observer.context(ticket: ticket, before: Self.readBefore,
                                                                   after: Self.readAfter),
                  self.token == current else { return }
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
            self.querying = true
            DispatchQueue.global(qos: .userInitiated).async {
                let options = core.cursorSwap(text: text, cursor: cursor)
                Task { @MainActor [weak self] in
                    guard let self, self.token == current else { return }
                    self.querying = false
                    guard let options, !options.isEmpty else { return }
                    // 核对光标没动，顺便取候选窗锚点；只用整次期限的剩余时间
                    let now = Self.nowMs()
                    guard now < deadline,
                          case .placed(let rect, let writable) = await observer.place(
                              ticket: observer.extend(ticket, ms: min(Self.placeBudgetMs, Int(deadline - now))),
                              epoch: epoch, caret: caret),
                          self.token == current else { return }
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
                                      epoch: epoch, anchor: rect.map { CaretObserver.cocoaRect($0) },
                                      writable: writable)
                    self.offer = offer
                    show(offer)
                }
            }
        }
    }

    private static func nowMs() -> UInt64 { DispatchTime.now().uptimeNanoseconds / 1_000_000 }

    /// 候选窗内容：替换范围不全相同时在注释里写出各自替换的原文
    func page(_ offer: Offer) -> CandidatePage {
        let mixed = Set(offer.ranges.map { "\($0.location):\($0.length)" }).count > 1
        let rows = offer.options.indices.map { i in
            CandidatePage.Row(text: offer.options[i].text, comment: mixed ? offer.originals[i] : nil,
                              label: "\(i + 1)")
        }
        return CandidatePage(rows: rows, highlighted: 0, number: 0, last: true)
    }

    /// 替换第 i 个候选。返回 true 只表示这次选择已处理，不表示宿主已经改动：
    /// 替换交给后台，在截止时间内核对按键代次、焦点、光标和原文后才写入，结果计入 CaretTracker 的计数
    /// 宿主不让直接写入时由 commit 上屏，没能上屏时它返回 false
    @discardableResult
    func choose(_ i: Int, typed: String?, observer: CaretObserver?, commit: @escaping @MainActor @Sendable (String) -> Bool) -> Bool {
        guard let offer, i >= 0, i < offer.options.count else { return false }
        cancel()
        guard let observer else { return false }
        let word = offer.options[i].text
        observer.replace(epoch: offer.epoch, caret: offer.caret, range: offer.ranges[i], original: offer.originals[i],
                         with: word, typed: offer.writable ? nil : typed) { commit(word) }
        return true
    }

    nonisolated static func isFirefox(_ appID: String?) -> Bool { appID?.hasPrefix("org.mozilla.") == true }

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
