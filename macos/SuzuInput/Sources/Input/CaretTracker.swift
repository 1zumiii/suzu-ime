import CoreGraphics
import Foundation
import os

/// 读一次宿主的结果
enum CaretProbe<Value> {
    /// 宿主作答，有值
    case value(Value)
    /// 宿主作答，但眼下没有可用的值（有选区、读不到这段文字、不是可编辑的输入框等）
    case none
    /// 超时或出错：宿主没有及时作答
    case failed

    var value: Value? {
        switch self {
        case .value(let v): return v
        case .none, .failed: return nil
        }
    }
}

/// 宿主送来的通知
enum CaretEvent {
    case focusChanged
    case selectionChanged
}

/// 光标的读写来源（实际是辅助功能，测试里是假读取器）。
/// 除了构造，所有方法和 onEvent 回调都只在 CaretTracker 的工作线程上调用
protocol CaretSource: AnyObject {
    var onEvent: ((CaretEvent) -> Void)? { get set }
    /// 订阅焦点变化
    func start() -> CaretProbe<Void>
    /// 改为跟随宿主当前的焦点；.value 表示已订阅这个输入框的选区变化，.none 表示当前没有可用的输入框
    func refocus() -> CaretProbe<Void>
    /// 宿主的辅助功能是叫醒的（Firefox）：叫醒前就在输入框里时不会再通知焦点变化，每次换词前要重新找输入框
    var wakesSlowly: Bool { get }
    /// 光标位置（宿主文档的 UTF-16 下标）；有选区时为 .none
    func caret() -> CaretProbe<Int>
    /// 当前选区（含长度为 0 的光标）
    func selection() -> CaretProbe<NSRange>
    func length() -> CaretProbe<Int>
    func text(_ range: NSRange) -> CaretProbe<String>
    /// range 的屏幕矩形（原点在主屏左上，与辅助功能一致）
    func bounds(_ range: NSRange) -> CaretProbe<CGRect>
    /// 把选区设为 range（替换的第一步，也用来把光标放回原处）
    func select(_ range: NSRange) -> CaretProbe<Void>
    /// 能否直接写入选区。有的宿主（如微信）只让设置选区，写入要改走输入法的上屏通道
    func canInsert() -> Bool
    /// 用 text 替换当前选区（替换的第二步）
    func insert(_ text: String) -> CaretProbe<Void>
    /// 退订全部通知
    func stop()
}

/// 串行执行器。CaretTracker 的工作状态只在这里读写，同一时刻最多一个跨进程调用在等宿主
protocol CaretExecutor: Sendable {
    func run(_ work: @escaping @Sendable () -> Void)
    func run(afterMs ms: Int, _ work: @escaping @Sendable () -> Void)
}

struct QueueExecutor: CaretExecutor {
    let queue: DispatchQueue

    func run(_ work: @escaping @Sendable () -> Void) { queue.async(execute: work) }

    func run(afterMs ms: Int, _ work: @escaping @Sendable () -> Void) {
        queue.asyncAfter(deadline: .now() + .milliseconds(ms), execute: work)
    }
}

/// 计数，只有数字，不含任何文字
struct CaretStats: Sendable, Equatable {
    /// 收到的选区通知
    var notifications = 0
    /// 被合并进同一次处理的选区通知
    var coalesced = 0
    /// 刚按过键（自身编辑、上屏、英文直通、方向键）而没有读宿主的处理
    var skippedForInput = 0
    /// 实际向宿主发出的读写操作
    var queries = 0
    /// 其中超时或出错的
    var failures = 0
    /// 连续失败后暂停读取的次数
    var suspensions = 0
    /// 换词读取请求（调度）
    var contextReads = 0
    /// 判定为用户移动了光标、回调出去的次数（实际触发）
    var moves = 0
    /// 调用返回时结果已作废（会话已结束）而丢弃的次数
    var discarded = 0
    /// 换词替换请求
    var writes = 0
    /// 其中实际写入成功的
    var replaced = 0
    /// 核对不通过而放弃的（有新按键、焦点变了、过了截止时间、光标或原文变了）
    var abandoned = 0
    /// 写到一半作废或失败、把光标放回原处的
    var restored = 0
    /// 换词的读取或定位因为开始之后有了新按键、过了截止时间而放弃的
    var expired = 0
    /// 单次操作的最长耗时
    var slowestMs: UInt64 = 0
}

