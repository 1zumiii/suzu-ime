import ApplicationServices
import Carbon
import Foundation
import os

/// One reader per activation. AX objects never leave the worker queue.
final class HostContextReader: Sendable {
    private struct State: Sendable {
        var stopped = false
        var readText = true
        var generation: UInt64
        var fieldIsSecure = false
        var fieldIsEditable = false
        /// 光标前文字、选区与推算记录。宿主可能还没把推算过的编辑反映到辅助功能接口上，期限内读到编辑前的文字时跳过
        var host = HostSnapshotState()
    }

    /// 上屏前冻结的基准：插入返回后，代次与样本计数都没变才在内存里接上上屏文字
    struct CommitBase: Sendable {
        fileprivate let generation: UInt64
        fileprivate let published: UInt64
    }

    private struct Read {
        let text: String
        let collapsed: Bool
    }

    private enum Sample {
        case unavailable, secure, field(Read?)
    }

    /// 宿主的编辑在这段时间内应当能从辅助功能接口读到
    private static let pendingWindow: UInt64 = 600_000_000

    /// This reference is only read and written on the serial AX worker.
    private final class Focus: @unchecked Sendable {
        var element: AXUIElement?
        var editable = false
    }

    private static let worker = DispatchQueue(label: "suzu.host-context", qos: .userInitiated)
    private static let timeout: Float = 0.05
    private static let contextLimit = 160

    private let session: SessionHandle
    private let pid: pid_t
    private let state: OSAllocatedUnfairLock<State>
    private let focus = Focus()
    private let timer: any DispatchSourceTimer
    private let privacyChanged: @Sendable () -> Void
    private let fieldFocused: @Sendable () -> Void

    /// fieldFocused：焦点从别处落进了能打字的输入框
    init(session: SessionHandle, pid: pid_t, generation: UInt64, privacyChanged: @escaping @Sendable () -> Void,
         fieldFocused: @escaping @Sendable () -> Void) {
        self.session = session
        self.pid = pid
        self.privacyChanged = privacyChanged
        self.fieldFocused = fieldFocused
        state = OSAllocatedUnfairLock(initialState: State(generation: generation))
        timer = DispatchSource.makeTimerSource(queue: Self.worker)
        timer.setEventHandler { [weak self] in self?.sample() }
        timer.schedule(deadline: .now(), repeating: .milliseconds(220), leeway: .milliseconds(25))
        timer.activate()
    }

    deinit { timer.cancel() }

    var fieldIsSecure: Bool { state.withLock { $0.fieldIsSecure } }
    /// 焦点在能打字的输入框里，密码框不算。应用刚到前台、还没点进输入框时，输入法也会被激活，光标位置也可能有，要看这个
    var fieldIsEditable: Bool { state.withLock { $0.fieldIsEditable } }

    func setComposing(_ composing: Bool) {
        state.withLock {
            guard $0.readText == composing else { return }
            $0.readText = !composing
            $0.generation += 1
        }
    }

    func invalidate() {
        state.withLock {
            guard !$0.stopped else { return }
            $0.generation += 1
            $0.host.clear()
            session.setHostContext(nil, generation: $0.generation)
        }
        rereadSoon()
    }

    /// 向宿主插入上屏文字之前调用，冻结当时的基准
    func freezeCommitBase() -> CommitBase? {
        state.withLock { $0.stopped ? nil : CommitBase(generation: $0.generation, published: $0.host.published) }
    }

    /// 上屏后：从冻结的基准在内存里接上上屏文字，立刻推给核心，只做一次。
    /// 紧接着开始组字时读取会被暂停，靠这份推算保持上文；之后读到的宿主快照会覆盖它。
    /// 插入期间读取线程已采纳新样本（可能已含上屏文字）或焦点变过时不拼接，清空上文等重读
    func appendCommit(_ text: String, since base: CommitBase?) {
        state.withLock { current in
            guard !current.stopped else { return }
            let frozen = base.flatMap { $0.generation == current.generation ? $0.published : nil }
            current.generation += 1
            let now = DispatchTime.now().uptimeNanoseconds
            let after = frozen.flatMap {
                current.host.commit(text, since: $0, limit: Self.contextLimit, now: now, window: Self.pendingWindow)
            }
            if after == nil { current.host.clear() }
            session.setHostContext(after, generation: current.generation)
        }
        rereadSoon()
    }

    /// 普通退格交给了应用。返回 false 表示删掉的可能是选区（上次读到的选区非空，或读得到的宿主里不知道选区），
    /// 光标前的文字无法推算
    func deleteBackward() -> Bool {
        estimate { before, collapsed in collapsed == true ? HostTextEstimate.deleteBackward(before) : nil }
    }

    /// 普通 Delete（向后删除）交给了应用：选区收拢时光标前不变。返回值同 deleteBackward
    func deleteForward() -> Bool {
        estimate { before, collapsed in collapsed == true ? before : nil }
    }

    /// 返回值同 deleteBackward
    private func estimate(_ next: @Sendable (String, Bool?) -> String?) -> Bool {
        let selectionKnownEmpty = state.withLock { current in
            guard !current.stopped else { return true }
            current.generation += 1
            let known = current.host.selectionKnownEmpty
            let text = current.host.estimate(now: DispatchTime.now().uptimeNanoseconds, window: Self.pendingWindow, next)
            session.setHostContext(text, generation: current.generation)
            return known
        }
        rereadSoon()
        return selectionKnownEmpty
    }

