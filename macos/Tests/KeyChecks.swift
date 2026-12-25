import AppKit
import Carbon

/// 按键：转换成核心的键码，以及晚到了多久
extension FrontendChecks {
    static func keys() throws {
        func key(_ code: Int, _ text: String? = nil, flags: NSEvent.ModifierFlags = [],
                 base: String? = nil) -> RimeKey? {
            RimeKeyTranslator.translateKeyDown(UInt16(code), flags: flags, characters: text, unmodified: base)
        }
        try check(key(kVK_ANSI_A, "a") == RimeKey(code: 0x61, modifiers: 0), "ASCII letter")
        try check(key(kVK_ANSI_Slash, "?", flags: .shift, base: "?") == RimeKey(code: 0x3f, modifiers: 1), "Shift punctuation")
        try check(key(kVK_ANSI_J, "\n", flags: .control, base: "j") == RimeKey(code: 0x6a, modifiers: 4), "Control shortcut")
        try check(key(kVK_ANSI_V, "v", flags: .command) == nil, "Pass Command shortcuts through")
        try check(key(kVK_LeftArrow)?.code == 0xff51 && key(kVK_Return)?.code == 0xff0d, "Navigation and return")
        try check(key(kVK_ANSI_KeypadEnter)?.code == 0xff8d && key(kVK_PageDown)?.code == 0xff56, "Keypad and paging")
        try check(key(kVK_ANSI_A, "😀")?.code == 0x0101f600, "Unicode keysym")
        var keys = RimeKeyTranslator()
        // 短按左 Shift（<= 0.35s）且无其他按键：按下不发，松开时补发 press+release 触发切换
        try check(keys.translateModifier(UInt16(kVK_Shift), flags: .shift, now: 10.0).isEmpty, "Shift press deferred")
        try check(keys.translateModifier(UInt16(kVK_Shift), flags: [], now: 10.15) == [
            RimeKey(code: 0xffe1, modifiers: 1),
            RimeKey(code: 0xffe1, modifiers: 1 << 30),
        ], "Short Shift tap emits press+release")
        // Electron/Chromium 按住 Shift 时重复发送相同的 flagsChanged(.shift)：不应误判为松开，也不应破坏短按切换
        try check(keys.translateModifier(UInt16(kVK_Shift), flags: .shift, now: 15.0).isEmpty, "Electron Shift press 1")
        try check(keys.translateModifier(UInt16(kVK_Shift), flags: .shift, now: 15.02).isEmpty, "Electron duplicate Shift press ignored")
        try check(keys.translateModifier(UInt16(kVK_Shift), flags: [], now: 15.15) == [
            RimeKey(code: 0xffe1, modifiers: 1),
            RimeKey(code: 0xffe1, modifiers: 1 << 30),
        ], "Electron short Shift tap still toggles")
        // 长按左 Shift（> 0.35s）松开：不触发语言切换
        try check(keys.translateModifier(UInt16(kVK_Shift), flags: .shift, now: 20.0).isEmpty, "Long Shift press deferred")
        try check(keys.translateModifier(UInt16(kVK_Shift), flags: [], now: 20.5).isEmpty, "Long Shift release suppressed")
        // 按住 Shift 期间打标点（如 ? / !）：松开不触发切换
        try check(keys.translateModifier(UInt16(kVK_Shift), flags: .shift, now: 30.0).isEmpty, "Combo Shift press deferred")
        keys.markModifiersUsed()
        try check(keys.translateModifier(UInt16(kVK_Shift), flags: [], now: 30.1).isEmpty, "Combo Shift release suppressed")
        // 先按 Shift 再按 Command（如 Shift+Command+4 截图热键）时，松开 Shift 不应触发单按释放
        try check(keys.translateModifier(UInt16(kVK_Shift), flags: .shift, now: 40.0).isEmpty, "Chord Shift press")
        _ = keys.translateModifier(UInt16(kVK_Command), flags: [.shift, .command], now: 40.05)
        _ = keys.translateModifier(UInt16(kVK_Command), flags: .shift, now: 40.1)
        try check(keys.translateModifier(UInt16(kVK_Shift), flags: [], now: 40.15).isEmpty, "Chord Shift release suppressed")
        try check(keys.translateModifier(UInt16(kVK_CapsLock), flags: .capsLock, now: 50.0) == [RimeKey(code: 0xffe5, modifiers: 0)], "Caps Lock old mask")
    }

    static func focusHint() throws {
        var hint = FocusHint()
        func ask(_ app: String, ascii: Bool = true, focused: Bool = true, busy: Bool = false, typed: Bool = false, at now: TimeInterval) -> Bool {
            hint.claim(app: app, ascii: ascii, focused: focused, busy: busy, typed: typed, now: now)
        }
        try check(!ask("b", ascii: false, at: 10), "Chinese mode stays quiet on focus")
        try check(!ask("b", busy: true, at: 10) && !ask("b", typed: true, at: 10), "No focus hint over other content or once typing began")
        try check(!ask("b", focused: false, at: 10) && ask("b", at: 11), "Bringing an app forward is not enough: the hint waits for a text field")
        hint.switched(app: "a", ascii: true, now: 20)
        try check(!ask("a", at: 21) && ask("b", at: 22) && ask("c", at: 23), "Each other app is told once after switching to English")
        try check(!ask("a", at: 30) && !ask("b", at: 31) && !ask("a", at: 32) && !ask("b", at: 33), "Going back and forth does not repeat it")
        try check(ask("b", at: 22 + FocusHint.again), "Told again after a long time in English")
        hint.switched(app: "b", ascii: false, now: 700)
        hint.switched(app: "a", ascii: true, now: 701)
        try check(ask("b", at: 702), "Switching to English anew starts over")
    }