/// 跟踪宿主光标，判断用户是否主动移动了光标，并替光标换词读写宿主文字。
///
/// 所有跨进程读写都在执行器上串行进行，调用方（主线程）只投递请求、在回调里拿结果，从不等宿主。
/// - 刚有按键或点击时（打字、上屏、删除、英文直通、方向键）收到的选区通知不读宿主，只把基准作废，
///   停手 inputWindow 之后补读一次基准。方向键与点击由调用方自己发起换词。
/// - 其余选区通知按原位置重读光标两侧的文字：文字没变而光标变了才算用户移动（例如鼠标），文字变了是编辑。
/// - 通知、换词读取与定位都合并：同一时刻最多一个在途操作，每种请求只留一个待处理的最新请求，旧请求直接作废。
/// - 换词的读取与定位各有截止时间，并带着开始时的按键代次：排队期间或读到一半有了新按键、过了截止时间就放弃，
///   不再继续读宿主。
/// - 连续 failureLimit 次超时或出错后暂停读取，直到焦点变化再试；同一步骤持续失败时，其他步骤的成功不清零它的计数。
/// - 焦点变化让 epoch 加一；带着旧 epoch 的核对与替换一律作废。stop 之后返回的结果全部丢弃。
/// - 焦点分四种状态：订阅中、超时、确认不支持、可用。只有确认不支持时调用方才改用 IMK，
///   订阅中和超时都跳过换词，避免在慢宿主上回到主线程同步读取。
/// - 替换分两步（先选中再写入）。写入前和两步之间都重新核对会话、焦点、按键代次与截止时间。
///   中途作废或出错时，只有确认会话、焦点、按键代次、选区与原文仍属于这次替换才把光标放回原处；
///   读不到或状态不明时不再改动宿主（辅助功能超时不等于宿主没有执行）。
final class CaretTracker: @unchecked Sendable {
    struct Context: Sendable {
        let epoch: UInt64
        let caret: Int
        let before: String
        let after: String
    }

    enum ContextResult: Sendable {
        case context(Context)
        /// 宿主确认没有可用的辅助功能输入框，且本会话没有出现过超时，调用方可以改用 IMK
        case noField
        /// 读不到、订阅未完成、超时、已暂停或已作废：跳过这次换词
        case skipped
    }

    enum ReplaceResult: Sendable {
        case replaced
        /// 已选中原文，写入交给了调用方的上屏通道
        case handedOver
        /// 核对不通过，宿主文字没有改动
        case skipped
        /// 写入出错或超时；已尝试把光标放回原处
        case failed
    }

    typealias Commit = @Sendable (_ stillOwned: @escaping @Sendable () -> Bool, _ giveUp: @escaping @Sendable () -> Void) -> Void

    enum Placement: @unchecked Sendable {
        /// 光标动过、焦点换过或已作废
        case moved
        /// 光标还在原处；矩形读不到时为 nil。writable：能否直接写入选区（见 CaretSource.canInsert）
        case placed(CGRect?, writable: Bool)
    }

    static let window = 16
    static let failureLimit = 3
    /// 选词后多久之内还可以写入宿主，超过就放弃
    static let replaceWindowMs = 250
    /// 选词的那个键可能漏进宿主时，等宿主处理完它再动手
    static let keySettleMs = 40

    /// 当前焦点的状态
    private enum Focus {
        /// 正在订阅，还不知道有没有可用的输入框
        case pending
        /// 订阅时宿主超时或出错
        case timedOut
        /// 宿主作答：没有可用的辅助功能输入框（未授权、不是可编辑的输入框、不支持通知等）
        case unsupported
        case ready
    }

