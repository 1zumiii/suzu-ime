import AppKit
import OSLog
import SwiftUI

private let scrollLog = Logger(subsystem: "izumiii.suzu.settings", category: "scrollbar")

/// SwiftUI 会在切页、展开分组或打开 sheet 时创建新的滚动区。
/// 首次显示时处理现有滚动区，之后只处理发生变化的裁剪视图。
@MainActor
final class SettingsScrollbars: NSObject {
    static let shared = SettingsScrollbars()
    private weak var mainWindow: NSWindow?
    private let installed = NSHashTable<SlimScroller>.weakObjects()
    private let pending = NSHashTable<NSScrollView>.weakObjects()

    var syzygy = false {
        didSet {
            for bar in installed.allObjects { bar.indicator.needsDisplay = true }
        }
    }

    /// 滚动条自己画，不占位。系统设成“始终显示滚动条”时，SwiftUI 会反复换回占一列的旧样式，
    /// 页面禁用、恢复（如套用主题）时内容就左右跳动，所以让本程序始终用浮动样式。只对本进程生效，不写入偏好
    static func useOverlayStyle() {
        let defaults = UserDefaults.standard
        var arguments = defaults.volatileDomain(forName: UserDefaults.argumentDomain)
        arguments["AppleShowScrollBars"] = "WhenScrolling"
        defaults.setVolatileDomain(arguments, forName: UserDefaults.argumentDomain)
    }

