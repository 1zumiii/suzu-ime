import AppKit
import Carbon
import InputMethodKit

@objc(SuzuInputController)
@MainActor
final class SuzuInputController: IMKInputController, @unchecked Sendable {
    private nonisolated static let busyMessage = "AI 重排已暂停"
    private weak var host: IMKTextInput?
    private var appID: String?
    private var session: SessionHandle?
    private var reader: HostContextReader?
    private var generation: UInt64 = 0
    private var activation = UUID()
    private var snapshot: Snapshot?
    private var candidates: CandidatePage?
    private var keys = RimeKeyTranslator()
    private let inline = InlinePresenter()
    private var secure = false
    private var anchor: NSRect?
    private var statusUntil: TimeInterval = 0
    private var applying = false

    override func activateServer(_ sender: Any!) {
        super.activateServer(sender)
        // IMK delivers these Objective-C callbacks on the input server's main run loop.
        nonisolated(unsafe) let client = sender as? IMKTextInput
        MainActor.assumeIsolated {
            if let client { start(client) }
        }
    }

    override func deactivateServer(_ sender: Any!) {
        MainActor.assumeIsolated {
            finish(commit: !secure && !IsSecureEventInputEnabled() && reader?.fieldIsSecure != true)
        }
        super.deactivateServer(sender)
    }

    override func inputControllerWillClose() {
        MainActor.assumeIsolated { finish(commit: false) }
        super.inputControllerWillClose()
    }

    override func hidePalettes() {
        MainActor.assumeIsolated {
            if SuzuApp.active === self { SuzuApp.panel.hide() }
            anchor = nil
            statusUntil = 0
        }
    }

    override func recognizedEvents(_ sender: Any!) -> Int {
        Int(NSEvent.EventTypeMask([.keyDown, .flagsChanged, .leftMouseDown]).rawValue)
    }

    override func handle(_ event: NSEvent!, client sender: Any!) -> Bool {
        guard let event, let client = sender as? IMKTextInput else { return false }
        nonisolated(unsafe) let callbackClient = client
        nonisolated(unsafe) let callbackEvent = event
        return MainActor.assumeIsolated { handleEvent(callbackEvent, in: callbackClient) }
    }

    private func handleEvent(_ event: NSEvent, in client: IMKTextInput) -> Bool {
        guard !applying else { return false }
        if SuzuApp.active !== self { start(client) }
        host = client
        guard !updatePrivacy(), let session else { return false }
        if event.type == .leftMouseDown {
            return handleClick(in: client)
        }
        guard let key = keys.translate(event) else {
            if event.type == .keyDown { reader?.invalidate() }
            return false
        }
        guard let next = session.processKey(keycode: key.code, modifiers: key.modifiers) else { return false }
        apply(next, to: client)
        if event.type == .keyDown, !next.handled { reader?.invalidate() }
        return next.handled
    }

    override func commitComposition(_ sender: Any!) {
        MainActor.assumeIsolated { run(SUZU_CMD_COMMIT_COMPOSITION) }
    }

