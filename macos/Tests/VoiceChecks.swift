import AppKit
import Carbon

enum VoiceChecks {
    static func run(in root: URL) throws {
        try trigger()
        try prefs(in: root)
        try process()
        try MainActor.assumeIsolated { try bar() }
    }

    /// 图标和声波画在提示里空出来的位置，颜色取自主题
    @MainActor private static func bar() throws {
        var settings = AppearanceSettings()
        settings.panelBackgroundHex = "#102030"
        settings.textColorHex = "#F0C040"
        let surface = CandidateSurface(settings: settings)
        surface.show(page: nil, message: VoiceBar.message, maxWidth: 1000, scale: 2)
        guard let look = surface.noticeLook else { throw FrontendChecks.Failure(detail: "The notice is laid out") }
        let wave = VoiceWave()
        wave.fit(look.box, color: look.color, scale: look.scale)
        try FrontendChecks.check(wave.frame.width > 120 && look.box.contains(wave.frame), "The icon, the name and the wave fit in the notice")
        try FrontendChecks.check(look.color == AppearanceSettings.nsColor(hex: "#F0C040", fallback: .black), "The wave takes the theme's text color")
        surface.show(page: CandidatePage(rows: [.init(text: "你好", comment: nil, label: nil)], highlighted: 0, number: 0, last: true),
                     message: nil, maxWidth: 1000, scale: 2)
        try FrontendChecks.check(surface.noticeLook == nil, "Candidates are not a notice")
    }

    private static func trigger() throws {
        let right = UInt16(kVK_RightOption), left = UInt16(kVK_Option)
        var t = VoiceTrigger()
        try FrontendChecks.check(t.handle(.flagsChanged, code: left, flags: .option) == .pass, "The left Option key is not the right one")
        try FrontendChecks.check(t.handle(.flagsChanged, code: left, flags: []) == .pass, "Releasing another key does nothing")
        try FrontendChecks.check(t.handle(.flagsChanged, code: right, flags: .option) == .arm, "Right Option arms")
        try FrontendChecks.check(t.handle(.flagsChanged, code: right, flags: .option) == .pass, "Repeated flagsChanged is ignored")
        try FrontendChecks.check(t.handle(.keyDown, code: 8, flags: .option) == .interrupt, "Another key makes it a shortcut")
        try FrontendChecks.check(t.handle(.flagsChanged, code: right, flags: []) == .release, "Releasing ends it")
        try FrontendChecks.check(t.handle(.flagsChanged, code: right, flags: [.option, .shift]) == .pass, "A held Shift makes it a combination")

        var f = VoiceTrigger(key: VoiceKey(code: UInt16(kVK_F5), label: "F5"))
        try FrontendChecks.check(f.handle(.keyDown, code: UInt16(kVK_F5), flags: .function) == .begin, "A function key starts at once")
        try FrontendChecks.check(f.handle(.keyDown, code: UInt16(kVK_F5), flags: .function) == .swallow, "Its repeats are swallowed")
        f.released()
        try FrontendChecks.check(f.handle(.keyDown, code: UInt16(kVK_F5), flags: [.function, .control]) == .interrupt, "Extra modifiers do not match")

        var combo = VoiceTrigger(key: VoiceKey(code: 9, modifiers: NSEvent.ModifierFlags.control.rawValue, label: "⌃V"))
        try FrontendChecks.check(combo.handle(.keyDown, code: 9, flags: []) == .interrupt, "The plain letter still types")
        try FrontendChecks.check(combo.handle(.keyDown, code: 9, flags: .control) == .begin, "The combination starts")
        try FrontendChecks.check(combo.handle(.flagsChanged, code: UInt16(kVK_Control), flags: []) == .pass, "Releasing its modifier first is fine")
        try FrontendChecks.check(combo.handle(.keyDown, code: 9, flags: []) == .swallow, "The held letter does not type")
    }

    private static func prefs(in root: URL) throws {
        let dir = root.appendingPathComponent("voice-prefs")
        try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        let file = dir.appendingPathComponent(MacInputPrefs.fileName)
        try Data("{\"englishTopGlow\":true,\"windowScale\":1.2}".utf8).write(to: file)
        let old = MacInputPrefs.load(from: dir)
        try FrontendChecks.check(old.englishTopGlow && old.windowScale == 1.2 && !old.voiceInput && old.voiceKey == .standard,
                                 "Files written before voice input keep their values")
        var next = old
        next.voiceInput = true
        next.voiceKey = VoiceKey(code: 96, modifiers: NSEvent.ModifierFlags.control.rawValue, label: "⌃F5")
        next.save(to: dir, notify: false)
        try FrontendChecks.check(MacInputPrefs.load(from: dir) == next, "Voice settings round-trip")
    }

    /// 用 cat 当语音进程：发什么回什么，关掉输入就退出
    private static func process() throws {
        final class Box: @unchecked Sendable {
            let lock = NSLock(), ended = DispatchSemaphore(value: 0)
            var got: [VoiceProcess.Message] = []
        }
        let box = Box()
        let process = try VoiceProcess(URL(fileURLWithPath: "/bin/cat"), arguments: []) { message in
            if let message { box.lock.withLock { box.got.append(message) } } else { box.ended.signal() }
        }
        let sent = [VoiceProcess.Message("S", 7), .init("A", 7, Data(repeating: 3, count: 200_000)), .init("T", 0x01020304, Data("你好".utf8))]
        sent.forEach(process.send)
        process.close()
        try FrontendChecks.check(box.ended.wait(timeout: .now() + 5) == .success, "The voice process ends with its input")
        try FrontendChecks.check(box.lock.withLock { box.got } == sent, "Messages survive the pipe")
        process.send(.init("C", 7))   // 已经关掉，再写和再关都不能出错
        process.close()
        // 进程自己先退出时，写入不能结束本进程
        let gone = DispatchSemaphore(value: 0)
        let dead = try VoiceProcess(URL(fileURLWithPath: "/usr/bin/true"), arguments: []) { if $0 == nil { gone.signal() } }
        try FrontendChecks.check(gone.wait(timeout: .now() + 5) == .success, "An early exit is reported")
        for _ in 0..<4 { dead.send(.init("A", 1, Data(count: 100_000))) }
        dead.close()
        Thread.sleep(forTimeInterval: 0.2)
        try FrontendChecks.check(sent[2].text == "你好", "Text is UTF-8")
    }
}
