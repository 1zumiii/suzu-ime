import Foundation

/// 聚焦到一个输入框时，如果停在英文，在光标旁提示一下。中文是常态，不提示。
/// 只管该不该提示，显示由 SuzuInputController 做
struct FocusHint {
    /// 有的应用换焦点时会连着激活几次，等它停下来
    static let settle: TimeInterval = 0.25
    /// 一直停在英文时，同一个应用里过这么久才再提示
    static let again: TimeInterval = 600

    private var shown: [String: TimeInterval] = [:]

    /// 用户切换了中英文。切到英文时已经看到提示，这个应用里不用再说；切回中文后重新算
    mutating func switched(app: String?, ascii: Bool, now: TimeInterval) {
        shown.removeAll()
        if ascii { shown[app ?? ""] = now }
    }

    /// 返回 true 时算作已经提示。focused 是焦点在能打字的输入框里；busy 是正在组字或已有别的提示；typed 是换过来之后已经按过键
    mutating func claim(app: String?, ascii: Bool, focused: Bool, busy: Bool, typed: Bool, now: TimeInterval) -> Bool {
        guard ascii, focused, !busy, !typed else { return false }
        if let at = shown[app ?? ""], now - at < Self.again { return false }
        shown[app ?? ""] = now
        return true
    }
}
