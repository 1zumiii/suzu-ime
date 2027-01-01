import AppKit
import AVFoundation
import os

/// 语音输入“千言万语”：按住说话，松开结束。文字边说边出现在光标处，一句说完换成纠错后的文字。
/// 录音在本进程，识别在语音进程（见 VoiceProcess）。设置里没打开时什么都不做
@MainActor
final class VoiceInput {
    static let shared = VoiceInput()

    private enum State { case idle, listening, finishing }

    /// 手往往比嘴快，松手后多录一点，免得切掉最后一个字
    private static let linger = 0.25
    private static let finishTimeout = 20.0
    /// 闲置这么久后结束语音进程，归还内存
    private static let idleTimeout = 90.0
    private static let logger = Logger(subsystem: "izumiii.suzu.inputmethod.Suzu", category: "voice")

    private var enabled = false
    private var trigger = VoiceTrigger()
    private var userDataDir = AppearanceSettings.defaultUserDataDir

    private var state = State.idle
    private weak var owner: SuzuInputController?
    private var activation: UUID?
    private var pending = ""             // 显示在光标处、还没定下来的文字
    private var session: UInt32 = 0
    private var oldest: UInt32 = 1       // 还在等结果的最早一次听写，更早的结果都不要了
    private var beganAt: TimeInterval = 0

    private var process: VoiceProcess?
    private var generation = 0           // 语音进程换过几次，旧进程的消息不认
    private var recorder: VoiceRecorder?
    private let bar = VoiceBar()
    private var anchor: NSRect?
    private var watcher: Task<Void, Never>?
    private var timers: [String: Task<Void, Never>] = [:]

    func start(userDataDir: URL) {
        self.userDataDir = userDataDir
        reload()
        Subscriptions.add(DistributedNotificationCenter.default(), forName: MacInputPrefs.changedNotification,
                          object: nil, queue: .main) { _ in
            Task { @MainActor in VoiceInput.shared.reload() }
        }
    }

    func stop() {
        discard()
        watcher?.cancel()
        closeProcess()
        enabled = false
    }

    private func reload() {
        let prefs = MacInputPrefs.load(from: userDataDir)
        enabled = prefs.voiceInput && VoiceFiles.helper(in: Bundle.main.bundleURL) != nil
        if trigger.key != prefs.voiceKey { trigger = VoiceTrigger(key: prefs.voiceKey) }
        if !enabled {
            discard()
            watcher?.cancel()
            closeProcess()
        }
    }

    // MARK: - 按键

    /// 返回 true 时这个事件到此为止
    func handle(_ event: NSEvent, in controller: SuzuInputController) -> Bool {
        guard enabled else { return false }
        if state != .idle, event.type == .keyDown, event.keyCode == 53 {
            discard()
            return true
        }
        switch trigger.handle(event.type, code: event.keyCode(orMouse: 0), flags: event.modifierFlags) {
        case .pass:
            return false
        case .arm:
            if !controller.isComposing { watch(controller, begun: false) }
            return false
        case .begin:
            // 正在打拼音时照常当作按键
            guard !controller.isComposing else {
                trigger.released()
                return false
            }
            begin(controller)
            watch(controller, begun: true)
            return true
        case .swallow:
            return true
        case .release:
            keyUp()
            return false
        case .interrupt:
            watcher?.cancel()
            settle()
            return false
        }
    }

    /// 等修饰键按够时间，再等它松开
    private func watch(_ controller: SuzuInputController, begun: Bool) {
        watcher?.cancel()
        let key = trigger.key, pressed = ProcessInfo.processInfo.systemUptime, alone = key.ownFlag != nil
        watcher = Task { [weak self, weak controller] in
            var begun = begun
            while true {
                try? await Task.sleep(for: .milliseconds(25))
                guard !Task.isCancelled, let self else { return }
                guard Self.isHeld(key) else { return self.keyUp() }
                // 滚轮和被系统拦下的快捷键不会送到输入法
                if alone, RimeKeyTranslator.systemLastInput() > pressed { return self.settle() }
                if !begun, ProcessInfo.processInfo.systemUptime - pressed >= VoiceTrigger.hold {
                    begun = true
                    guard let controller, SuzuApp.active === controller, !controller.isComposing else { return }
                    self.begin(controller)
                }
            }
        }
    }