    override func menu() -> NSMenu! {
        let menu = NSMenu()
        menu.autoenablesItems = false
        let status = MainActor.assumeIsolated { SuzuApp.core?.aiStatus() }
        if status?.state == Int32(SUZU_AI_TRIPPED.rawValue) {
            let stalled = status?.trip_reason == Int32(SUZU_TRIP_STALLED.rawValue)
            let item = NSMenuItem(title: stalled ? "AI 推理无响应" : "恢复 AI 重排",
                                  action: #selector(restoreAI), keyEquivalent: "")
            item.target = self
            item.isEnabled = !stalled
            menu.addItem(item)
        } else if status?.state == Int32(SUZU_AI_BUSY.rawValue) {
            let item = NSMenuItem(title: Self.busyMessage, action: nil, keyEquivalent: "")
            item.isEnabled = false
            menu.addItem(item)
        }
        // IMK throws on an empty menu while building the menus dictionary, then drops the client
        // connection and deactivates the server. Return nil, as IMKInputController does by default.
        return menu.items.isEmpty ? nil : menu
    }

    @objc private func restoreAI() { SuzuApp.core?.resetAI() }

    fileprivate func endIfFrontmostChanged(to bundleID: String?) {
        if let appID, appID != bundleID { finish(commit: false) }
    }

    fileprivate func finish(commit: Bool) {
        guard SuzuApp.active === self else { return }
        let wasApplying = applying
        applying = true
        defer { applying = wasApplying }
        stopReader()
        activation = UUID()
        statusUntil = 0
        anchor = nil
        SuzuApp.active = nil
        SuzuApp.panel.hide()
        if let session {
            if !commit { _ = session.command(SUZU_CMD_CLEAR_COMPOSITION) }
            let final = session.deactivate()
            if commit, let final, let host {
                apply(final, to: host, updatePanel: false)
            }
        }
        clearMarkedText()
        snapshot = nil
        candidates = nil
        host = nil
        appID = nil
        secure = false
        keys = RimeKeyTranslator()
    }

    fileprivate func showBusyNotice() {
        guard !applying, !updatePrivacy(), let host else { return }
        let deadline = ProcessInfo.processInfo.systemUptime + 1.6
        statusUntil = deadline
        updatePanel(for: host)
        Task { @MainActor [weak self] in
            try? await Task.sleep(for: .milliseconds(1650))
            guard let self, SuzuApp.active === self, self.statusUntil == deadline, let host = self.host else { return }
            self.statusUntil = 0
            self.updatePanel(for: host)
        }
    }

    private func start(_ client: IMKTextInput) {
        SuzuApp.active?.finish(commit: false)
        activation = UUID()
        SuzuApp.active = self
        host = client
        appID = client.bundleIdentifier()
        secure = IsSecureEventInputEnabled()
        session = session ?? SuzuApp.core?.makeSession()
        if let initial = session?.activate(appID: appID, secureInput: secure), !secure { apply(initial, to: client) }
        if !secure { startReader() }
    }

    private func startReader() {
        guard reader == nil, let session, let appID,
              let frontmost = NSWorkspace.shared.frontmostApplication,
              frontmost.bundleIdentifier == appID else { return }
        let current = activation
        reader = HostContextReader(session: session, pid: frontmost.processIdentifier, generation: generation) {
            Task { @MainActor in
                guard let active = SuzuApp.active, active.activation == current else { return }
                active.updatePrivacy()
            }
        }
    }

    private func stopReader() {
        if let reader {
            generation = reader.stop()
            self.reader = nil
        }
    }

    @discardableResult
    private func updatePrivacy() -> Bool {
        let eventIsSecure = IsSecureEventInputEnabled()
        let nowSecure = eventIsSecure || reader?.fieldIsSecure == true
        guard nowSecure != secure else {
            if !nowSecure { startReader() }
            return nowSecure
        }
        secure = nowSecure
        if nowSecure {
            if eventIsSecure { stopReader() } else { reader?.invalidate() }
            SuzuApp.panel.hide()
            anchor = nil
            statusUntil = 0
            snapshot = nil
            candidates = nil
            keys = RimeKeyTranslator()
            _ = session?.command(SUZU_CMD_CLEAR_COMPOSITION)
            _ = session?.activate(appID: appID, secureInput: true)
            applying = true
            clearMarkedText()
            applying = false
        } else {
            // Start with an empty Rime history when returning from a secure field.
            stopReader()
            _ = session?.deactivate()
            session = SuzuApp.core?.makeSession()
            activation = UUID()
            if let initial = session?.activate(appID: appID, secureInput: false), let host {
                apply(initial, to: host)
            }
            startReader()
        }
        return nowSecure
    }

    private func apply(_ next: Snapshot, to client: IMKTextInput, updatePanel: Bool = true) {
        let wasApplying = applying
        applying = true
        defer { applying = wasApplying }
        if snapshot == nil || next.changed & UInt32(SUZU_CHANGED_CANDIDATES) != 0 {
            candidates = next.candidateCount > 0 ? CandidatePage(next) : nil
        }
        snapshot = next
        reader?.setComposing(next.composing)
        let composition = InlineComposition(text: next.preedit, caret: next.caret,
                                            selectedStart: next.selectedStart, selectedEnd: next.selectedEnd)
        inline.apply(commit: next.commitText, composition: composition,
                     insert: client.insertText(_:replacementRange:),
                     mark: client.setMarkedText(_:selectionRange:replacementRange:)) { [weak self] style, range in
            self?.mark(forStyle: style, at: range) as? [NSAttributedString.Key: Any]
        }
        if next.commitText != nil { reader?.invalidate() }
        if updatePanel, SuzuApp.active === self { self.updatePanel(for: client) }
    }

    private func run(_ command: SuzuCommand, _ arg: Int32 = 0) {
        guard !applying, SuzuApp.active === self, !updatePrivacy(), let host,
              let next = session?.command(command, arg) else { return }
        apply(next, to: host)
    }

    private func clearMarkedText() {
        inline.clear { [weak host] text, selection, replacement in
            host?.setMarkedText(text, selectionRange: selection, replacementRange: replacement)
        }
    }

    private func handleClick(in client: IMKTextInput) -> Bool {
        reader?.invalidate()
        guard let marked = inline.marked else { return false }
        var inside: ObjCBool = false
        let index = client.characterIndex(for: NSEvent.mouseLocation, tracking: kIMKNearestBoundaryMode,
                                          inMarkedRange: &inside)
        if inside.boolValue {
            let documentRange = client.markedRange()
            if documentRange.location != NSNotFound, index >= documentRange.location,
               let raw = snapshot?.rawInput,
               let offset = marked.rawCaret(at: index - documentRange.location, in: raw) {
                run(SUZU_CMD_SET_CARET, offset)
                return true
            }
            return false
        }
        run(SUZU_CMD_COMMIT_COMPOSITION)
        return false
    }

    private func updatePanel(for client: IMKTextInput) {
        let page = candidates
        let notice = statusUntil > ProcessInfo.processInfo.systemUptime ? Self.busyMessage : nil
        guard !secure, page != nil || notice != nil else {
            SuzuApp.panel.hide()
            anchor = nil
            return
        }
        var rect = NSRect.zero
        _ = client.attributes(forCharacterIndex: 0, lineHeightRectangle: &rect)
        let displays = NSScreen.screens.map(\.frame)
        if PanelPlacement.screenIndex(for: rect, frames: displays) == nil {
            let marked = client.markedRange()
            let index = marked.location != NSNotFound ? marked.location : client.selectedRange().location
            if index != NSNotFound {
                rect = client.firstRect(forCharacterRange: NSRange(location: index, length: 0), actualRange: nil)
            }
        }
        if PanelPlacement.screenIndex(for: rect, frames: displays) != nil { anchor = rect }
        guard SuzuApp.active === self, let anchor else {
            SuzuApp.panel.hide()
            return
        }
        SuzuApp.panel.show(page: page, message: notice, anchor: anchor, hostLevel: Int(client.windowLevel())) { [weak self] action in
            guard let self else { return }
            switch action {
            case .select(let index): self.run(SUZU_CMD_SELECT, Int32(index))
            case .previous: self.run(SUZU_CMD_PAGE_UP)
            case .next: self.run(SUZU_CMD_PAGE_DOWN)
            }
        }
    }
}

@MainActor
enum SuzuApp {
    static var core: CoreHandle?
    static weak var active: SuzuInputController?
    static let panel = CandidatePanel()
    private static var lastAIState: Int32?