    static func keyLag() throws {
        // 上一键处理得久，后面的键送到时已经晚了；转发本来要用的时间不算
        var lag = KeyLag()
        try check(lag.measure(pressed: 10, now: 10.006) == 0, "Normal delivery is not late")
        lag.done(from: 10.006, now: 10.126)
        try check(lag.measure(pressed: 10.06, now: 10.13) == 64, "A queued key is late")
        lag.done(from: 10.13, now: 10.14)
        try check(lag.measure(pressed: 10.2, now: 10.206) == 0, "Caught up")
        lag.done(from: 10.206, now: 10.3)
        try check(lag.measure(pressed: 0, now: 10.305) == 50, "Without a usable timestamp, back-to-back delivery counts as late")
        try check(lag.measure(pressed: 0, now: 10.5) == 0, "Without a usable timestamp, a pause does not")
    }

    /// 组字中核心不处理的组合键：会改选区或文字的先结束拼音，其余的留着拼音
    static func refusedKeys() throws {
        func of(_ code: Int, _ flags: NSEvent.ModifierFlags, _ key: String = "") -> RefusedKey {
            .of(UInt16(code), flags: flags, unmodified: key)
        }
        for (code, key) in [(kVK_ANSI_A, "a"), (kVK_ANSI_X, "x"), (kVK_ANSI_V, "v"), (kVK_ANSI_Y, "y"), (kVK_LeftArrow, "\u{f702}"),
                            (kVK_UpArrow, "\u{f700}"), (kVK_End, "\u{f72b}"), (kVK_ForwardDelete, "\u{f728}")] {
            try check(of(code, .command, key) == .cancelThenPass, "Command+\(key) ends the composition first")
            try check(of(code, [], key) == .keep, "Plain keys belong to the core")
        }
        try check(of(kVK_ANSI_Z, .command, "z") == .cancelOnly && of(kVK_ANSI_Z, [.command, .shift], "Z") == .cancelThenPass, "Undo and redo")
        try check(of(kVK_ANSI_V, [.command, .option, .shift], "V") == .cancelThenPass, "Paste and match style")
        for key in ["c", "s", "f", "w"] { try check(of(kVK_ANSI_C, .command, key) == .keep, "Command+\(key) keeps the composition") }
        try check(of(kVK_ANSI_A, [.command, .control], "a") == .keep, "Command+Control+A keeps the composition")
        // 往回删只去掉拼音，不动已上屏的字
        try check(of(kVK_Delete, .command, "\u{7f}") == .cancelOnly && of(kVK_Delete, .option, "\u{7f}") == .cancelOnly
                  && of(kVK_ANSI_H, .control, "h") == .cancelOnly, "Deleting backward only drops the composition")
        try check(of(kVK_ANSI_A, .control, "a") == .cancelThenPass && of(kVK_ANSI_K, .control, "k") == .cancelThenPass
                  && of(kVK_ANSI_C, .control, "c") == .keep && of(kVK_Tab, .control, "\t") == .keep, "Control editing keys")
        try check(of(kVK_ANSI_A, .option, "a") == .cancelThenPass && of(kVK_Return, .option, "\r") == .keep
                  && of(kVK_Space, .option, " ") == .keep, "Option characters replace the composition")

        // 与文本框连起来：取消拼音后全选，已上屏的字还在，也没有拼音残留
        try MainActor.assumeIsolated {
            _ = NSApplication.shared
            let window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 300, height: 80), styleMask: .borderless, backing: .buffered, defer: true)
            window.isReleasedWhenClosed = false
            let text = NSTextView(frame: NSRect(x: 0, y: 0, width: 300, height: 80)), inline = InlinePresenter()
            window.contentView = text
            text.insertText("今天开会", replacementRange: NSRange(location: NSNotFound, length: 0))
            let mark: InlinePresenter.Mark = { text.setMarkedText($0, selectedRange: $1, replacementRange: $2) }
            @MainActor func show(_ s: String) {
                inline.apply(commit: nil, composition: .init(text: s, caret: s.count, selectedStart: 0, selectedEnd: s.count), insert: { _, _ in }, mark: mark)
            }
            show("ni hao")
            try check(text.string == "今天开会ni hao" && text.hasMarkedText(), "The composition is shown inline")
            show("")
            text.selectAll(nil)
            try check(text.string == "今天开会" && !text.hasMarkedText() && text.selectedRange().length == 4, "Select all after the composition ends")
        }
    }
}