    func start(in window: NSWindow) {
        mainWindow = window
        let center = NotificationCenter.default
        for name in [NSView.boundsDidChangeNotification, NSView.frameDidChangeNotification] {
            center.addObserver(self, selector: #selector(clipChanged), name: name, object: nil)
        }
        center.addObserver(self, selector: #selector(windowReady), name: NSWindow.didBecomeKeyNotification, object: nil)
        if let root = window.contentView { visit(root) }
    }

    private func belongsToSettings(_ window: NSWindow?) -> Bool {
        guard let window, !(window is NSSavePanel) else { return false }
        return window === mainWindow || belongsToSettings(window.sheetParent)
    }

    @objc private func windowReady(_ note: Notification) {
        guard let window = note.object as? NSWindow, belongsToSettings(window),
              let root = window.contentView else { return }
        visit(root)
    }

    private func visit(_ view: NSView) {
        if let scroll = view as? NSScrollView { install(in: scroll) }
        for child in view.subviews { visit(child) }
    }

    func pageChanged() {
        DispatchQueue.main.async { [weak self] in
            guard let self, let root = self.mainWindow?.contentView else { return }
            self.visit(root)
        }
    }

    @objc private func clipChanged(_ note: Notification) {
        guard let clip = note.object as? NSClipView,
              let scroll = (clip.superview as? NSScrollView) ?? clip.enclosingScrollView,
              scroll.contentView === clip else { return }
        if let bar = scroll.verticalScroller as? SlimScroller {
            bar.indicator.update(clip)
            return
        }
        // 新建的滚动区第一次布局时往往还没放进窗口，等确认归属再替换就晚了，系统滚动条会先闪一下。
        // 所以还没进窗口的也先设为透明（只改透明度，不动视图树），确认不属于设置窗口再恢复
        guard !pending.contains(scroll), scroll.window == nil || belongsToSettings(scroll.window) else { return }
        pending.add(scroll)
        scroll.verticalScroller?.alphaValue = 0
        settle(scroll, attempts: 5)
    }

    /// 布局通知内不修改视图树：下一轮主循环再替换。还没进窗口的多等几轮
    private func settle(_ scroll: NSScrollView, attempts: Int) {
        DispatchQueue.main.async { [weak scroll] in
            guard let scroll else { return }
            if scroll.window == nil, attempts > 0 {
                self.settle(scroll, attempts: attempts - 1)
                return
            }
            self.pending.remove(scroll)
            if self.belongsToSettings(scroll.window) {
                self.install(in: scroll)
            } else if !(scroll.verticalScroller is SlimScroller) {
                scroll.verticalScroller?.alphaValue = 1
            }
        }
    }

    private func install(in scroll: NSScrollView) {
        guard belongsToSettings(scroll.window), scroll.hasVerticalScroller,
              let old = scroll.verticalScroller, !(old is SlimScroller) else { return }
        let bar = SlimScroller(frame: NSRect(x: 0, y: 0, width: 15, height: max(30, scroll.bounds.height)))
        bar.controlSize = old.controlSize
        scroll.scrollerStyle = .overlay
        scroll.verticalScroller = bar
        installed.add(bar)
        let clip = scroll.contentView
        clip.postsBoundsChangedNotifications = true
        clip.postsFrameChangedNotifications = true
        // 系统可能在隐藏浮动滚动条时将其移出视图树，指示器跟随滚动区本身。
        for view in scroll.subviews where view is ScrollIndicator { view.removeFromSuperview() }
        bar.indicator.wantsLayer = true
        scroll.addSubview(bar.indicator, positioned: .above, relativeTo: nil)
        bar.indicator.layer?.zPosition = 1
        scroll.reflectScrolledClipView(clip)
        bar.indicator.update(clip)
        scrollLog.notice("installed viewport=\(clip.bounds.height) document=\(clip.documentRect.height)")
    }
}

/// 原生滚动条只负责拖动、轨道点击和辅助功能，绘制与系统的自动隐藏分离。
private final class SlimScroller: NSScroller {
    override class var isCompatibleWithOverlayScrollers: Bool { true }
    let indicator = ScrollIndicator()

    override func trackKnob(with event: NSEvent) {
        indicator.dragging = true
        defer { indicator.dragging = false }
        super.trackKnob(with: event)
    }

    override func drawKnobSlot(in slotRect: NSRect, highlight flag: Bool) {}
    override func drawKnob() {}

    override var knobProportion: CGFloat {
        didSet {
            if let scroll = indicator.superview as? NSScrollView { indicator.update(scroll.contentView) }
        }
    }
}

/// 位置只取决于文档和可视区，不依赖系统浮动滑块的可见性或 rect(for: .knob)。
private final class ScrollIndicator: NSView {
    override var isFlipped: Bool { true }
    override func hitTest(_ point: NSPoint) -> NSView? { nil }

    private var thumb = NSRect.zero
    private var hoverArea: NSTrackingArea?
    private var hovering = false
    var dragging = false { didSet { reveal() } }
    private var active: Bool { hovering || dragging }
    private var loggedDraw = false
    private var loggedScroll = false

    func update(_ clip: NSClipView) {
        let visible = clip.bounds
        let document = clip.documentRect
        let track = clip.frame
        let range = document.height - visible.height
        guard range > 0.5, visible.height > 0, track.height > 6, track.width > 0 else {
            isHidden = true
            thumb = .zero
            return
        }
        let height = track.height - 6
        let length = min(height, max(24, height * visible.height / document.height))
        let fraction = min(1, max(0, (visible.minY - document.minY) / range))
        let y = 3 + (height - length) * (clip.isFlipped ? fraction : 1 - fraction)
        let next = NSRect(x: track.maxX - 13, y: track.minY, width: 13, height: track.height)
        let rect = NSRect(x: 0, y: y, width: 13, height: length)
        guard isHidden || frame != next || rect != thumb else { return }
        if !loggedScroll && !thumb.isEmpty && thumb.minY != y {
            scrollLog.notice("moved offset=\(visible.minY) range=\(range) thumbY=\(y)")
            loggedScroll = true
        }
        isHidden = false
        if frame != next { frame = next }
        thumb = rect
        reveal()
    }

    override func updateTrackingAreas() {
        super.updateTrackingAreas()
        if let hoverArea { removeTrackingArea(hoverArea) }
        let area = NSTrackingArea(rect: .zero, options: [.mouseEnteredAndExited, .activeInKeyWindow, .inVisibleRect],
                                  owner: self, userInfo: nil)
        addTrackingArea(area)
        hoverArea = area
    }

    override func mouseEntered(with event: NSEvent) {
        hovering = true
        reveal()
    }

    override func mouseExited(with event: NSEvent) {
        hovering = false
        reveal()
    }

    private func reveal() {
        needsDisplay = true
        layer?.removeAnimation(forKey: "fade")
        guard let layer else { return }
        layer.opacity = 1
        guard !active else { return }
        let fade = CABasicAnimation(keyPath: "opacity")
        fade.fromValue = 1
        fade.toValue = 0
        fade.fillMode = .forwards
        fade.isRemovedOnCompletion = false
        fade.beginTime = layer.convertTime(CACurrentMediaTime(), from: nil) + 1
        fade.duration = 0.24
        layer.add(fade, forKey: "fade")
    }

    override func draw(_ dirtyRect: NSRect) {
        guard !thumb.isEmpty else { return }
        let width: CGFloat = active ? 6 : 3
        let rect = NSRect(x: bounds.midX - width / 2, y: thumb.minY, width: width, height: thumb.height)
        let color = SettingsScrollbars.shared.syzygy ? NSColor(SyzygyTheme.accent) : NSColor.secondaryLabelColor
        color.withAlphaComponent(active ? 0.85 : 0.55).setFill()
        NSBezierPath(roundedRect: rect, xRadius: width / 2, yRadius: width / 2).fill()
        if !loggedDraw {
            scrollLog.notice("drawn width=\(width) height=\(rect.height) x=\(self.frame.minX)")
            loggedDraw = true
        }
    }
}
