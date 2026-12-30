import AppKit

/// 候选窗的点击区：一扇看不见的窗，正好盖住候选框，把点击和滚动转给候选。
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
        isExcludedFromWindowsMenu = true   // 见 CandidatePanel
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

/// 与候选框本体同样大小
@MainActor
final class PanelClickArea: NSView {
    /// 这一点落在哪个候选或翻页箭头上
    var action: ((NSPoint) -> CandidateAction?)?
    var perform: ((CandidateAction) -> Void)?
    /// 列表向左滚过的距离
    var scroll: ((CGFloat) -> Void)?
    private var pressed: CandidateAction?

    override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }
    override var needsPanelToBecomeKey: Bool { false }

    override func mouseDown(with event: NSEvent) { press(at: convert(event.locationInWindow, from: nil)) }
    override func mouseUp(with event: NSEvent) { release(at: convert(event.locationInWindow, from: nil)) }
    override func scrollWheel(with event: NSEvent) {
        scroll?(-event.scrollingDeltaX * (event.hasPreciseScrollingDeltas ? 1 : 10))
    }

    func press(at point: NSPoint) { pressed = action?(point) }

    /// 与普通按钮一样，在同一个候选上松开才算点中
    func release(at point: NSPoint) {
        guard let target = pressed else { return }
        pressed = nil
        if action?(point) == target { perform?(target) }
    }
}