    private struct Shared: Sendable {
        var stopped = false
        var paused = false
        var lastInput: UInt64 = 0
        /// 按键或点击的代次，每次输入加一
        var inputGeneration: UInt64 = 0
        var epoch: UInt64 = 0
        var stats = CaretStats()
    }

    private struct Baseline {
        let caret: Int
        let start: Int
        let text: String
    }

    /// 一次换词的凭据：开始时的按键代次与这一阶段的截止时间
    struct Ticket: Sendable {
        let generation: UInt64
        let deadline: UInt64
    }

    private struct ContextRequest {
        let ticket: Ticket?
        let before: Int
        let after: Int
        let done: @Sendable (ContextResult) -> Void
    }

    private struct PlaceRequest {
        let ticket: Ticket?
        let epoch: UInt64
        let caret: Int
        let done: @Sendable (Placement) -> Void
    }

    private static let log = Logger(subsystem: "izumiii.suzu.inputmethod.Suzu", category: "caret")

    private let source: CaretSource
    private let executor: CaretExecutor
    private let inputWindow: UInt64
    private let now: @Sendable () -> UInt64
    private let moved: @Sendable (Int) -> Void
    private let focusChanged: @Sendable () -> Void
    private let shared = OSAllocatedUnfairLock(initialState: Shared())

    // 以下只在执行器上读写
    private var focus = Focus.pending
    private var focused: Bool { focus == .ready }
    /// 本会话里宿主是否超时或出错过；出现过就不再建议调用方改用 IMK
    private var sawFailure = false
    /// 本次焦点订阅超时后是否已经重试过
    private var focusRetried = false
    private var epoch: UInt64 = 0
    private var baseline: Baseline?
    private var focusPending = false
    private var selectionPending = false
    private var passScheduled = false
    private var refreshScheduled = false
    private var failureRun = 0
    /// 各步骤各自的连续失败次数：只有某一步持续超时时，其他步骤的成功不会把它清零
    private var stepFailures: [Step: Int] = [:]
    private var suspended = false
    private var contextRequest: ContextRequest?
    private var placeRequest: PlaceRequest?

    init(source: CaretSource, executor: CaretExecutor, inputWindowMs: Int = 350,
         now: @escaping @Sendable () -> UInt64 = { DispatchTime.now().uptimeNanoseconds / 1_000_000 },
         moved: @escaping @Sendable (Int) -> Void, focusChanged: @escaping @Sendable () -> Void = {}) {
        self.source = source
        self.executor = executor
        inputWindow = UInt64(max(0, inputWindowMs))
        self.now = now
        self.moved = moved
        self.focusChanged = focusChanged
    }

    // MARK: - 调用方（任意线程，不等宿主）

    /// 订阅焦点变化。放到执行器上做：激活回调里宿主正等着输入法，向它注册通知会超时
    func start() {
        executor.run { [self] in
            source.onEvent = { [weak self] event in self?.receive(event) }
            register(retry: true)
        }
    }

    /// 有按键或点击：之后一小段时间里的选区变化当作这次输入带动的，不读宿主
    func noteInput() {
        let t = now()
        shared.withLock {
            $0.lastInput = t
            $0.inputGeneration &+= 1
        }
    }

    /// 正在组字或功能关闭时暂停读取
    func setPaused(_ paused: Bool) {
        let resumed = shared.withLock { s -> Bool in
            let was = s.paused
            s.paused = paused
            return was && !paused
        }
        guard resumed else { return }
        executor.run { [self] in
            if !isStopped, focused, baseline == nil { scheduleRefresh() }
        }
    }

