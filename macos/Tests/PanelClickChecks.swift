import AppKit

/// 候选窗的点击区：候选框在窗口里有偏移（四周留给挂件与阴影）时，点击仍落在对应的候选上。不显示窗口
@MainActor
enum PanelClickChecks {
    struct Failure: Error, CustomStringConvertible { let description: String }

    private final class Target: NSObject {
        var chosen: [Int] = []
        @objc func choose(_ sender: NSButton) { chosen.append(sender.tag) }
    }

    nonisolated static func run() throws { try MainActor.assumeIsolated { try check() } }

    private static func check() throws {
        let target = Target()
        let container = NSView(frame: NSRect(x: 0, y: 0, width: 300, height: 160))
        let box = NSView(frame: NSRect(x: 40, y: 30, width: 200, height: 40))
        container.addSubview(box)
        for i in 0..<3 {
            let button = NSButton(title: "\(i)", target: target, action: #selector(Target.choose(_:)))
            button.isBordered = false
            button.tag = i
            button.isEnabled = i < 2
            button.frame = NSRect(x: 10 + 60 * i, y: 5, width: 50, height: 30)
            box.addSubview(button)
        }
        let area = PanelClickArea(frame: NSRect(x: 0, y: 0, width: 200, height: 40))
        area.panel = box
        func click(_ down: NSPoint, _ up: NSPoint? = nil) { area.press(at: down); area.release(at: up ?? down) }
        let first = NSPoint(x: 30, y: 20), second = NSPoint(x: 90, y: 20), disabled = NSPoint(x: 150, y: 20), gap = NSPoint(x: 3, y: 20)
        click(first); click(second)
        click(first, second)     // 按下后移开再松手：不选
        click(gap); click(disabled); click(gap, first)
        area.release(at: first)  // 没有按下过
        guard target.chosen == [0, 1] else { throw Failure(description: "Clicks reach the right candidates: \(target.chosen)") }

        // 显示用的窗口不接收鼠标，点击区接收，且不抢焦点
        let clicks = PanelClickWindow()
        guard CandidatePanel().ignoresMouseEvents, !clicks.ignoresMouseEvents, !clicks.canBecomeKey, !clicks.isVisible else {
            throw Failure(description: "Only the click area takes the mouse")
        }
    }
}
