import AppKit

extension SuzuInputController {
    /// 应用要拿这个键去改选区或文字时先取消拼音。返回这个键是否就此用掉
    func endComposition(before event: NSEvent) -> Bool {
        guard isComposing else { return false }
        let refused = RefusedKey.of(event.keyCode, flags: event.modifierFlags, unmodified: event.charactersIgnoringModifiers)
        guard refused != .keep else { return false }
        run(SUZU_CMD_CLEAR_COMPOSITION)
        return refused == .cancelOnly
    }
}
