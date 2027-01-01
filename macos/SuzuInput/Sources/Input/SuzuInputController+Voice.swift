import AppKit

extension SuzuInputController {
    /// 未上屏文字最后一行的位置，听写的小条放在它下面
    func voiceAnchor(length: Int) -> NSRect? {
        guard let host else { return nil }
        if length > 1 {
            var line = NSRect.zero
            _ = host.attributes(forCharacterIndex: length - 1, lineHeightRectangle: &line)
            if line.size != .zero, PanelPlacement.screenIndex(for: line, frames: NSScreen.screens.map(\.frame)) != nil { return line }
        }
        return caretRect(in: host).flatMap { $0.size == .zero ? nil : $0 }
    }

    /// 应用不报光标位置时放在窗口左下角
    func voiceStandIn() -> NSRect? {
        HostWindow.corner(app: appID, level: Int(host?.windowLevel() ?? 0))
    }
}