    /// 结束跟踪。已经在等宿主的调用不能中途取消，它返回后结果会被丢弃
    func stop() {
        let first = shared.withLock { s -> Bool in
            let was = s.stopped
            s.stopped = true
            return !was
        }
        guard first else { return }
        executor.run { [self] in
            finishContextRequest()
            source.onEvent = nil
            source.stop()
            let s = stats
            Self.log.debug("caret stop notifications=\(s.notifications) coalesced=\(s.coalesced) skipped=\(s.skippedForInput) queries=\(s.queries) failures=\(s.failures) suspensions=\(s.suspensions) reads=\(s.contextReads) moves=\(s.moves) discarded=\(s.discarded) writes=\(s.writes) replaced=\(s.replaced) abandoned=\(s.abandoned) restored=\(s.restored) expired=\(s.expired) slowestMs=\(s.slowestMs)")
        }
    }

    var stats: CaretStats { shared.withLock { $0.stats } }

    /// 当前焦点的代次，换焦点时加一
    var currentEpoch: UInt64 { shared.withLock { $0.epoch } }

    /// 开始一次换词：记下当前的按键代次，并定下这一阶段读写宿主的截止时间
    func ticket(ms: Int) -> Ticket {
        let generation = shared.withLock { $0.inputGeneration }
        return Ticket(generation: generation, deadline: now() &+ UInt64(max(0, ms)))
    }

    /// 同一次换词的下一阶段：按键代次不变，截止时间从现在重新算
    func extend(_ ticket: Ticket, ms: Int) -> Ticket {
        Ticket(generation: ticket.generation, deadline: now() &+ UInt64(max(0, ms)))
    }

    /// 读光标前后的文字。只保留最新的一个请求，被顶替的以 .skipped 结束。
    /// 带 ticket 时，排队期间或读到一半有了新按键、过了截止时间也以 .skipped 结束；done 在执行器上调用
    func readContext(ticket: Ticket? = nil, before: Int, after: Int, done: @escaping @Sendable (ContextResult) -> Void) {
        shared.withLock { $0.stats.contextReads += 1 }
        executor.run { [self] in
            guard !isStopped else {
                done(.skipped)
                return
            }
            if let old = contextRequest {
                shared.withLock { $0.stats.coalesced += 1 }
                old.done(.skipped)
            }
            contextRequest = ContextRequest(ticket: ticket, before: before, after: after, done: done)
            schedulePass()
        }
    }

    /// 核对焦点和光标都没变，再读候选窗的锚点（光标后一个字，行尾时取前一个字）。
    /// 与读取一样只保留最新的一个请求，被顶替、过期或焦点已变的以 .moved 结束；done 在执行器上调用
    func place(ticket: Ticket? = nil, epoch expected: UInt64, caret: Int,
               done: @escaping @Sendable (Placement) -> Void) {
        executor.run { [self] in
            guard !isStopped else {
                done(.moved)
                return
            }
            if let old = placeRequest {
                shared.withLock { $0.stats.coalesced += 1 }
                old.done(.moved)
            }
            placeRequest = PlaceRequest(ticket: ticket, epoch: expected, caret: caret, done: done)
            schedulePass()
        }
    }