    private static func isHeld(_ key: VoiceKey) -> Bool {
        if CGEventSource.keyState(.combinedSessionState, key: CGKeyCode(key.code)) { return true }
        guard let own = key.ownFlag else { return false }
        let now = NSEvent.ModifierFlags(rawValue: UInt(CGEventSource.flagsState(.combinedSessionState).rawValue))
        return now.contains(own)
    }

    private func keyUp() {
        watcher?.cancel()
        trigger.released()
        guard state == .listening else { return }
        if ProcessInfo.processInfo.systemUptime - beganAt < VoiceTrigger.brief { discard() } else { finish() }
    }

    // MARK: - 听写

    private func begin(_ controller: SuzuInputController) {
        guard !controller.secure, !controller.updatePrivacy() else { return }
        guard VoiceFiles.isReady(in: userDataDir) else {
            return controller.showNotice("语音模型还没下载好，请到设置的“模型与推理”里查看", duration: 2.5)
        }
        guard hasMicrophone(controller) else { return }
        if state != .idle { endRecording() }   // 上一段还在识别：这一段排在后面，文字依次出来
        if owner !== controller || activation != controller.activation { settle() }
        guard let process = process ?? open() else {
            return controller.showNotice("语音输入没能启动，请重试", duration: 2)
        }
        timers.removeValue(forKey: "idle")?.cancel()
        timers.removeValue(forKey: "timeout")?.cancel()
        owner = controller
        activation = controller.activation
        session += 1
        if state == .idle { oldest = session }
        state = .listening
        beganAt = ProcessInfo.processInfo.systemUptime
        let current = session
        process.send(.init("S", current))
        let recorder = VoiceRecorder()
        self.recorder = recorder
        recorder.start({ pcm, level in
            process.send(.init("A", current, pcm))
            DispatchQueue.main.async { MainActor.assumeIsolated { VoiceInput.shared.heard(level, in: current) } }
        }, failed: {
            DispatchQueue.main.async { MainActor.assumeIsolated { VoiceInput.shared.fail("麦克风打不开，可能没有接好或正被占用", in: current) } }
        })
        bar.mode = .still
        anchor = nil
        placeBar()
    }

    private func heard(_ level: Float, in id: UInt32) {
        if id == session, state == .listening { bar.push(level) }
    }

    /// 说完了：再录一小会儿，然后识别剩下的
    private func finish() {
        guard state == .listening else { return }
        state = .finishing
        bar.mode = .settling
        after(Self.linger, "linger") { $0.endRecording() }
        after(Self.finishTimeout, "timeout") { $0.fail("识别太久没有结果，请重试", in: $0.session) }
    }

    private func endRecording() {
        timers.removeValue(forKey: "linger")?.cancel()
        guard let recorder else { return }
        recorder.stop()
        self.recorder = nil
        process?.send(.init("F", session))
    }

    /// 已经显示的文字留下，其余不要了
    private func settle() {
        guard state != .idle else { return }
        if !pending.isEmpty { commit(pending) }
        reset()
    }

    /// 全部不要了
    private func discard() {
        guard state != .idle else { return }
        if !pending.isEmpty { target?.showVoice("") }
        reset()
    }

    /// 输入框要离开了，还没定下来的文字趁现在处理
    func leave(_ controller: SuzuInputController, commit: Bool) {
        guard owner === controller else { return }
        if commit { settle() } else { discard() }
    }

    private func reset() {
        pending = ""
        recorder?.stop()
        recorder = nil
        process?.send(.init("C", session))
        oldest = session + 1
        end()
    }

    private func end() {
        state = .idle
        for name in ["linger", "timeout"] { timers.removeValue(forKey: name)?.cancel() }
        bar.hide(from: SuzuApp.panel)
        owner = nil
        activation = nil
        after(Self.idleTimeout, "idle") { if $0.state == .idle { $0.closeProcess() } }
    }

    private func fail(_ message: String, in id: UInt32) {
        guard id == session, state != .idle else { return }
        let controller = target
        settle()
        // 卡住的语音进程不再用，下次重新启动
        closeProcess()
        controller?.showNotice(message, duration: 2.5)
    }

