import AppKit

/// 一帧一帧跟上屏幕的余量。光有没有消失只看画出来的帧，静止的画面不画新帧，光也还在
struct HeadroomPace {
    static let linger: CFTimeInterval = 1       // 光消失多久才还
    private static let rise: CFTimeInterval = 0.25
    private(set) var asking = false
    private(set) var value: CGFloat = 1
    private var last: CFTimeInterval = 0
    private var dark: CFTimeInterval?     // 从哪一帧起没有光

    func faded(_ now: CFTimeInterval) -> Bool { dark.map { now - $0 > Self.linger } ?? false }
    func moving(room: CGFloat, now: CFTimeInterval) -> Bool { asking && (abs(room - value) > 0.01 || faded(now)) }

    mutating func ask(_ on: Bool) {
        asking = on
        dark = nil
        if !on { value = 1 }
    }

    mutating func step(room screen: CGFloat, now: CFTimeInterval, still: Bool) -> CGFloat {
        let dt = min(0.1, now - last), room = asking ? screen : 1, target = faded(now) ? 1 : room
        last = now
        // 屏幕变暗时立刻跟上：超出余量的部分会被截掉。自己要还的慢慢收
        value = still ? target : min(room, value + (target - value) * (1 - exp(-dt / Self.rise)))
        if abs(target - value) < 0.01 { value = target }
        return value
    }

    mutating func saw(lit: Bool, now: CFTimeInterval) { dark = lit ? nil : dark ?? now }
}

/// 高动态范围：什么时候向屏幕要更高的亮度，以及这一帧可以亮到白色的几倍。
/// 画面里有比白色亮的光时才要，光消失一会儿就还回去。屏幕的余量会随亮度和电量变，变了就重画，亮起来时慢慢跟上
@MainActor
final class SceneHeadroom: NSObject {
    /// 再亮就晃眼了。与引擎的上限相同
    static let most: CGFloat = 2.5
    /// 余量变了，静止的画面要重画一次
    var onChange: (() -> Void)?
    private var pace = HeadroomPace()
    private var asking: Bool { pace.asking }
    private unowned let view: NSView
    private let layer: CALayer
    private var lapse: Timer?

    init(view: NSView, layer: CALayer) {
        self.view = view
        self.layer = layer
        super.init()
        layer.toneMapMode = .never      // 亮部已经按余量压缩过，系统不用再压一遍
        let center = NotificationCenter.default
        var names = [NSApplication.didChangeScreenParametersNotification, NSWindow.didChangeScreenNotification, .NSProcessInfoPowerStateDidChange]
        if #available(macOS 26, *) {
            names += [.NSApplicationShouldBeginSuppressingHighDynamicRangeContent, .NSApplicationShouldEndSuppressingHighDynamicRangeContent]
        }
        for name in names { center.addObserver(self, selector: #selector(changed), name: name, object: nil) }
    }

    /// 还没跟到屏幕现在的余量，或者光已经消失、正要还回去
    var moving: Bool { pace.moving(room: room, now: CACurrentMediaTime()) }
    /// 屏幕真的给了余量
    var granted: Bool { asking && pace.value > 1.01 }

    /// 屏幕最多能给多少，不该用时为 1
    private var potential: CGFloat {
        guard let screen = view.window?.screen, !ProcessInfo.processInfo.isLowPowerModeEnabled else { return 1 }
        if #available(macOS 26, *), NSApp.applicationShouldSuppressHighDynamicRangeContent { return 1 }
        return min(screen.maximumPotentialExtendedDynamicRangeColorComponentValue, Self.most)
    }

    /// 屏幕现在给了多少
    private var room: CGFloat { max(1, min(view.window?.screen?.maximumExtendedDynamicRangeColorComponentValue ?? 1, Self.most)) }

    /// 画每一帧之前调用。still 为真时一步到位
    func step(_ scene: SceneTheme, still: Bool) -> CGFloat {
        if scene.hdr <= 0 || potential <= 1.01 { ask(false) }
        let now = CACurrentMediaTime(), value = pace.step(room: room, now: now, still: still)
        if pace.faded(now), value <= 1 { ask(false) }
        return value
    }

    /// 画完一帧之后调用，peak 为光最亮到白色的几倍
    func saw(_ peak: CGFloat, _ scene: SceneTheme) {
        guard scene.hdr > 0, potential > 1.01 else { return ask(false) }
        pace.saw(lit: peak > 1.02, now: CACurrentMediaTime())
        if peak > 1.02 {
            lapse?.invalidate()
            lapse = nil
            guard !asking else { return }
            ask(true)
            // 屏幕本来就有余量时，系统不会再通知
            if room > 1.01 { DispatchQueue.main.async { [weak self] in self?.onChange?() } }
        } else if asking, lapse == nil {     // 画面静止时之后不再画，到时候叫一声
            lapse = Timer.scheduledTimer(withTimeInterval: HeadroomPace.linger + 0.05, repeats: false) { [weak self] _ in
                MainActor.assumeIsolated { self?.onChange?() }
            }
        }
    }

    func ask(_ on: Bool) {
        if !on {
            lapse?.invalidate()
            lapse = nil
        }
        guard on != asking else { return }
        pace.ask(on)
        CATransaction.begin()
        CATransaction.setDisableActions(true)
        if #available(macOS 26, *) {
            layer.contentsHeadroom = on ? potential : 0
            layer.preferredDynamicRange = on ? .high : .standard
        } else {
            layer.wantsExtendedDynamicRangeContent = on
        }
        CATransaction.commit()
    }

    @objc private nonisolated func changed() {
        DispatchQueue.main.async { [weak self] in
            MainActor.assumeIsolated { self?.onChange?() }
        }
    }
}