    /// 替换 range。调用时记下按键代次，并定下截止时间（withinMs 之后）。
    /// 写入前核对会话、暂停状态、焦点、按键代次、截止时间、光标和原文；两步之间再核对一次，并确认选区正是 range。
    /// 任何一项不符都不写入，已经选中时把光标放回原处。done 在执行器上调用。
    /// 宿主不让直接写入选区时调用 commit，由它像平时上屏一样替换选区；动手前须再调一次 stillOwned，没能上屏时调用 giveUp。
    /// typed 是选词按的键，只在宿主可能把它也写进文字时传（Qt 5）：稍等宿主处理完，确实漏进去了就连它一起换掉
    func replace(epoch expected: UInt64, caret: Int, range: NSRange, original: String, with word: String,
                 typed: String? = nil, withinMs: Int = CaretTracker.replaceWindowMs,
                 commit: Commit? = nil,
                 done: @escaping @Sendable (ReplaceResult) -> Void = { _ in }) {
        let location = range.location, length = range.length
        let deadline = now() &+ UInt64(max(0, withinMs))
        let generation = shared.withLock { s -> UInt64 in
            s.stats.writes += 1
            return s.inputGeneration
        }
        let work: @Sendable () -> Void = { [self] in
            let check = WriteCheck(epoch: expected, generation: generation, deadline: deadline)
            var target = (range: NSRange(location: location, length: length), caret: caret, original: original)
            if let typed, valid(check) { target = including(typed, target) }
            let result = write(target.range, caret: target.caret, original: target.original,
                               word: word, check: check, commit: commit)
            shared.withLock {
                switch result {
                case .replaced, .handedOver: $0.stats.replaced += 1
                case .skipped: $0.stats.abandoned += 1
                case .failed: break
                }
            }
            done(result)
        }
        if typed == nil { executor.run(work) } else { executor.run(afterMs: Self.keySettleMs, work) }
    }

    /// 按的键已写在光标处时，把它并进要替换的一段；没有漏进去则原样返回
    private func including(_ typed: String, _ target: (range: NSRange, caret: Int, original: String))
        -> (range: NSRange, caret: Int, original: String) {
        let n = typed.utf16.count, offset = target.caret - target.range.location
        guard offset >= 0, offset <= target.range.length, probe(.caret, source.caret()).value == target.caret + n,
              probe(.text, source.text(NSRange(location: target.caret, length: n))).value == typed else { return target }
        let original = (target.original as NSString).replacingCharacters(in: NSRange(location: offset, length: 0), with: typed)
        return (NSRange(location: target.range.location, length: target.range.length + n), target.caret + n, original)
    }

    /// 光标后一个字是汉字时才值得查：核心只查从光标处开始和跨过光标的各段，句尾、标点前查不出东西
    static func swappable(_ scalars: [Unicode.Scalar], cursor: Int) -> Bool {
        cursor >= 0 && cursor < scalars.count && (0x4E00...0x9FFF).contains(scalars[cursor].value)
    }

    // MARK: - 执行器

    private var isStopped: Bool { shared.withLock { $0.stopped } }

    /// 调用返回后检查：会话已结束时记一次丢弃
    private func discardIfStopped() -> Bool {
        shared.withLock { s -> Bool in
            if s.stopped { s.stats.discarded += 1 }
            return s.stopped
        }
    }

    private func register(retry: Bool) {
        guard !isStopped else { return }
        switch probe(.start, source.start()) {
        case .value:
            focusPending = true
            schedulePass()
        case .failed where retry:
            executor.run(afterMs: 300) { [self] in register(retry: false) }
        case .failed:
            focus = .timedOut
        case .none:
            focus = .unsupported
        }
    }

    private func receive(_ event: CaretEvent) {
        guard !isStopped else { return }
        switch event {
        case .focusChanged:
            focusPending = true
            focusRetried = false
        case .selectionChanged:
            let merged = selectionPending
            shared.withLock {
                $0.stats.notifications += 1
                if merged { $0.stats.coalesced += 1 }
            }
            guard focused else { return }
            selectionPending = true
        }
        schedulePass()
    }

    private func schedulePass() {
        guard !passScheduled else { return }
        passScheduled = true
        executor.run { [self] in pass() }
    }

    private func pass() {
        passScheduled = false
        guard !isStopped else {
            finishContextRequest()
            return
        }
        if focusPending {
            focusPending = false
            follow()
        }
        if selectionPending {
            selectionPending = false
            selectionChanged()
        }
        if let request = contextRequest {
            contextRequest = nil
            serve(request)
        }
        if let request = placeRequest {
            placeRequest = nil
            serve(request)
        }
    }

    private func finishContextRequest() {
        contextRequest?.done(.skipped)
        contextRequest = nil
        placeRequest?.done(.moved)
        placeRequest = nil
    }