    // MARK: - 结果

    private func receive(_ message: VoiceProcess.Message?, from source: Int) {
        guard source == generation else { return }
        guard let message, !message.isKind("E") else {
            Self.logger.error("Voice process ended")
            process = nil
            return fail("语音识别中断了，请重试", in: session)
        }
        guard state != .idle, (oldest...session).contains(message.session) else { return }
        if message.isKind("P") {
            pending = message.text
            target?.showVoice(pending)
            placeBar()
        } else if message.isKind("T") {
            commit(message.text)
            placeBar()
        } else if message.isKind("D") {
            if !pending.isEmpty { commit(pending) }
            oldest = message.session + 1
            if message.session == session { end() }
        }
    }

    private func commit(_ text: String) {
        pending = ""
        target?.commitVoice(text)
    }

    /// 开始听写时的那个输入框，已经换走时为 nil
    private var target: SuzuInputController? {
        guard let owner, SuzuApp.active === owner, owner.activation == activation else { return nil }
        return owner
    }

    /// 候选框正用来显示这个输入框的听写
    func usesPanel(of controller: SuzuInputController) -> Bool { state != .idle && target === controller }

    private func placeBar() {
        guard let target else { return bar.hide(from: SuzuApp.panel) }
        anchor = target.voiceAnchor(length: pending.utf16.count) ?? anchor ?? target.voiceStandIn()
        guard let anchor else { return }
        bar.show(on: SuzuApp.panel, at: anchor, hostLevel: Int(target.host?.windowLevel() ?? 0))
    }

    // MARK: - 麦克风与进程

    private func hasMicrophone(_ controller: SuzuInputController) -> Bool {
        // 升级后还没重启的旧进程没有用途说明，这时去问权限会被系统直接结束
        guard Bundle.main.object(forInfoDictionaryKey: "NSMicrophoneUsageDescription") != nil else {
            controller.showNotice("重新登录后就能用语音输入", duration: 2.5)
            return false
        }
        switch AVCaptureDevice.authorizationStatus(for: .audio) {
        case .authorized:
            return true
        case .notDetermined:
            AVCaptureDevice.requestAccess(for: .audio) { _ in }
        default:
            controller.showNotice("没有麦克风权限，请在系统设置的“隐私与安全性”里允许 Suzu", duration: 3)
        }
        return false
    }

    private func open() -> VoiceProcess? {
        guard let helper = VoiceFiles.helper(in: Bundle.main.bundleURL), let model = VoiceFiles.languageModel(in: userDataDir) else { return nil }
        let dictionaries = Bundle.main.bundleURL.appendingPathComponent("Contents/SharedSupport/cn_dicts", isDirectory: true)
        let arguments = [
            VoiceFiles.file(VoiceFiles.speech, in: userDataDir), VoiceFiles.file(VoiceFiles.pauses, in: userDataDir),
            model.weights, model.vocab, VoiceFiles.directory(in: userDataDir).appendingPathComponent("pinyin.bin"),
        ].map(\.path) + ["4"] + ["8105", "base", "ext"].map { dictionaries.appendingPathComponent("\($0).dict.yaml").path }
        generation += 1
        let source = generation
        do {
            process = try VoiceProcess(helper, arguments: arguments) { message in
                DispatchQueue.main.async { MainActor.assumeIsolated { VoiceInput.shared.receive(message, from: source) } }
            }
        } catch {
            Self.logger.error("Could not start the voice process: \(error.localizedDescription, privacy: .public)")
        }
        return process
    }

    private func closeProcess() {
        timers.removeValue(forKey: "idle")?.cancel()
        generation += 1
        process?.close()
        process = nil
    }

    private func after(_ seconds: Double, _ name: String, _ action: @escaping @MainActor (VoiceInput) -> Void) {
        timers[name]?.cancel()
        timers[name] = Task { [weak self] in
            try? await Task.sleep(for: .seconds(seconds))
            guard !Task.isCancelled, let self else { return }
            self.timers[name] = nil
            action(self)
        }
    }
}

private extension NSEvent {
    /// 鼠标事件没有键码，读它会抛异常
    func keyCode(orMouse other: UInt16) -> UInt16 { type == .keyDown || type == .flagsChanged ? keyCode : other }
}