    private func rereadSoon() {
        timer.schedule(deadline: .now() + .milliseconds(45), repeating: .milliseconds(220), leeway: .milliseconds(25))
    }

    /// Invalidates even an AX call that is already running. Next activation starts at the returned generation.
    func stop() -> UInt64 {
        timer.cancel()
        return state.withLock {
            $0.stopped = true
            $0.generation += 1
            $0.host.clear()
            session.setHostContext(nil, generation: $0.generation)
            return $0.generation
        }
    }

    private func sample() {
        let request = state.withLock { $0 }
        guard !request.stopped else { return }
        if IsSecureEventInputEnabled() {
            privacyChanged()
            return
        }
        let previous = focus.element
        let result = read(readText: request.readText)
        let sameFocus = if let previous, let current = focus.element { CFEqual(previous, current) } else { false }
        if IsSecureEventInputEnabled() {
            privacyChanged()
            return
        }
        let editable = focus.editable
        let gained = state.withLock { current in
            guard !current.stopped else { return false }
            defer { current.fieldIsEditable = editable }
            return editable && !current.fieldIsEditable
        }
        if gained { fieldFocused() }
        let privacyDidChange = state.withLock { current in
            guard !current.stopped, current.generation == request.generation else { return false }
            let wasSecure = current.fieldIsSecure
            let read: Read?
            switch result {
            case .secure:
                current.fieldIsSecure = true
                read = nil
            case .field(let value):
                current.fieldIsSecure = false
                read = value
            case .unavailable:
                read = nil
            }
            // Keep pre-composition context only while the same field remains focused.
            if !request.readText, case .field = result, !wasSecure, sameFocus { return false }
            // 宿主还没反映刚推算过的编辑：读到的仍是编辑前某一层的文字，不能拿它覆盖推算
            let oldText = current.host.text
            guard current.host.accept(read.map { (text: $0.text, collapsed: $0.collapsed) }, sameFocus: sameFocus,
                                      now: DispatchTime.now().uptimeNanoseconds) else { return false }
            if oldText != current.host.text || wasSecure != current.fieldIsSecure {
                session.setHostContext(current.host.text, generation: current.generation)
            }
            return wasSecure != current.fieldIsSecure
        }
        if privacyDidChange { privacyChanged() }
    }

    private func read(readText: Bool) -> Sample {
        let previous = focus.element, wasEditable = focus.editable
        focus.element = nil
        focus.editable = false
        guard AXIsProcessTrusted() else { return .unavailable }
        let system = AXUIElementCreateSystemWide()
        AXUIElementSetMessagingTimeout(system, Self.timeout)
        guard let element = focusedElement(system) else { return .unavailable }
        focus.element = element
        AXUIElementSetMessagingTimeout(element, Self.timeout)
        var subrole: CFTypeRef?
        let subroleStatus = AXUIElementCopyAttributeValue(element, kAXSubroleAttribute as CFString, &subrole)
        guard subroleStatus == .success || subroleStatus == .noValue || subroleStatus == .attributeUnsupported else {
            return .unavailable
        }
        if subrole as? String == kAXSecureTextFieldSubrole as String { return .secure }
        if let previous, CFEqual(previous, element), wasEditable {
            focus.editable = true
        } else if let role = attribute(element, kAXRoleAttribute) as? String {
            focus.editable = [kAXTextFieldRole, kAXTextAreaRole, kAXComboBoxRole].contains(role)
        }
        guard readText, !IsSecureEventInputEnabled() else { return .field(nil) }
        guard let selection = attribute(element, kAXSelectedTextRangeAttribute),
              CFGetTypeID(selection) == AXValueGetTypeID() else { return .field(nil) }
        var range = CFRange()
        guard AXValueGetValue(selection as! AXValue, .cfRange, &range), range.location >= 0 else { return .field(nil) }
        // 光标在开头：光标前确实没有文字，与读不到区分开，上屏后才能在内存里接上
        if range.location == 0 { return .field(Read(text: "", collapsed: range.length == 0)) }
        let start = max(0, range.location - Self.contextLimit)
        var requested = CFRange(location: start, length: range.location - start)
        guard !IsSecureEventInputEnabled(), let parameter = AXValueCreate(.cfRange, &requested) else {
            return .field(nil)
        }
        var contents: CFTypeRef?
        guard AXUIElementCopyParameterizedAttributeValue(element, kAXStringForRangeParameterizedAttribute as CFString,
                                                         parameter, &contents) == .success,
              let text = contents as? String, !text.isEmpty, text.utf16.count <= Self.contextLimit,
              let current = focusedElement(system), CFEqual(current, element),
              let currentSelection = attribute(current, kAXSelectedTextRangeAttribute),
              CFEqual(selection, currentSelection) else { return .field(nil) }
        return .field(Read(text: text, collapsed: range.length == 0))
    }

    private func focusedElement(_ system: AXUIElement) -> AXUIElement? {
        guard let value = attribute(system, kAXFocusedUIElementAttribute),
              CFGetTypeID(value) == AXUIElementGetTypeID() else { return nil }
        let element = value as! AXUIElement
        var owner: pid_t = 0
        return AXUIElementGetPid(element, &owner) == .success && owner == pid ? element : nil
    }

    private func attribute(_ element: AXUIElement, _ name: String) -> CFTypeRef? {
        var value: CFTypeRef?
        return AXUIElementCopyAttributeValue(element, name as CFString, &value) == .success ? value : nil
    }
}
