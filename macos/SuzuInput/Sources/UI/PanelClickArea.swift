import AppKit

/// 候选窗的点击区：一扇看不见的窗，正好盖住候选框，把点击和滚动转给下面的候选。
/// 显示用的窗口要装下挂件、图片边框和阴影，比候选框大，它自己不接收鼠标，伸出去的部分点得到下面的应用
@MainActor
final class PanelClickWindow: NSPanel {
    let area = PanelClickArea()

    override var canBecomeKey: Bool { false }
    override var canBecomeMain: Bool { false }

    init() {
        super.init(contentRect: NSRect(x: 0, y: 0, width: 1, height: 1),
                   styleMask: [.borderless, .nonactivatingPanel], backing: .buffered, defer: true)
        isOpaque = false
        backgroundColor = .clear
        hasShadow = false
        hidesOnDeactivate = false
        isMovable = false
        isReleasedWhenClosed = false
        collectionBehavior = [.canJoinAllSpaces, .fullScreenAuxiliary, .ignoresCycle, .transient]
        // 明确设为 false：系统默认让全透明的像素漏过点击
        ignoresMouseEvents = false
        setAccessibilityElement(false)
        contentView = area
    }

    func cover(_ box: NSRect, level next: NSWindow.Level) {
        if level != next { level = next }
        if frame != box { setFrame(box, display: false) }
        if !isVisible { orderFrontRegardless() }
    }
}

@MainActor
final class PanelClickArea: NSView {
    /// 候选框本体，与点击区同样大小
    weak var panel: NSView?
    /// 候选列表，滚动转给它
    weak var list: NSScrollView?
    private weak var pressed: NSButton?

    override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }
    override var needsPanelToBecomeKey: Bool { false }

    override func mouseDown(with event: NSEvent) { press(at: convert(event.locationInWindow, from: nil)) }
    override func mouseUp(with event: NSEvent) { release(at: convert(event.locationInWindow, from: nil)) }
    override func scrollWheel(with event: NSEvent) { list?.scrollWheel(with: event) }

    func press(at point: NSPoint) {
        pressed = button(at: point)
        pressed?.highlight(true)
    }

    /// 与普通按钮一样，在同一个按钮上松开才算点中
    func release(at point: NSPoint) {
        guard let button = pressed else { return }
        pressed = nil
        button.highlight(false)
        if button.isEnabled, button === self.button(at: point) { button.sendAction(button.action, to: button.target) }
    }

    private func button(at point: NSPoint) -> NSButton? {
        guard let panel else { return nil }
        var hit = panel.hitTest(NSPoint(x: panel.frame.minX + point.x, y: panel.frame.minY + point.y))
        while let view = hit, view !== panel {
            if let button = view as? NSButton { return button }
            hit = view.superview
        }
        return nil
    }
}
