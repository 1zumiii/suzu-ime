import SwiftUI

/// 小方块取色按钮，点开系统调色板。系统的 ColorPicker 是胶囊形
struct HexColorPicker: NSViewRepresentable {
    let title: String
    let hex: String
    let opacity: Bool
    let set: (String) -> Void
    @Environment(\.isEnabled) private var enabled

    func makeNSView(context: Context) -> ColorSwatch { ColorSwatch() }

    /// 选中的元素换了，这里会换上新的颜色和 set，开着的调色板随之改到新元素上
    func updateNSView(_ view: ColorSwatch, context: Context) {
        view.set = set
        view.opacity = opacity
        view.hex = hex
        view.isEnabled = enabled
        view.setAccessibilityLabel(title)
        view.refresh()
    }

    func sizeThatFits(_ proposal: ProposedViewSize, nsView: ColorSwatch, context: Context) -> CGSize? { CGSize(width: 15, height: 15) }
}

final class ColorSwatch: NSControl {
    var set: (String) -> Void = { _ in }
    var hex = ""
    var opacity = false

    /// 调色板全局只有一个，记住它正在给谁取色
    private static weak var active: ColorSwatch?
    private static var syncing = false
    private var color: NSColor { AppearanceSettings.nsColor(hex: hex, fallback: .white) }

    override init(frame: NSRect) {
        super.init(frame: frame)
        setAccessibilityElement(true)
        setAccessibilityRole(.colorWell)
    }

    required init?(coder: NSCoder) { nil }

    func refresh() {
        setAccessibilityValue(hex)
        needsDisplay = true
        guard Self.active === self else { return }
        if isEnabled { syncPanel() } else { release() }
    }

    override func draw(_ dirtyRect: NSRect) {
        let shape = NSBezierPath(roundedRect: bounds.insetBy(dx: 0.5, dy: 0.5), xRadius: 4, yRadius: 4), color = color
        NSGraphicsContext.saveGraphicsState()
        if !isEnabled { NSGraphicsContext.current?.cgContext.setAlpha(0.4) }
        if color.alphaComponent < 1 {     // 半透明时垫棋盘格
            NSGraphicsContext.saveGraphicsState()
            shape.addClip()
            NSColor.white.setFill()
            bounds.fill()
            NSColor(white: 0.75, alpha: 1).setFill()
            let w = bounds.width / 4
            for y in 0..<4 { for x in 0..<4 where (x + y) % 2 == 1 { NSRect(x: CGFloat(x) * w, y: CGFloat(y) * w, width: w, height: w).fill() } }
            NSGraphicsContext.restoreGraphicsState()
        }
        color.setFill()
        shape.fill()
        NSColor.labelColor.withAlphaComponent(0.25).setStroke()
        shape.lineWidth = 1
        shape.stroke()
        NSGraphicsContext.restoreGraphicsState()
    }

    // MARK: 操作

    override var acceptsFirstResponder: Bool { isEnabled }
    override var focusRingMaskBounds: NSRect { bounds }
    override func drawFocusRingMask() { NSBezierPath(roundedRect: bounds, xRadius: 4, yRadius: 4).fill() }
    override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }
    override func mouseDown(with event: NSEvent) { open() }
    override func keyDown(with event: NSEvent) { if event.charactersIgnoringModifiers == " " { open() } else { super.keyDown(with: event) } }
    override func accessibilityPerformPress() -> Bool { open(); return isEnabled }

    private func open() {
        guard isEnabled else { return }
        Self.active = self
        syncPanel()
        let panel = NSColorPanel.shared
        panel.setTarget(self)
        panel.setAction(#selector(pick(_:)))
        panel.orderFront(nil)
    }

    /// 换透明度选项和颜色时调色板都会立刻回调，前者带的还是上一个元素的颜色，都不能当成用户取色
    private func syncPanel() {
        let panel = NSColorPanel.shared
        Self.syncing = true
        defer { Self.syncing = false }
        if panel.showsAlpha != opacity { panel.showsAlpha = opacity }
        if AppearanceSettings.hexString(from: panel.color) != AppearanceSettings.hexString(from: color) { panel.color = color }
    }

    @objc private func pick(_ panel: NSColorPanel) {
        let next = AppearanceSettings.hexString(from: opacity ? panel.color : panel.color.withAlphaComponent(1))
        guard Self.active === self, !Self.syncing, next != AppearanceSettings.hexString(from: color) else { return }
        hex = next
        needsDisplay = true
        set(next)
    }

    private func release() {
        Self.active = nil
        let panel = NSColorPanel.shared
        panel.setTarget(nil)
        panel.setAction(nil)
        panel.orderOut(nil)
    }

    /// 元素取消选中后按钮消失，调色板也收起来
    override func viewWillMove(toWindow window: NSWindow?) {
        super.viewWillMove(toWindow: window)
        if window == nil, Self.active === self { release() }
    }
}