    static func aiStateChanged() {
        guard let state = core?.aiStatus()?.state, state != lastAIState else { return }
        lastAIState = state
        if state == Int32(SUZU_AI_BUSY.rawValue) { active?.showBusyNotice() }
    }

    static func observeHostChanges() {
        NSWorkspace.shared.notificationCenter.addObserver(forName: NSWorkspace.didActivateApplicationNotification,
                                                          object: nil, queue: .main) { _ in
            Task { @MainActor in
                active?.endIfFrontmostChanged(to: NSWorkspace.shared.frontmostApplication?.bundleIdentifier)
            }
        }
        DistributedNotificationCenter.default().addObserver(
            forName: Notification.Name(kTISNotifySelectedKeyboardInputSourceChanged as String),
            object: nil, queue: .main
        ) { _ in
            Task { @MainActor in
                guard let source = TISCopyCurrentKeyboardInputSource()?.takeRetainedValue(),
                      let rawID = TISGetInputSourceProperty(source, kTISPropertyInputSourceID),
                      let bundleID = Bundle.main.bundleIdentifier else { return }
                let sourceID = Unmanaged<CFString>.fromOpaque(rawID).takeUnretainedValue() as String
                if sourceID != bundleID && !sourceID.hasPrefix(bundleID + ".") {
                    active?.finish(commit: false)
                }
            }
        }
    }
}
