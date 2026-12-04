import AppKit
import Carbon

struct RimeKey: Equatable {
    let code: Int32
    let modifiers: Int32
}

struct RimeKeyTranslator {
    /// 左/右 Shift 只有按住时长不超过此阈值、且期间未按其他键或修饰键时，松开才会向 Rime 发送单按切换。
    static let shortShiftThreshold: TimeInterval = 0.35

    private var lastFlags: NSEvent.ModifierFlags = []
    private var pressedModifiers: Set<UInt16> = []
    private var taintedModifiers: Set<UInt16> = []
    private var shiftDownAt: TimeInterval?
    private var shiftDownKey: (code: UInt16, keysym: Int32)?
    private var shiftTainted = false

    private static let modifiers: [(code: UInt16, flag: NSEvent.ModifierFlags, keysym: Int32)] = [
        (UInt16(kVK_Shift), .shift, 0xffe1), (UInt16(kVK_RightShift), .shift, 0xffe2),
        (UInt16(kVK_Control), .control, 0xffe3), (UInt16(kVK_RightControl), .control, 0xffe4),
        (UInt16(kVK_Option), .option, 0xffe9), (UInt16(kVK_RightOption), .option, 0xffea),
        (UInt16(kVK_Command), .command, 0xffeb), (UInt16(kVK_RightCommand), .command, 0xffec),
        (UInt16(kVK_CapsLock), .capsLock, 0xffe5),
    ]

    private static let nonPrinting: [UInt16: Int32] = [
        UInt16(kVK_Delete): 0xff08, UInt16(kVK_Tab): 0xff09, UInt16(kVK_Return): 0xff0d,
        UInt16(kVK_Escape): 0xff1b, UInt16(kVK_ForwardDelete): 0xffff, UInt16(kVK_Help): 0xff6a,
        UInt16(kVK_Home): 0xff50, UInt16(kVK_LeftArrow): 0xff51, UInt16(kVK_UpArrow): 0xff52,
        UInt16(kVK_RightArrow): 0xff53, UInt16(kVK_DownArrow): 0xff54, UInt16(kVK_PageUp): 0xff55,
        UInt16(kVK_PageDown): 0xff56, UInt16(kVK_End): 0xff57,
        UInt16(kVK_ANSI_KeypadClear): 0xff7f, UInt16(kVK_ANSI_KeypadEnter): 0xff8d,
        UInt16(kVK_ANSI_KeypadMultiply): 0xffaa, UInt16(kVK_ANSI_KeypadPlus): 0xffab,
        UInt16(kVK_ANSI_KeypadMinus): 0xffad, UInt16(kVK_ANSI_KeypadDecimal): 0xffae,
        UInt16(kVK_ANSI_KeypadDivide): 0xffaf, UInt16(kVK_ANSI_KeypadEquals): 0xffbd,
        UInt16(kVK_ANSI_Keypad0): 0xffb0, UInt16(kVK_ANSI_Keypad1): 0xffb1,
        UInt16(kVK_ANSI_Keypad2): 0xffb2, UInt16(kVK_ANSI_Keypad3): 0xffb3,
        UInt16(kVK_ANSI_Keypad4): 0xffb4, UInt16(kVK_ANSI_Keypad5): 0xffb5,
        UInt16(kVK_ANSI_Keypad6): 0xffb6, UInt16(kVK_ANSI_Keypad7): 0xffb7,
        UInt16(kVK_ANSI_Keypad8): 0xffb8, UInt16(kVK_ANSI_Keypad9): 0xffb9,
        UInt16(kVK_F1): 0xffbe, UInt16(kVK_F2): 0xffbf, UInt16(kVK_F3): 0xffc0,
        UInt16(kVK_F4): 0xffc1, UInt16(kVK_F5): 0xffc2, UInt16(kVK_F6): 0xffc3,
        UInt16(kVK_F7): 0xffc4, UInt16(kVK_F8): 0xffc5, UInt16(kVK_F9): 0xffc6,
        UInt16(kVK_F10): 0xffc7, UInt16(kVK_F11): 0xffc8, UInt16(kVK_F12): 0xffc9,
        UInt16(kVK_F13): 0xffca, UInt16(kVK_F14): 0xffcb, UInt16(kVK_F15): 0xffcc,
        UInt16(kVK_F16): 0xffcd, UInt16(kVK_F17): 0xffce, UInt16(kVK_F18): 0xffcf,
        UInt16(kVK_F19): 0xffd0, UInt16(kVK_F20): 0xffd1,
    ]

    /// 标记当前已按住的修饰键已参与组合操作（如按键、鼠标点击），松开时不再触发单按切换。
    mutating func markModifiersUsed() {
        taintedModifiers.formUnion(pressedModifiers)
        if shiftDownKey != nil {
            shiftTainted = true
        }
    }

    mutating func translate(_ event: NSEvent,
                            now: TimeInterval = ProcessInfo.processInfo.systemUptime) -> [RimeKey] {
        let flags = event.modifierFlags
        if event.type == .flagsChanged { return translateModifier(event.keyCode, flags: flags, now: now) }
        guard event.type == .keyDown else { return [] }
        // 任何按键按下（包括被透传的 Command 快捷键）都会污染当前已按住的修饰键，
        // 防止按住 Shift 打问号/感叹号或组合快捷键后松开时误切英文。
        markModifiersUsed()
        if let key = Self.translateKeyDown(event.keyCode, flags: flags, characters: event.characters,
                                           unmodified: event.charactersIgnoringModifiers) {
            return [key]
        }
        return []
    }

