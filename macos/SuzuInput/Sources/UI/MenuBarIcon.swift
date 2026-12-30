import AppKit
import Carbon

/// 屏幕顶边英文状态光条：不占用菜单栏图标位、不替代系统原生的“铃”，
/// 只在 Suzu 处于英文模式时在菜单栏底边亮起一条极细的紫色微光细线，切回中文或切到其他输入法时淡出隐藏。
@MainActor
final class MenuBarIcon: NSObject {
    static let shared = MenuBarIcon()

    private static let barHeight: CGFloat = 2.5

    private var panel: NSPanel?
    private var imageView: NSImageView?
    private var appearance: NSKeyValueObservation?
    private var screenObserver: NSObjectProtocol?
    private(set) var enabled = false
    private(set) var ascii = false
    private(set) var ours = false
    private var started = false

    func start(content: @escaping () -> NSMenu?) {
        _ = content
        guard !started else { return }
        started = true
        enabled = MacInputPrefs.load().englishTopGlow
        Subscriptions.add(DistributedNotificationCenter.default(),
                          forName: Notification.Name(kTISNotifySelectedKeyboardInputSourceChanged as String),
                          object: nil, queue: .main) { _ in
            Task { @MainActor in MenuBarIcon.shared.sourceChanged() }
        }
        Subscriptions.add(DistributedNotificationCenter.default(),
                          forName: MacInputPrefs.changedNotification,
                          object: nil, queue: .main) { _ in
            Task { @MainActor in MenuBarIcon.shared.reloadPrefs() }
        }
        screenObserver = NotificationCenter.default.addObserver(
            forName: NSApplication.didChangeScreenParametersNotification,
            object: nil, queue: .main
        ) { _ in
            Task { @MainActor in MenuBarIcon.shared.relayoutIfVisible() }
        }
        sourceChanged()
    }

    func reloadPrefs() {
        enabled = MacInputPrefs.load().englishTopGlow
        syncVisibility()
    }

    func stop() {
        started = false
        if let screenObserver { NotificationCenter.default.removeObserver(screenObserver) }
        screenObserver = nil
        appearance = nil
        panel?.orderOut(nil)
        panel = nil
        imageView = nil
    }

    func show(ascii: Bool) {
        self.ascii = ascii
        if ascii && !ours { refreshOurs() }
        syncVisibility()
    }

    private func sourceChanged() {
        refreshOurs()
        syncVisibility()
    }

    private func refreshOurs() {
        guard let source = TISCopyCurrentKeyboardInputSource()?.takeRetainedValue(),
              let raw = TISGetInputSourceProperty(source, kTISPropertyInputSourceID),
              let bundleID = Bundle.main.bundleIdentifier else { return }
        let id = Unmanaged<CFString>.fromOpaque(raw).takeUnretainedValue() as String
        ours = id == bundleID || id.hasPrefix(bundleID + ".")
    }

    private func syncVisibility() {
        guard started else { return }
        if Self.shouldShow(enabled: enabled, ours: ours, ascii: ascii) {
            showBar()
        } else {
            hideBar()
        }
    }

    private func ensurePanel() -> NSPanel {
        if let panel { return panel }
        let created = NSPanel(
            contentRect: NSRect(x: 0, y: 0, width: 400, height: Self.barHeight),
            styleMask: [.borderless, .nonactivatingPanel],
            backing: .buffered,
            defer: false
        )
        created.isOpaque = false
        created.backgroundColor = .clear
        created.hasShadow = false
        created.ignoresMouseEvents = true
        created.hidesOnDeactivate = false
        created.isExcludedFromWindowsMenu = true   // 见 CandidatePanel
        created.level = NSWindow.Level(rawValue: NSWindow.Level.statusBar.rawValue + 1)
        created.collectionBehavior = [.canJoinAllSpaces, .stationary, .ignoresCycle, .fullScreenAuxiliary]
        created.alphaValue = 0

        let view = NSImageView(frame: NSRect(x: 0, y: 0, width: 400, height: Self.barHeight))
        view.imageScaling = .scaleAxesIndependently
        view.autoresizingMask = [.width, .height]
        created.contentView = view
        appearance = created.observe(\.effectiveAppearance) { _, _ in
            Task { @MainActor in MenuBarIcon.shared.redraw() }
        }
        panel = created
        imageView = view
        return created
    }