    /// 这次换词已经过期：开始之后有了新按键，或过了这一阶段的截止时间。过期时记一次
    private func expired(_ ticket: Ticket?) -> Bool {
        guard let ticket else { return false }
        let generation = shared.withLock { $0.inputGeneration }
        let gone = generation != ticket.generation || now() > ticket.deadline
        if gone { shared.withLock { $0.stats.expired += 1 } }
        return gone
    }

    /// 焦点变了：作废旧基准和旧 epoch，清掉失败计数，重新订阅
    private func follow() {
        epoch &+= 1
        let e = epoch
        shared.withLock { $0.epoch = e }
        // 第一次订阅不算焦点变化；之后每次都让调用方收起旧焦点上的换词
        if e > 1 { focusChanged() }
        baseline = nil
        focus = .pending
        failureRun = 0
        stepFailures.removeAll()
        suspended = false
        let result = probe(.refocus, source.refocus())
        guard !discardIfStopped() else { return }
        switch result {
        case .value:
            focus = .ready
            scheduleRefresh()
        case .none:
            focus = .unsupported
        case .failed:
            focus = .timedOut
            // 宿主一时没回：稍后重订一次，仍不行就等下一次焦点变化
            guard !focusRetried else { return }
            focusRetried = true
            let e = epoch
            executor.run(afterMs: 300) { [self] in
                guard !isStopped, epoch == e, focus == .timedOut else { return }
                focusPending = true
                schedulePass()
            }
        }
    }

    private func sinceInput() -> (paused: Bool, elapsed: UInt64) {
        let t = now()
        let (paused, last) = shared.withLock { ($0.paused, $0.lastInput) }
        return (paused, t >= last ? t - last : 0)
    }

    private func selectionChanged() {
        guard focused else { return }
        let (paused, elapsed) = sinceInput()
        if paused || suspended {
            baseline = nil
            return
        }
        if elapsed < inputWindow {
            // 这次输入带动的光标变化：不读宿主，停手后补读基准
            baseline = nil
            shared.withLock { $0.stats.skippedForInput += 1 }
            scheduleRefresh(afterMs: Int(inputWindow - elapsed))
            return
        }
        let old = baseline
        baseline = nil
        guard let current = snapshot(), !discardIfStopped() else { return }
        baseline = current
        // 没有可靠的基准时宁可不换词，保证正常输入
        guard let old, current.caret != old.caret else { return }
        // 按原位置重读：文字没变才是用户移动了光标
        let range = NSRange(location: old.start, length: old.text.utf16.count)
        guard probe(.text, source.text(range)).value == old.text, !discardIfStopped() else { return }
        shared.withLock { $0.stats.moves += 1 }
        moved(current.caret)
    }

    private func scheduleRefresh(afterMs delay: Int = 0) {
        guard !refreshScheduled else { return }
        refreshScheduled = true
        executor.run(afterMs: delay) { [self] in
            refreshScheduled = false
            refresh()
        }
    }

    /// 补读基准。还在连续输入时继续往后推，打字期间不读宿主
    private func refresh() {
        guard !isStopped, focused, baseline == nil, !suspended else { return }
        let (paused, elapsed) = sinceInput()
        guard !paused else { return }
        if elapsed < inputWindow {
            scheduleRefresh(afterMs: Int(inputWindow - elapsed))
            return
        }
        let current = snapshot()
        if !discardIfStopped() { baseline = current }
    }

    /// 光标位置与两侧各 window 个 UTF-16 单元的文字；有选区或读不到时返回 nil
    private func snapshot() -> Baseline? {
        guard let caret = probe(.caret, source.caret()).value else { return nil }
        let start = max(0, caret - Self.window)
        let text: String?
        switch probe(.text, source.text(NSRange(location: start, length: caret - start + Self.window))) {
        case .value(let t):
            text = t
        case .none:
            text = probe(.text, source.text(NSRange(location: start, length: caret - start))).value
        case .failed:
            return nil
        }
        guard let text else { return nil }
        return Baseline(caret: caret, start: start, text: text)
    }