    static func translateKeyDown(_ code: UInt16, flags: NSEvent.ModifierFlags,
                                 characters: String?, unmodified: String?) -> RimeKey? {
        guard !flags.contains(.command) else { return nil }
        let mask = rimeMask(flags)
        if let keysym = nonPrinting[code] {
            return RimeKey(code: keysym, modifiers: mask)
        }
        // Control / Option can produce control characters or composed glyphs. Rime needs the base key.
        let shortcut = !flags.intersection([.control, .option]).isEmpty
        let text = shortcut ? unmodified : (characters ?? unmodified)
        guard let text, text.unicodeScalars.count == 1, let scalar = text.unicodeScalars.first else { return nil }
        let value = Int32(scalar.value)
        guard value >= 0x20, !(0x7f...0x9f).contains(value), !(0xf700...0xf8ff).contains(value) else { return nil }
        return RimeKey(code: value <= 0xff ? value : 0x01000000 | value, modifiers: mask)
    }

    mutating func translateModifier(_ code: UInt16, flags: NSEvent.ModifierFlags,
                                    now: TimeInterval = ProcessInfo.processInfo.systemUptime) -> [RimeKey] {
        let changed = lastFlags.symmetricDifference(flags).intersection(.deviceIndependentFlagsMask)
        lastFlags = flags
        guard let key = Self.modifiers.first(where: { $0.code == code })
                ?? Self.modifiers.first(where: { changed == $0.flag }) else { return [] }
        let mask = Self.rimeMask(flags)
        if key.flag == .capsLock {
            if shiftDownKey != nil { shiftTainted = true }
            return changed.contains(.capsLock) ? [RimeKey(code: key.keysym, modifiers: mask ^ (1 << 1))] : []
        }
        if key.flag == .shift {
            if !flags.contains(.shift) {
                let downAt = shiftDownAt
                let downKey = shiftDownKey
                let tainted = shiftTainted
                shiftDownAt = nil
                shiftDownKey = nil
                shiftTainted = false
                // 只有干净短按（未按其他键/修饰键、且时长 <= shortShiftThreshold）才在松开时补发 press+release 给 Rime。
                if !tainted, let downAt, let downKey, now - downAt <= Self.shortShiftThreshold {
                    return [
                        RimeKey(code: downKey.keysym, modifiers: mask | (1 << 0)),
                        RimeKey(code: downKey.keysym, modifiers: mask | (1 << 30)),
                    ]
                }
                return []
            }
            // Shift 按下：暂不发给 Rime，避免与 Rime 内部 ascii_composer 状态失步。
            // Electron/Chromium 应用按住 Shift 时常会重复发送同一个 keyCode 的 flagsChanged(.shift)，直接忽略重复事件。
            let otherMods = !flags.intersection([.control, .option, .command]).isEmpty || !pressedModifiers.isEmpty
            if otherMods {
                shiftTainted = true
                taintedModifiers.formUnion(pressedModifiers)
                if shiftDownKey == nil {
                    shiftDownKey = (key.code, key.keysym)
                    shiftDownAt = now
                }
            } else if let existing = shiftDownKey {
                if existing.code != key.code {
                    // 左右两个 Shift 同时按下视为组合键，松开不切换。
                    shiftTainted = true
                }
            } else {
                shiftDownKey = (key.code, key.keysym)
                shiftDownAt = now
                shiftTainted = false
            }
            return []
        }
        // 非 Shift 修饰键变化时，如果正按着 Shift，则标记 Shift 已参与组合键（如 Shift+Command+4 截图）。
        if shiftDownKey != nil {
            shiftTainted = true
        }
        if !flags.contains(key.flag) {
            var wasTainted = false
            for modifier in Self.modifiers where modifier.flag == key.flag {
                pressedModifiers.remove(modifier.code)
                if taintedModifiers.remove(modifier.code) != nil {
                    wasTainted = true
                }
            }
            if wasTainted { return [] }
            return [RimeKey(code: key.keysym, modifiers: mask | (1 << 30))]
        }
        if pressedModifiers.remove(key.code) != nil {
            if taintedModifiers.remove(key.code) != nil { return [] }
            return [RimeKey(code: key.keysym, modifiers: mask | (1 << 30))]
        }
        if !pressedModifiers.isEmpty {
            taintedModifiers.formUnion(pressedModifiers)
            taintedModifiers.insert(key.code)
        }
        pressedModifiers.insert(key.code)
        return [RimeKey(code: key.keysym, modifiers: mask)]
    }

    private static func rimeMask(_ flags: NSEvent.ModifierFlags) -> Int32 {
        var mask: Int32 = 0
        if flags.contains(.shift) { mask |= 1 << 0 }
        if flags.contains(.capsLock) { mask |= 1 << 1 }
        if flags.contains(.control) { mask |= 1 << 2 }
        if flags.contains(.option) { mask |= 1 << 3 }
        if flags.contains(.command) { mask |= 1 << 26 }
        return mask
    }
}
