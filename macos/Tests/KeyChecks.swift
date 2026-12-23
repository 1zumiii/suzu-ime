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
}
