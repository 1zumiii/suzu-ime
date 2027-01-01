import AppKit

/// 从按键事件里认出“按住说话”。松开由 VoiceInput 查按键状态得知：F 键的松开不会送到输入法，松开时焦点也可能已经在别处
struct VoiceTrigger {
    /// 单独的修饰键要按住这么久才开始听，比短按切换中英的上限长
    static let hold: TimeInterval = 0.4
    /// 开始听之后这么快就松手，当作误触
    static let brief: TimeInterval = 0.3

    enum Outcome: Equatable {
        /// 与语音无关
        case pass
        /// 修饰键按下了，等它按够时间
        case arm
        /// 马上开始听，这个键不再交给应用
        case begin
        /// 按住时的重复
        case swallow
        case release
        /// 按住期间碰了别的键或鼠标
        case interrupt
    }

    var key = VoiceKey.standard
    private(set) var isDown = false

    mutating func handle(_ type: NSEvent.EventType, code: UInt16, flags: NSEvent.ModifierFlags) -> Outcome {
        let flags = flags.intersection(VoiceKey.modifierMask)
        if type == .flagsChanged {
            guard let own = key.ownFlag else { return .pass }
            guard code == key.code else { return isDown ? .interrupt : .pass }
            guard flags.contains(own) else {
                defer { isDown = false }
                return isDown ? .release : .pass
            }
            // Electron 应用按住时会重复发送同一个事件。已经按着别的修饰键时是组合键
            guard !isDown, flags == own else { return .pass }
            isDown = true
            return .arm
        }
        if type == .keyDown, key.ownFlag == nil, code == key.code, isDown || flags == key.flags {
            defer { isDown = true }
            return isDown ? .swallow : .begin
        }
        return .interrupt
    }

    mutating func released() { isDown = false }
}
