import AppKit
import Carbon

/// 单独按一下 Shift、Control 或 Option：按下到松开之间没碰过别的键。输入法用它切换中英，设置应用用它录制切换键。
struct LoneModifier {
    /// 左右键分开列，切换时不分左右。name 是设置里的写法
    static let keys: [(code: UInt16, flag: NSEvent.ModifierFlags, name: String)] = [
        (UInt16(kVK_Shift), .shift, "Shift"), (UInt16(kVK_RightShift), .shift, "Shift"),
        (UInt16(kVK_Control), .control, "Control"), (UInt16(kVK_RightControl), .control, "Control"),
        (UInt16(kVK_Option), .option, "Alt"), (UInt16(kVK_RightOption), .option, "Alt"),
    ]
    private static let all: NSEvent.ModifierFlags = [.shift, .control, .option, .command]

    private var down: (code: UInt16, flag: NSEvent.ModifierFlags, at: TimeInterval, stamp: TimeInterval)?
    private var tainted = false

    /// 期间按了别的键、点了鼠标或动了别的修饰键：这次松开不算
    mutating func used() { if down != nil { tainted = true } }

    /// 处理一次 flagsChanged。松开时如果是单独按的，返回按下的那个键和按下的时刻。
    /// now 是处理到它的时刻，stamp 是事件自带的时刻，各自原样返回
    mutating func changed(code: UInt16, flag: NSEvent.ModifierFlags, flags: NSEvent.ModifierFlags,
                          now: TimeInterval, stamp: TimeInterval = 0) -> (code: UInt16, at: TimeInterval, stamp: TimeInterval)? {
        // 记着的键其实已经松开（松开时焦点在别处），不影响这一次
        if let d = down, d.flag != flag, !flags.contains(d.flag) { down = nil }
        guard flags.contains(flag) else {
            guard let d = down, d.flag == flag else { used(); return nil }
            down = nil
            return tainted ? nil : (d.code, d.at, d.stamp)
        }
        if let d = down {
            // Electron/Chromium 应用按住时会重复发送同一个键的 flagsChanged，不算别的键。左右两个同时按下算组合键
            if d.code != code || !flags.intersection(Self.all.subtracting(flag)).isEmpty { tainted = true }
        } else {
            down = (code, flag, now, stamp)
            tainted = !flags.intersection(Self.all.subtracting(flag)).isEmpty
        }
        return nil
    }
}
