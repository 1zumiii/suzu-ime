import AppKit
import SwiftUI

/// 盖在数字框上：按住上下拖改数字，按住 ⇧ 每次变 10 倍。单击、双击和横着划选仍交给下面的输入框
struct NumberScrub: NSViewRepresentable {
    let range: ClosedRange<Double>
    let step: Double
    var editing = false
    /// 开始拖，返回此时的数值
    let begin: () -> Double
    let change: (Double) -> Void
    @Environment(\.isEnabled) private var enabled

    func makeNSView(context: Context) -> ScrubView { ScrubView() }
    func updateNSView(_ view: ScrubView, context: Context) {
        if view.spec?.editing != editing || view.enabled != enabled { view.window?.invalidateCursorRects(for: view) }
        view.spec = self
        view.enabled = enabled
    }

    /// 往上拖 up 点后的数值，按步长取整
    static func value(from base: Double, up: Double, fast: Bool, range: ClosedRange<Double>, step: Double) -> Double {
        let perPoint = max(step / 2, (range.upperBound - range.lowerBound) / 600) * (fast ? 10 : 1)
        let raw = (base + up * perPoint).clamped(to: range)
        guard step > 0 else { return raw }
        return (range.lowerBound + ((raw - range.lowerBound) / step).rounded() * step).clamped(to: range)
    }

    final class ScrubView: NSView {
        var spec: NumberScrub?
        var enabled = true
        private var press: NSEvent?
        /// 正在拖：按下时的数值、累计往上的距离、上次给出的数值。整段用按下时的那份设置，单位中途变了也不跳
        private var drag: (spec: NumberScrub, base: Double, up: Double, last: Double)?

        override func hitTest(_ point: NSPoint) -> NSView? { enabled ? super.hitTest(point) : nil }
        override func acceptsFirstMouse(for event: NSEvent?) -> Bool { false }
        override func resetCursorRects() {
            if enabled { addCursorRect(bounds, cursor: spec?.editing == true ? .iBeam : .resizeUpDown) }
        }

        override func mouseDown(with event: NSEvent) { press = event }

        override func mouseDragged(with event: NSEvent) {
            if var d = drag {
                d.up -= event.deltaY
                let next = NumberScrub.value(from: d.base, up: d.up, fast: event.modifierFlags.contains(.shift), range: d.spec.range, step: d.spec.step)
                if next != d.last { d.spec.change(next) }
                d.last = next
                drag = d
                return
            }
            guard let press, let spec else { return }
            let dx = event.locationInWindow.x - press.locationInWindow.x, dy = event.locationInWindow.y - press.locationInWindow.y
            guard max(abs(dx), abs(dy)) >= 3 else { return }
            if abs(dy) >= abs(dx) {
                let base = spec.begin()
                drag = (spec, base, 0, base)
                NSCursor.resizeUpDown.set()
            } else {
                self.press = nil
                forward(press)   // 横着划选
            }
        }

        override func mouseUp(with event: NSEvent) {
            defer { (press, drag) = (nil, nil) }
            guard drag == nil, let press else { return }
            window?.postEvent(event, atStart: true)   // 输入框按下后要等到这个松开
            forward(press)
        }

        private func forward(_ event: NSEvent) {
            guard let field = field(in: window?.contentView) else { return }
            if let editor = field.currentEditor() as? NSTextView { editor.mouseDown(with: event) } else { field.mouseDown(with: event) }
        }
        /// 盖着的那个输入框
        private func field(in view: NSView?) -> NSTextField? {
            guard let view, !view.isHidden else { return nil }
            if let f = view as? NSTextField, f.isEditable, f.convert(f.bounds, to: nil).intersects(convert(bounds, to: nil).insetBy(dx: 1, dy: 4)) { return f }
            return view.subviews.lazy.compactMap { self.field(in: $0) }.first
        }
    }
}