    private func serve(_ request: ContextRequest) {
        let ticket = request.ticket
        guard !expired(ticket) else {
            request.done(.skipped)
            return
        }
        if source.wakesSlowly, !suspended, focus != .pending {
            if case .value = probe(.refocus, source.refocus()) { focus = .ready } else { focus = .timedOut }
        }
        switch focus {
        case .ready:
            break
        case .unsupported:
            request.done(sawFailure ? .skipped : .noField)
            return
        case .pending, .timedOut:
            request.done(.skipped)
            return
        }
        guard !suspended, let caret = probe(.caret, source.caret()).value, !discardIfStopped(), !expired(ticket) else {
            request.done(.skipped)
            return
        }
        let count = probe(.length, source.length()).value ?? (caret + request.after)
        let start = max(0, caret - request.before)
        let end = min(max(count, caret), caret + request.after)
        guard !expired(ticket),
              let before = probe(.text, source.text(NSRange(location: start, length: caret - start))).value,
              !expired(ticket) else {
            request.done(.skipped)
            return
        }
        let after = end > caret ? probe(.text, source.text(NSRange(location: caret, length: end - caret))).value ?? "" : ""
        guard !suspended, !discardIfStopped(), !expired(ticket) else {
            request.done(.skipped)
            return
        }
        request.done(.context(Context(epoch: epoch, caret: caret, before: before, after: after)))
    }

    private func serve(_ request: PlaceRequest) {
        let caret = request.caret
        guard !expired(request.ticket), focused, !suspended, request.epoch == epoch,
              probe(.caret, source.caret()).value == caret, !discardIfStopped(), !expired(request.ticket) else {
            request.done(.moved)
            return
        }
        var rect = probe(.bounds, source.bounds(NSRange(location: caret, length: 1))).value
        if rect == nil, caret > 0, !expired(request.ticket) {
            rect = probe(.bounds, source.bounds(NSRange(location: caret - 1, length: 1))).value
        }
        request.done(discardIfStopped() || expired(request.ticket) ? .moved : .placed(rect, writable: source.canInsert()))
    }

    private struct WriteCheck {
        let epoch: UInt64
        let generation: UInt64
        let deadline: UInt64
    }

    /// 会话没结束、没有暂停（开始组字或功能已关闭）、焦点没变（也没有待处理的焦点变化）、
    /// 选词之后没有新按键、还没过截止时间
    private func valid(_ check: WriteCheck) -> Bool {
        guard !discardIfStopped(), !focusPending, focused, !suspended, check.epoch == epoch else { return false }
        let (paused, generation) = shared.withLock { ($0.paused, $0.inputGeneration) }
        return !paused && generation == check.generation && now() <= check.deadline
    }

    private func write(_ range: NSRange, caret: Int, original: String, word: String, check: WriteCheck,
                       commit: Commit?) -> ReplaceResult {
        guard valid(check), probe(.caret, source.caret()).value == caret, valid(check),
              probe(.text, source.text(range)).value == original, valid(check) else { return .skipped }
        switch probe(.select, source.select(range)) {
        case .value:
            break
        case .none:
            // 宿主拒绝设置选区，文字和光标都没动
            return .skipped
        case .failed:
            // 超时的设置可能已经或稍后才生效：确认选区仍是这次选中的才放回光标
            restoreIfOwned(range, caret: caret, original: original, check: check)
            return .failed
        }
        // 两步之间：用户可能刚按了键、点了别处或换了焦点。只在状态仍属于这次替换时放回光标
        let current = probe(.selection, source.selection()).value
        guard current == range, valid(check) else {
            restoreIfOwned(range, caret: caret, original: original, check: check)
            return .skipped
        }
        if let commit, !source.canInsert() {
            commit({ [self] in stillCurrent(check) },
                   { [self] in executor.run { self.release(range, caret: caret, original: original, epoch: check.epoch) } })
            return .handedOver
        }
        guard case .value = probe(.insert, source.insert(word)) else {
            // 写入可能已经生效：原文仍被选中才放回光标
            restoreIfOwned(range, caret: caret, original: original, check: check)
            return .failed
        }
        return .replaced
    }

