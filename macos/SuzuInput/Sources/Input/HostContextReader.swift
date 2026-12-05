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
        var lastText: String?
    }

    private enum Sample {
        case unavailable, secure, field(String?)
    }

    /// This reference is only read and written on the serial AX worker.
    private final class Focus: @unchecked Sendable {
        var element: AXUIElement?
        var caret: Int?          // 上次读到的光标位置（无选区时）与文字总长，用来认出用户移动了光标
        var count: Int?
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
    private let caretMoved: @Sendable (Int) -> Void

    /// caretMoved：不在打字时光标位置变了、文字总长没变（用户点击或用方向键移动了光标），在工作线程上回调新位置
    init(session: SessionHandle, pid: pid_t, generation: UInt64, privacyChanged: @escaping @Sendable () -> Void,
         caretMoved: @escaping @Sendable (Int) -> Void = { _ in }) {
        self.session = session
        self.pid = pid
        self.privacyChanged = privacyChanged
        self.caretMoved = caretMoved
        state = OSAllocatedUnfairLock(initialState: State(generation: generation))
        timer = DispatchSource.makeTimerSource(queue: Self.worker)
        timer.setEventHandler { [weak self] in self?.sample() }
        timer.schedule(deadline: .now(), repeating: .milliseconds(220), leeway: .milliseconds(25))
        timer.activate()
    }

    deinit { timer.cancel() }

    var fieldIsSecure: Bool { state.withLock { $0.fieldIsSecure } }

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
            $0.lastText = nil
            session.setHostContext(nil, generation: $0.generation)
        }
        timer.schedule(deadline: .now() + .milliseconds(45), repeating: .milliseconds(220), leeway: .milliseconds(25))
    }

    /// Invalidates even an AX call that is already running. Next activation starts at the returned generation.
    func stop() -> UInt64 {
        timer.cancel()
        return state.withLock {
            $0.stopped = true
            $0.generation += 1
            $0.lastText = nil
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
        let previousCaret = focus.caret
        let previousCount = focus.count
        let result = read(readText: request.readText)
        let sameFocus = if let previous, let current = focus.element { CFEqual(previous, current) } else { false }
        if request.readText, sameFocus, let previousCaret, let previousCount, let caret = focus.caret,
           caret != previousCaret, focus.count == previousCount {
            caretMoved(caret)
        }
        if IsSecureEventInputEnabled() {
            privacyChanged()
            return
        }
        let privacyDidChange = state.withLock { current in
            guard !current.stopped, current.generation == request.generation else { return false }
            let wasSecure = current.fieldIsSecure
            let text: String?
            switch result {
            case .secure:
                current.fieldIsSecure = true
                text = nil
            case .field(let value):
                current.fieldIsSecure = false
                text = value
            case .unavailable:
                text = nil
            }
            // Keep pre-composition context only while the same field remains focused.
            if !request.readText, case .field = result, !wasSecure, sameFocus { return false }
            if current.lastText != text || wasSecure != current.fieldIsSecure {
                current.lastText = text
                session.setHostContext(text, generation: current.generation)
            }
            return wasSecure != current.fieldIsSecure
        }
        if privacyDidChange { privacyChanged() }
    }

    private func read(readText: Bool) -> Sample {
        focus.element = nil
        focus.caret = nil
        focus.count = nil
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
        guard readText, !IsSecureEventInputEnabled() else { return .field(nil) }
        guard let selection = attribute(element, kAXSelectedTextRangeAttribute),
              CFGetTypeID(selection) == AXValueGetTypeID() else { return .field(nil) }
        var range = CFRange()
        guard AXValueGetValue(selection as! AXValue, .cfRange, &range) else { return .field(nil) }
        if range.length == 0, let count = attribute(element, kAXNumberOfCharactersAttribute) as? Int {
            focus.caret = range.location
            focus.count = count
        }
        guard range.location > 0 else { return .field(nil) }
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
        return .field(text)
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