    private func showBar() {
        let panel = ensurePanel()
        layout(panel)
        redraw()
        if !panel.isVisible { panel.orderFrontRegardless() }
        NSAnimationContext.runAnimationGroup { ctx in
            ctx.duration = 0.14
            panel.animator().alphaValue = 1
        }
    }

    private func hideBar() {
        guard let panel, panel.isVisible else { return }
        NSAnimationContext.runAnimationGroup({ ctx in
            ctx.duration = 0.12
            panel.animator().alphaValue = 0
        }, completionHandler: {
            Task { @MainActor in
                if !Self.shouldShow(enabled: MenuBarIcon.shared.enabled, ours: MenuBarIcon.shared.ours, ascii: MenuBarIcon.shared.ascii) {
                    MenuBarIcon.shared.panel?.orderOut(nil)
                }
            }
        })
    }

    private func relayoutIfVisible() {
        guard let panel, panel.isVisible else { return }
        layout(panel)
        redraw()
    }

    private func layout(_ panel: NSPanel) {
        guard let screen = activeScreen() else { return }
        let frame = Self.barFrame(screenFrame: screen.frame, visibleFrame: screen.visibleFrame, height: Self.barHeight)
        if panel.frame != frame { panel.setFrame(frame, display: false) }
    }

    private func activeScreen() -> NSScreen? {
        let mouse = NSEvent.mouseLocation
        return NSScreen.screens.first(where: { $0.frame.contains(mouse) }) ?? NSScreen.main ?? NSScreen.screens.first
    }

    private func redraw() {
        guard let panel, let imageView else { return }
        let dark = panel.effectiveAppearance.bestMatch(from: [.aqua, .darkAqua]) == .darkAqua
        imageView.image = Self.glowImage(width: max(panel.frame.width, 64), height: Self.barHeight, dark: dark)
    }

    static func shouldShow(enabled: Bool, ours: Bool, ascii: Bool) -> Bool {
        enabled && ours && ascii
    }

    static func barFrame(screenFrame: NSRect, visibleFrame: NSRect, height: CGFloat) -> NSRect {
        let menuBarHeight = max(0, screenFrame.maxY - visibleFrame.maxY)
        let topY = menuBarHeight > 0 ? visibleFrame.maxY : screenFrame.maxY
        return NSRect(x: screenFrame.minX, y: topY - height, width: screenFrame.width, height: height)
    }

    static func glowImage(width: CGFloat, height: CGFloat, dark: Bool) -> NSImage {
        let core = dark ? NSColor(srgbRed: 0xB7 / 255, green: 0x9C / 255, blue: 1, alpha: 0.80)
                        : NSColor(srgbRed: 0x74 / 255, green: 0x48 / 255, blue: 0xD8 / 255, alpha: 0.75)
        let mid = core.withAlphaComponent(dark ? 0.22 : 0.16)
        let clear = core.withAlphaComponent(0)

        let image = NSImage(size: NSSize(width: width, height: height), flipped: false) { rect in
            // 纵向：顶部 1pt 极细高光线，向下轻柔羽化到透明
            if let vertical = NSGradient(colorsAndLocations:
                (clear, 0.0),
                (mid, 0.45),
                (core, 0.65),
                (core, 1.0)
            ) {
                vertical.draw(in: rect, angle: 90)
            }
            // 横向两端柔化淡出，避免硬切边
            let fadeWidth = min(rect.width * 0.12, 96)
            if fadeWidth > 1, let ctx = NSGraphicsContext.current?.cgContext {
                ctx.setBlendMode(.destinationIn)
                if let horizontal = NSGradient(colorsAndLocations:
                    (NSColor.black.withAlphaComponent(0), 0.0),
                    (NSColor.black, fadeWidth / rect.width),
                    (NSColor.black, 1.0 - fadeWidth / rect.width),
                    (NSColor.black.withAlphaComponent(0), 1.0)
                ) {
                    horizontal.draw(in: rect, angle: 0)
                }
            }
            return true
        }
        image.isTemplate = false
        return image
    }
}