    /// 任意线程可用的核对：会话、暂停状态、焦点代次、按键代次、截止时间都没变
    private func stillCurrent(_ check: WriteCheck) -> Bool {
        let s = shared.withLock { $0 }
        return !s.stopped && !s.paused && s.epoch == check.epoch && s.inputGeneration == check.generation && now() <= check.deadline
    }

    /// 宿主状态是否仍属于这次替换：会话没结束、焦点和代次没变、选词之后没有新输入
    private func owns(_ check: WriteCheck) -> Bool {
        guard !discardIfStopped(), !focusPending, focused, check.epoch == epoch else { return false }
        return shared.withLock { $0.inputGeneration } == check.generation
    }

    /// 只有确认选区仍是这次选中的 range、原文还在、且 owns 成立时才放回光标；读不到或不符时不碰宿主
    private func restoreIfOwned(_ range: NSRange, caret: Int, original: String, check: WriteCheck) {
        guard owns(check), case .value(let selected) = probe(.selection, source.selection(), force: true),
              selected == range, owns(check),
              case .value(let text) = probe(.text, source.text(range), force: true), text == original,
              owns(check) else { return }
        restore(caret)
    }

    /// 交出去的替换没能上屏：原文还选中着就取消选中，免得下一个键把它盖掉。
    /// 放弃多半正是因为又按了键，所以不看按键代次；选区或原文变过说明那个键已经生效，不再动它
    private func release(_ range: NSRange, caret: Int, original: String, epoch expected: UInt64) {
        guard !discardIfStopped(), !focusPending, focused, expected == epoch,
              probe(.selection, source.selection(), force: true).value == range,
              probe(.text, source.text(range), force: true).value == original else { return }
        restore(caret)
    }

    /// 把光标放回选词时的位置，取消第一步留下的选区
    private func restore(_ caret: Int) {
        shared.withLock { $0.stats.restored += 1 }
        _ = probe(.select, source.select(NSRange(location: caret, length: 0)), force: true)
    }

    /// 一次跨进程调用属于哪一步，用来分别累计失败
    private enum Step: Hashable {
        case start, refocus, caret, selection, length, text, bounds, select, insert
    }

    /// 发出一次读写并记账。暂停期间不碰宿主，直接当作失败；force 用于把光标放回原处，暂停时也要做。
    /// 连续失败达到 failureLimit 次（不论哪一步），或同一步连续失败达到 failureLimit 次（中间其他步骤成功也不清零），
    /// 都暂停读取，直到焦点变化
    private func probe<T>(_ step: Step, _ call: @autoclosure () -> CaretProbe<T>, force: Bool = false) -> CaretProbe<T> {
        guard force || !suspended else { return .failed }
        let begin = now()
        let result = call()
        let took = now() &- begin
        let failed: Bool
        if case .failed = result { failed = true } else { failed = false }
        failureRun = failed ? failureRun + 1 : 0
        let stepRun = failed ? (stepFailures[step] ?? 0) + 1 : 0
        stepFailures[step] = stepRun
        if failed { sawFailure = true }
        let suspend = failed && (failureRun >= Self.failureLimit || stepRun >= Self.failureLimit)
        if suspend {
            suspended = true
            baseline = nil
            Self.log.info("caret reads suspended until focus changes after \(Self.failureLimit) failures in a row")
        }
        shared.withLock {
            $0.stats.queries += 1
            if failed { $0.stats.failures += 1 }
            if suspend { $0.stats.suspensions += 1 }
            $0.stats.slowestMs = max($0.stats.slowestMs, took)
        }
        return result
    }
}
