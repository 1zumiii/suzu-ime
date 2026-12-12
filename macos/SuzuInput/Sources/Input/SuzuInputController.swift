import AppKit
import Carbon
import InputMethodKit
import os

@objc(SuzuInputController)
@MainActor
final class SuzuInputController: IMKInputController, @unchecked Sendable {
    private nonisolated static let busyMessage = "AI 重排已暂停"
    private nonisolated static let signposter = OSSignposter(
        subsystem: "izumiii.suzu.inputmethod.Suzu",
        category: "performance"
    )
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
    private var statusMessage: String?
    private var statusUntil: TimeInterval = 0
    private var applying = false
    private let swapper = CursorSwapper()
    private var caretObserver: CaretObserver?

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
            statusMessage = nil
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
        if event.type == .keyDown { InputActivity.touch() }
        // 按键、点击带动的选区变化不必读宿主：打字、上屏、删除、英文直通都算，方向键与点击下面自己发起换词
        if event.type == .keyDown || event.type == .leftMouseDown { caretObserver?.noteInput() }
        // 换核心期间被激活的控制器没拿到会话，换完后的第一个键补上
        if SuzuApp.active !== self || session == nil { start(client) }
        host = client
        guard !updatePrivacy(), let session else { return false }
        // 光标换词的候选正列着：数字键替换，Esc 收起，其他键收起后照常处理
        if let offer = swapper.offer, event.type == .keyDown {
            if let i = CursorSwapper.digitIndex(event), i < offer.options.count {
                swapper.choose(i, observer: caretObserver)
                SuzuApp.panel.hide()
                return true
            }
            dismissSwap()
            if event.keyCode == 53 { return true }
        } else if event.type != .flagsChanged {
            swapper.cancel()
        }
        if event.type == .leftMouseDown {
            keys.markModifiersUsed()
            if swapper.offer != nil { dismissSwap() }
            let handled = handleClick(in: client)
            if !handled, inline.marked == nil { scheduleSwap() }
            return handled
        }
        let rimeKeys = keys.translate(event)
        guard !rimeKeys.isEmpty else {
            if event.type == .keyDown {
                reader?.invalidate()
                // Command 快捷键不经过核心：全选、粘贴、撤销、按行删除都可能改动光标前的文字。拷贝不改
                if !(event.modifierFlags.contains(.command) && event.charactersIgnoringModifiers == "c") {
                    noteHostEdit(SUZU_HOST_EDIT_OTHER)
                }
            }
            return false
        }
        let prevAscii = snapshot?.asciiMode
        var anyHandled = false
        for key in rimeKeys {
            let keyInterval = Self.signposter.beginInterval("key_to_panel")
            let coreInterval = Self.signposter.beginInterval("core_process_key")
            let next = session.processKey(keycode: key.code, modifiers: key.modifiers)
            Self.signposter.endInterval("core_process_key", coreInterval)
            Self.signposter.endInterval("key_to_panel", keyInterval)
            if let next {
                apply(next, to: client)
                if next.handled { anyHandled = true }
            }
        }
        if let prevAscii, let nextAscii = snapshot?.asciiMode, nextAscii != prevAscii {
            showNotice(nextAscii ? "英" : "中", duration: 0.9)
        } else if event.type == .keyDown, statusMessage != nil {
            // 切换提示显示期间用户已经开始打字，立即收起提示避免挡住输入
            statusMessage = nil
            statusUntil = 0
            updatePanel(for: client)
        }
        if event.type == .keyDown, !anyHandled { noteUnhandled(event) }
        if !anyHandled, CursorSwapper.movesCaret(event), snapshot?.composing != true { scheduleSwap() }
        return anyHandled
    }

    override func commitComposition(_ sender: Any!) {
        MainActor.assumeIsolated { run(SUZU_CMD_COMMIT_COMPOSITION) }
    }

    override func menu() -> NSMenu! {
        nonisolated(unsafe) var built: NSMenu?
        MainActor.assumeIsolated { built = buildMenu() }
        return built
    }

    private func buildMenu() -> NSMenu? {
        let menu = NSMenu()
        menu.autoenablesItems = false

        let isASCII = session?.getOption("ascii_mode") ?? snapshot?.asciiMode ?? false
        let modeItem = NSMenuItem(
            title: isASCII ? "切换为中文输入" : "切换为英文输入",
            action: #selector(toggleAsciiMode),
            keyEquivalent: ""
        )
        modeItem.target = self
        modeItem.isEnabled = session != nil
        menu.addItem(modeItem)

        let isTraditional = session?.getOption("traditionalization") ?? false
        let simpItem = NSMenuItem(
            title: isTraditional ? "切换为简体中文" : "切换为繁体中文",
            action: #selector(toggleTraditionalization),
            keyEquivalent: ""
        )
        simpItem.target = self
        simpItem.isEnabled = session != nil
        menu.addItem(simpItem)

        let isAsciiPunct = session?.getOption("ascii_punct") ?? snapshot?.asciiPunct ?? false
        let punctItem = NSMenuItem(
            title: isAsciiPunct ? "切换为中文标点" : "切换为英文标点",
            action: #selector(toggleAsciiPunct),
            keyEquivalent: ""
        )
        punctItem.target = self
        punctItem.isEnabled = session != nil
        menu.addItem(punctItem)

        menu.addItem(NSMenuItem.separator())

        let status = SuzuApp.core?.aiStatus()
        let aiStatusTitle = Self.aiStatusLabel(status)
        let statusItem = NSMenuItem(title: aiStatusTitle, action: nil, keyEquivalent: "")
        statusItem.isEnabled = false
        menu.addItem(statusItem)

        if let status {
            let state = status.state
            if state == Int32(SUZU_AI_TRIPPED.rawValue) {
                let stalled = status.trip_reason == Int32(SUZU_TRIP_STALLED.rawValue)
                let restoreItem = NSMenuItem(
                    title: stalled ? "AI 推理无响应" : "恢复 AI 重排",
                    action: #selector(restoreAI),
                    keyEquivalent: ""
                )
                restoreItem.target = self
                restoreItem.isEnabled = !stalled
                menu.addItem(restoreItem)
            } else {
                let disabled = state == Int32(SUZU_AI_DISABLED.rawValue)
                let toggleAIItem = NSMenuItem(
                    title: disabled ? "开启 AI 重排" : "关闭 AI 重排",
                    action: #selector(toggleAI),
                    keyEquivalent: ""
                )
                toggleAIItem.target = self
                toggleAIItem.isEnabled = SuzuApp.core != nil
                menu.addItem(toggleAIItem)
            }
        }

        menu.addItem(NSMenuItem.separator())

        let settingsTitle: String
        if let rel = UpdateNotifier.shared.availableRelease {
            settingsTitle = "Suzu 设置…（新版本 v\(rel.version.description)）"
        } else {
            settingsTitle = "Suzu 设置…"
        }
        let settingsItem = NSMenuItem(title: settingsTitle, action: #selector(openSettings), keyEquivalent: "")
        settingsItem.target = self
        menu.addItem(settingsItem)

        menu.addItem(NSMenuItem.separator())

        let deployItem = NSMenuItem(
            title: SuzuApp.core?.isDeploying == true ? "正在重新部署…" : "重新部署",
            action: #selector(triggerDeploy),
            keyEquivalent: ""
        )
        deployItem.target = self
        deployItem.isEnabled = SuzuApp.core != nil && SuzuApp.core?.isDeploying != true
        menu.addItem(deployItem)

        let syncItem = NSMenuItem(title: "同步用户数据", action: #selector(triggerSync), keyEquivalent: "")
        syncItem.target = self
        syncItem.isEnabled = SuzuApp.core != nil && SuzuApp.core?.isDeploying != true
        menu.addItem(syncItem)

        let dirItem = NSMenuItem(title: "打开用户数据目录", action: #selector(openUserDataDir), keyEquivalent: "")
        dirItem.target = self
        dirItem.isEnabled = SuzuApp.userDataURL != nil
        menu.addItem(dirItem)

        // IMK throws on an empty menu while building the menus dictionary, then drops the client
        // connection and deactivates the server. Return nil, as IMKInputController does by default.
        return menu.items.isEmpty ? nil : menu
    }

    private static func aiStatusLabel(_ status: SuzuAiStatus?) -> String {
        guard let status else { return "AI 重排：未初始化" }
        switch status.state {
        case Int32(SUZU_AI_READY.rawValue): return "AI 重排：已就绪"
        case Int32(SUZU_AI_LOADING.rawValue): return "AI 重排：加载中"
        case Int32(SUZU_AI_NO_MODEL.rawValue): return "AI 重排：未找到模型"
        case Int32(SUZU_AI_DISABLED.rawValue): return "AI 重排：已关闭"
        case Int32(SUZU_AI_BUSY.rawValue): return "AI 重排：忙时暂停"
        case Int32(SUZU_AI_TRIPPED.rawValue):
            let stalled = status.trip_reason == Int32(SUZU_TRIP_STALLED.rawValue)
            return stalled ? "AI 重排：推理无响应" : "AI 重排：已熔断"
        default: return "AI 重排：未知状态"
        }
    }

    @objc private func toggleAsciiMode() {
        MainActor.assumeIsolated {
            guard let session else { return }
            let nextVal = !(session.getOption("ascii_mode") ?? snapshot?.asciiMode ?? false)
            if let next = session.setOption("ascii_mode", value: nextVal), let host {
                apply(next, to: host)
            }
            showNotice(nextVal ? "英文模式" : "中文模式", duration: 1.0)
        }
    }

    @objc private func toggleTraditionalization() {
        MainActor.assumeIsolated {
            guard let session else { return }
            let nextVal = !(session.getOption("traditionalization") ?? false)
            if let next = session.setOption("traditionalization", value: nextVal), let host {
                apply(next, to: host)
            }
            showNotice(nextVal ? "繁体中文" : "简体中文", duration: 1.0)
        }
    }

    @objc private func toggleAsciiPunct() {
        MainActor.assumeIsolated {
            guard let session else { return }
            let nextVal = !(session.getOption("ascii_punct") ?? snapshot?.asciiPunct ?? false)
            if let next = session.setOption("ascii_punct", value: nextVal), let host {
                apply(next, to: host)
            }
            showNotice(nextVal ? "英文标点" : "中文标点", duration: 1.0)
        }
    }

    @objc private func toggleAI() {
        MainActor.assumeIsolated {
            guard let core = SuzuApp.core, let status = core.aiStatus() else { return }
            let enable = status.state == Int32(SUZU_AI_DISABLED.rawValue)
            _ = core.setAIEnabled(enable)
            if let session, let next = session.setOption("ai_rerank", value: enable), let host {
                apply(next, to: host)
            }
            showNotice(enable ? "AI 重排已开启" : "AI 重排已关闭", duration: 1.2)
        }
    }

    @objc private func restoreAI() {
        MainActor.assumeIsolated {
            SuzuApp.core?.resetAI()
            showNotice("已恢复 AI 重排", duration: 1.2)
        }
    }

    @objc private func openSettings() {
        MainActor.assumeIsolated { SuzuApp.openSettingsApp() }
    }

    @objc private func triggerDeploy() {
        MainActor.assumeIsolated { SuzuApp.requestDeploy(fullCheck: true) }
    }

    @objc private func triggerSync() {
        MainActor.assumeIsolated { SuzuApp.requestSync() }
    }

    @objc private func openUserDataDir() {
        MainActor.assumeIsolated {
            if let url = SuzuApp.userDataURL {
                NSWorkspace.shared.open(url)
            }
        }
    }

    fileprivate func endIfFrontmostChanged(to bundleID: String?) {
        if let appID, appID != bundleID { finish(commit: false) }
    }

    fileprivate func finish(commit: Bool) {
        guard SuzuApp.active === self else { return }
        let wasApplying = applying
        applying = true
        defer { applying = wasApplying }
        stopReader()
        swapper.cancel()
        activation = UUID()
        statusMessage = nil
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

    var isComposing: Bool { snapshot?.composing == true }

    /// 换核心前调用：上屏当前组字，放下会话、快照和后台读上文，下次激活时向新核心要会话。
    func releaseCore() {
        finish(commit: true)
        stopReader()
        swapper.cancel()
        session = nil
        snapshot = nil
        candidates = nil
    }

    fileprivate func showBusyNotice() {
        showNotice(Self.busyMessage, duration: 1.6)
    }

    fileprivate func showNotice(_ text: String, duration: TimeInterval = 1.6) {
        guard !applying, !updatePrivacy(), let host else { return }
        let deadline = ProcessInfo.processInfo.systemUptime + duration
        statusMessage = text
        statusUntil = deadline
        updatePanel(for: host)
        let waitMs = Int((duration + 0.05) * 1000)
        Task { @MainActor [weak self] in
            try? await Task.sleep(for: .milliseconds(waitMs))
            guard let self, SuzuApp.active === self, self.statusUntil == deadline, let host = self.host else { return }
            self.statusMessage = nil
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
        if session == nil {
            session = SuzuApp.core?.makeSession()
            if session != nil { CoreSwap.register(self) }
        }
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
        syncCursorSwap()
    }

    /// 光标换词的开关、辅助功能权限与监听对齐：可用时按需建立监听，不可用时作废换词、收起换词面板并拆掉监听。
    /// 组字期间只暂停（见 apply）。激活、设置变化、发起换词时调用
    fileprivate func syncCursorSwap() {
        guard SuzuApp.active === self else { return }
        let usable = SuzuApp.cursorSwapEnabled && !secure && !CursorSwapper.unsupported(appID) && AXIsProcessTrusted()
        if usable {
            startCaretObserver()
        } else {
            dismissSwap()
            caretObserver?.stop()
            caretObserver = nil
        }
    }

    private func startCaretObserver() {
        guard caretObserver == nil, let appID, let frontmost = NSWorkspace.shared.frontmostApplication,
              frontmost.bundleIdentifier == appID else { return }
        let current = activation
        caretObserver = CaretObserver(pid: frontmost.processIdentifier, moved: { [weak self] caret in
            guard let self, SuzuApp.active === self, self.activation == current else { return }
            self.caretMoved(to: caret)
        }, focusChanged: { [weak self] in
            // 同一 App 里换了输入框：旧焦点上的换词作废，换词面板收起
            guard let self, SuzuApp.active === self, self.activation == current else { return }
            self.dismissSwap()
        })
        caretObserver?.setPaused(snapshot?.composing == true)
    }

    private func stopReader() {
        caretObserver?.stop()
        caretObserver = nil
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
            statusMessage = nil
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
        caretObserver?.setPaused(next.composing || !SuzuApp.cursorSwapEnabled)
        let composition = InlineComposition(text: next.preedit, caret: next.caret,
                                            selectedStart: next.selectedStart, selectedEnd: next.selectedEnd)
        // 插入之前冻结基准：插入期间读取线程可能已读到含上屏文字的样本
        let commitBase = next.commitText == nil ? nil : reader?.freezeCommitBase()
        let inlineInterval = Self.signposter.beginInterval("inline_apply")
        inline.apply(commit: next.commitText, composition: composition,
                     insert: client.insertText(_:replacementRange:),
                     mark: client.setMarkedText(_:selectionRange:replacementRange:)) { [weak self] style, range in
            self?.mark(forStyle: style, at: range) as? [NSAttributedString.Key: Any]
        }
        Self.signposter.endInterval("inline_apply", inlineInterval)
        // 上屏：从冻结的基准在内存里接上，紧接着开始组字时上文也不会落空
        if let text = next.commitText { reader?.appendCommit(text, since: commitBase) }
        if updatePanel, SuzuApp.active === self { self.updatePanel(for: client) }
    }

    private func run(_ command: SuzuCommand, _ arg: Int32 = 0) {
        guard !applying, SuzuApp.active === self, !updatePrivacy(), let host,
              let next = session?.command(command, arg) else { return }
        apply(next, to: host)
    }

    /// 超时补刷：上一键的模型结果在后台算完后按原输入重算候选。核心核对令牌、时限与用户有没有操作过候选，不满足时快照的 handled 为 false，界面不动
    func refreshAfterLateResult(_ token: Int32) {
        guard !applying, SuzuApp.active === self, !secure, let host,
              let next = session?.command(SUZU_CMD_REFRESH, token), next.handled else { return }
        apply(next, to: host)
    }

    /// 辅助功能通知：用户移动了光标（鼠标点击不会送到输入法，靠它发现）
    fileprivate func caretMoved(to caret: Int) {
        guard !secure, snapshot?.composing != true, let host else {
            return
        }
        if swapper.offer?.caret == caret || swapper.pendingCaret == caret { return }
        scheduleSwap()
    }

    /// 发起一次换词。旧的换词先作废，列着的换词面板跟着收起（光标移到别处、改主意不换了都会走到这里）
    private func scheduleSwap() {
        dismissSwap()
        guard SuzuApp.cursorSwapEnabled, !secure, SuzuApp.active === self, !CursorSwapper.unsupported(appID) else {
            return
        }
        syncCursorSwap()
        swapper.schedule(observer: caretObserver) { [weak self] offer in
            guard let self, SuzuApp.active === self, !self.secure, self.snapshot?.composing != true,
                  let host = self.host else { self?.swapper.cancel(); return }
            self.showSwap(offer, on: host)
        }
    }

    private func showSwap(_ offer: CursorSwapper.Offer, on client: IMKTextInput) {
        guard let rect = offer.anchor,
              PanelPlacement.screenIndex(for: rect, frames: NSScreen.screens.map(\.frame)) != nil else {
            swapper.cancel()
            return
        }
        anchor = rect
        SuzuApp.panel.show(page: swapper.page(offer), message: nil, anchor: rect,
                           hostLevel: Int(client.windowLevel())) { [weak self] action in
            guard let self, case .select(let index) = action, let host = self.host else { return }
            self.swapper.choose(index, observer: self.caretObserver)
            SuzuApp.panel.hide()
        }
    }

    /// 作废换词；列着换词面板时一并收起。正在组字（有输入候选）时面板属于输入候选，不动它
    private func dismissSwap() {
        let shown = swapper.offer != nil
        swapper.cancel()
        if shown, candidates == nil { SuzuApp.panel.hide() }
    }

    private func clearMarkedText() {
        inline.clear { [weak host] text, selection, replacement in
            host?.setMarkedText(text, selectionRange: selection, replacementRange: replacement)
        }
    }

    /// 按键交给了应用（核心已按编辑键维护会话历史）。普通退格与 Delete 在选区收拢时在内存里推算快照；
    /// 上次读到的选区非空时，删掉的是选区，告诉核心无法推算
    private func noteUnhandled(_ event: NSEvent) {
        let plain = event.modifierFlags.intersection([.command, .option, .control, .shift]).isEmpty
        switch event.keyCode {
        case 51 where plain:
            if reader?.deleteBackward() == false { noteHostEdit(SUZU_HOST_EDIT_OTHER) }
        case 117 where plain:
            if reader?.deleteForward() == false { noteHostEdit(SUZU_HOST_EDIT_OTHER) }
        default:
            reader?.invalidate()
        }
    }

    /// 告诉核心宿主里发生了它看不到的编辑。组字时按键属于组字，不报告
    private func noteHostEdit(_ kind: SuzuHostEdit) {
        guard SuzuApp.active === self, !secure, snapshot?.composing != true else { return }
        _ = session?.command(SUZU_CMD_HOST_EDIT, Int32(kind.rawValue))
    }

    private func handleClick(in client: IMKTextInput) -> Bool {
        reader?.invalidate()
        guard let marked = inline.marked else {
            noteHostEdit(SUZU_HOST_EDIT_OTHER)   // 点击可能移动了光标或选中了文字
            return false
        }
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
        noteHostEdit(SUZU_HOST_EDIT_OTHER)
        return false
    }

    private func updatePanel(for client: IMKTextInput) {
        let page = candidates
        let notice = statusUntil > ProcessInfo.processInfo.systemUptime ? statusMessage : nil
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
        let resolvedAnchor: NSRect?
        if let anchor {
            resolvedAnchor = anchor
        } else if page == nil, notice != nil {
            // 部分应用在非组合态下取不到光标矩形，纯提示浮窗回退到鼠标位置附近
            let p = NSEvent.mouseLocation
            let fallback = NSRect(x: p.x, y: p.y, width: 1, height: 18)
            resolvedAnchor = PanelPlacement.screenIndex(for: fallback, frames: displays) != nil ? fallback : nil
        } else {
            resolvedAnchor = nil
        }
        guard SuzuApp.active === self, let resolvedAnchor else {
            SuzuApp.panel.hide()
            return
        }
        SuzuApp.panel.show(page: page, message: notice, anchor: resolvedAnchor, hostLevel: Int(client.windowLevel())) { [weak self] action in
            guard let self else { return }
            switch action {
            case .select(let index): self.run(SUZU_CMD_SELECT, Int32(index))
            case .previous: self.run(SUZU_CMD_PAGE_UP)
            case .next: self.run(SUZU_CMD_PAGE_DOWN)
            }
        }
    }
}

// C 事件回调由 input-core 的后台 EventQueue 线程触发，必须显式 nonisolated，
// 否则 Swift 6 会推断为 @MainActor 并在后台线程触发 SIGTRAP。
nonisolated private func coreEventTrampoline(
    _: UnsafeMutableRawPointer?,
    _ event: SuzuEventType,
    _: OpaquePointer?,
    _ detail: UnsafePointer<CChar>?
) {
    let detailStr = detail.map { String(cString: $0) }
    DispatchQueue.main.async {
        MainActor.assumeIsolated {
            SuzuApp.handleCoreEvent(event, detail: detailStr)
        }
    }
}

@MainActor
enum SuzuApp {
    static var core: CoreHandle?
    static var userDataURL: URL?
    /// 核心运行所在的版本目录；为 nil 时直接用应用包里的文件，不能在进程内换核心。
    static var runtime: CoreRuntime?
    /// 当前核心的版本。换核心后与前端（Info.plist）的版本不同。
    static var runningVersion = Bundle.main.infoDictionary?["CFBundleShortVersionString"] as? String ?? "0.0.0"
    static weak var active: SuzuInputController?
    static let panel = CandidatePanel()
    private static var cursorSwapSetting: Bool?
    /// 功能开放时读取方案设置。关闭期间忽略已有的开启配置。
    static var cursorSwapEnabled: Bool {
        guard MacInputFeatures.cursorSwapAvailable else { return false }
        if let v = cursorSwapSetting { return v }
        let v = core?.schemaBool(MacInputFeatures.cursorSwapKey) ?? true
        if core != nil, core?.isDeploying != true { cursorSwapSetting = v }
        return v
    }
    private static var lastAIState: Int32?
    private static let logger = Logger(subsystem: Bundle.main.bundleIdentifier ?? "Suzu", category: "app")

    static func handleCoreEvent(_ type: SuzuEventType, detail: String?) {
        switch type {
        case SUZU_EVENT_AI_STATE_CHANGED:
            aiStateChanged()
        case SUZU_EVENT_CANDIDATES_STALE:
            if let detail, let token = Int32(detail) { active?.refreshAfterLateResult(token) }
        case SUZU_EVENT_DEPLOY_STARTED:
            logger.info("Rime deploy started")
            active?.showNotice("正在重新部署…", duration: 1.5)
        case SUZU_EVENT_DEPLOY_SUCCEEDED:
            logger.info("Rime deploy succeeded")
            cursorSwapSetting = nil
            active?.syncCursorSwap()
            active?.showNotice("部署完成", duration: 1.5)
        case SUZU_EVENT_DEPLOY_FAILED:
            logger.error("Rime deploy failed: \(detail ?? "-")")
            active?.showNotice("部署失败，请检查日志", duration: 2.5)
        default:
            break
        }
    }

    static func aiStateChanged() {
        guard let state = core?.aiStatus()?.state, state != lastAIState else { return }
        lastAIState = state
        if state == Int32(SUZU_AI_BUSY.rawValue) { active?.showBusyNotice() }
    }

    static func makeCore(library: CoreLibrary, sharedDataDir: URL) -> CoreHandle? {
        guard let user = userDataURL else { return nil }
        return CoreHandle(library: library, sharedDataDir: sharedDataDir.path, userDataDir: user.path,
                          eventCallback: coreEventTrampoline)
    }

    /// 换上新核心后，丢掉按旧核心缓存的设置与状态。
    static func coreChanged() {
        cursorSwapSetting = nil
        active?.syncCursorSwap()
        lastAIState = nil
        aiStateChanged()
    }

    static func reloadSettings() {
        core?.reloadSettings()
        cursorSwapSetting = nil
        active?.syncCursorSwap()
    }

    private static var fuzzyDeployTask: Task<Void, Never>?

    // 在输入法进程合并连续勾选，设置窗口关闭后仍能部署。上一次部署未结束时保留最后一次请求。
    private static func scheduleFuzzyDeploy() {
        fuzzyDeployTask?.cancel()
        fuzzyDeployTask = Task { @MainActor in
            try? await Task.sleep(for: .milliseconds(600))
            while !Task.isCancelled, let core {
                if !core.isDeploying {
                    let status = core.deploy(fullCheck: true)
                    if status == SUZU_OK { return }
                    if status != SUZU_E_NOT_READY {
                        active?.showNotice("部署失败，请检查日志", duration: 2.5)
                        return
                    }
                }
                try? await Task.sleep(for: .milliseconds(300))
            }
        }
    }

    static func requestDeploy(fullCheck: Bool = true) {
        guard let core else { return }
        let st = core.deploy(fullCheck: fullCheck)
        if st == SUZU_E_NOT_READY {
            active?.showNotice("正在部署中，请稍候", duration: 1.2)
        }
    }

    static func requestSync() {
        guard let core else { return }
        let st = core.syncUserData()
        if st == SUZU_OK {
            active?.showNotice("已同步用户数据", duration: 1.5)
        } else if st == SUZU_E_NOT_READY {
            active?.showNotice("正在部署中，无法同步", duration: 1.5)
        } else {
            active?.showNotice("同步失败", duration: 1.8)
        }
    }

    static func openSettingsApp() {
        let helperURL = Bundle.main.bundleURL
            .appendingPathComponent("Contents/Helpers/SuzuSettings.app", isDirectory: true)
        guard FileManager.default.fileExists(atPath: helperURL.path) else {
            logger.error("SuzuSettings.app not found at \(helperURL.path)")
            active?.showNotice("未找到 Suzu 设置应用", duration: 1.8)
            return
        }
        let config = NSWorkspace.OpenConfiguration()
        config.activates = true
        NSWorkspace.shared.openApplication(at: helperURL, configuration: config) { _, error in
            if let error {
                Task { @MainActor in
                    logger.error("Failed to open SuzuSettings.app: \(error.localizedDescription)")
                    active?.showNotice("无法打开 Suzu 设置", duration: 1.8)
                }
            }
        }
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
        DistributedNotificationCenter.default().addObserver(
            forName: SuzuNotifications.deploy,
            object: nil, queue: .main
        ) { note in
            let pairsChanged = note.userInfo?["fuzzyPairsChanged"] as? Bool == true
            Task { @MainActor in
                if pairsChanged { scheduleFuzzyDeploy() }
                else { requestDeploy(fullCheck: true) }
            }
        }
        DistributedNotificationCenter.default().addObserver(
            forName: SuzuNotifications.sync,
            object: nil, queue: .main
        ) { _ in
            Task { @MainActor in requestSync() }
        }
        DistributedNotificationCenter.default().addObserver(
            forName: SuzuNotifications.settingsChanged,
            object: nil, queue: .main
        ) { _ in
            Task { @MainActor in reloadSettings() }
        }
        DistributedNotificationCenter.default().addObserver(
            forName: AppearanceSettings.changedNotification,
            object: nil, queue: .main
        ) { _ in
            Task { @MainActor in
                panel.reloadAppearance(from: userDataURL ?? AppearanceSettings.defaultUserDataDir)
            }
        }
    }
}
