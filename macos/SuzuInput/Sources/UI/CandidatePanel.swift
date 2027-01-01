import AppKit
import os

extension CandidatePage {
    init(_ snapshot: Snapshot) {
        self.init(rows: (0..<snapshot.candidateCount).map {
            let candidate = snapshot.candidate(at: $0)
            return Row(text: candidate.text, comment: candidate.comment, label: candidate.label)
        }, highlighted: snapshot.highlighted, number: snapshot.page, last: snapshot.isLastPage)
    }
}

enum PanelPlacement {
    /// 坐标和宽高全为 0 是没给位置；只有宽高为 0 的照常用
    static func screenIndex(for anchor: NSRect, frames: [NSRect]) -> Int? {
        guard anchor.minX.isFinite, anchor.minY.isFinite, anchor.maxX.isFinite, anchor.maxY.isFinite,
              anchor.width >= 0, anchor.height >= 0, anchor != .zero else { return nil }
        let point = NSPoint(x: anchor.midX, y: anchor.midY)
        return frames.firstIndex(where: { $0.contains(point) })
            ?? frames.firstIndex(where: { $0.intersects(anchor) })
    }

    static func usable(_ visible: NSRect) -> NSRect { visible.insetBy(dx: 6, dy: 6) }

    /// solid 是连同伸出去的部件在内的范围，以候选框左下角为原点。整体避开光标，也整体留在屏幕内；左边仍是候选框对齐光标
    static func frame(size: NSSize, solid: NSRect, anchor: NSRect, visible: NSRect, scale: CGFloat) -> NSRect {
        let box = NSRect(origin: .zero, size: size)
        guard solid != box else { return frame(size: size, anchor: anchor, visible: visible, scale: scale) }
        let all = frame(size: solid.size, anchor: anchor.offsetBy(dx: solid.minX, dy: 0), visible: visible, scale: scale)
        func snap(_ v: CGFloat) -> CGFloat { (v * scale).rounded() / scale }
        return NSRect(x: snap(all.minX - solid.minX), y: snap(all.minY - solid.minY), width: size.width, height: size.height)
    }

    static func frame(size: NSSize, anchor: NSRect, visible: NSRect, scale: CGFloat) -> NSRect {
        let usable = usable(visible)
        let width = min(size.width, usable.width)
        let height = min(size.height, usable.height)
        let x = min(max(anchor.minX, usable.minX), usable.maxX - width)
        let below = anchor.minY - 4
        let above = anchor.maxY + 4
        let y = below - height >= usable.minY || below - usable.minY >= usable.maxY - above
            ? below - height : above
        let alignedX = (x * scale).rounded() / scale
        let clampedY = min(max(y, usable.minY), usable.maxY - height)
        return NSRect(x: alignedX, y: (clampedY * scale).rounded() / scale, width: width, height: height)
    }
}

/// 画在提示上的动态内容，例如听写的声波。坐标和颜色取自提示本身
@MainActor
protocol NoticeAccessory: NSView {
    func fit(_ box: CGRect, color: NSColor, scale: CGFloat)
}

/// 候选窗。内容由 CandidateSurface 画，这里只管窗口的位置、层级和点击
@MainActor
final class CandidatePanel: NSPanel {
    typealias Action = CandidateAction

    let surface: CandidateSurface
    private let clicks = PanelClickWindow()  // 只有候选框本体接收点击，挂件、阴影与场景光影处不挡下面的应用
    private var placement: (anchor: NSRect, hostLevel: Int, screen: NSScreen)?
    private var onAction: ((Action) -> Void)?
    private(set) var accessory: (any NoticeAccessory)?

    override var canBecomeKey: Bool { false }
    override var canBecomeMain: Bool { false }

    init() {
        let initial = AppearanceSettings.load()
        surface = CandidateSurface(settings: initial)
        super.init(contentRect: NSRect(x: 0, y: 0, width: 1, height: 1),
                   styleMask: [.borderless, .nonactivatingPanel], backing: .buffered, defer: true)
        isOpaque = false
        backgroundColor = .clear
        hasShadow = true
        hidesOnDeactivate = false
        isMovable = false
        isReleasedWhenClosed = false
        // 列入窗口菜单的窗口，每次出现和消失系统都会向聚焦搜索登记一次，打字时会一直刷
        isExcludedFromWindowsMenu = true
        ignoresMouseEvents = true
        collectionBehavior = [.canJoinAllSpaces, .fullScreenAuxiliary, .ignoresCycle, .transient]
        contentView = surface
        surface.blursBehind = true
        surface.allowsExtended = true
        surface.zoom = MacInputPrefs.load().windowScale
        surface.onPresent = { [weak self] in self?.place($0) }
        surface.onAction = { [weak self] in self?.onAction?($0) }
        clicks.area.action = { [weak surface] in surface?.action(at: $0) }
        clicks.area.perform = { [weak self] in self?.onAction?($0) }
        clicks.area.scroll = { [weak surface] in surface?.scroll(by: $0) }
        surface.apply(initial, decorations: .init(initial, in: AppearanceSettings.defaultUserDataDir),
                      userDataDir: AppearanceSettings.defaultUserDataDir)
    }

    func reloadAppearance(from userDataDir: URL = AppearanceSettings.defaultUserDataDir) {
        let next = AppearanceSettings.load(from: userDataDir)
        guard next != surface.settings else {
            surface.reloadScene()   // 外观没变，场景文件可能改过
            return
        }
        let skinChanged = Self.skinFields(next) != Self.skinFields(surface.settings)
        surface.apply(next, decorations: skinChanged ? .init(next, in: userDataDir) : nil, userDataDir: userDataDir)
    }

    func reloadScale() { surface.zoom = MacInputPrefs.load().windowScale }

    /// 换图时才重新读文件：背景只取第一帧，挂件读全部帧
    private static func skinFields(_ s: AppearanceSettings) -> [String] {
        guard s.decorationsEnabled else { return [] }
        return [s.backgroundImage, s.widgetImage, s.frameMode, s.frameImage,
         "\(s.frameSliceTop),\(s.frameSliceRight),\(s.frameSliceBottom),\(s.frameSliceLeft)",
         s.framePieces.sorted { $0.key < $1.key }.map { "\($0.key)=\($0.value)" }.joined(separator: ";")]
    }

    private nonisolated static let signposter = OSSignposter(
        subsystem: "izumiii.suzu.inputmethod.Suzu",
        category: "performance"
    )

    func show(page: CandidatePage?, message: String?, anchor: NSRect, hostLevel: Int, accessory next: (any NoticeAccessory)? = nil,
              onAction: @escaping (Action) -> Void) {
        let renderInterval = Self.signposter.beginInterval("panel_render")
        defer { Self.signposter.endInterval("panel_render", renderInterval) }
        let screens = NSScreen.screens
        guard let index = PanelPlacement.screenIndex(for: anchor, frames: screens.map(\.frame)) else {
            hide()
            return
        }
        let screen = screens[index]
        if placement == nil {
            surface.holdsStill = CalmMotion.holdsStill()
            surface.reloadScene()
        }
        placement = (anchor, hostLevel, screen)
        setAccessory(next)
        self.onAction = onAction
        surface.show(page: page, message: message, maxWidth: PanelPlacement.usable(screen.visibleFrame).width,
                     scale: screen.backingScaleFactor)
    }

    /// 新的一帧换上时调整窗口。有场景时是在后台画好之后才走到这里，窗口与内容同时变
    private func place(_ frame: CandidateSurface.Presented) {
        guard let placement else { return }
        let box = PanelPlacement.frame(size: frame.box, solid: frame.solid, anchor: placement.anchor, visible: placement.screen.visibleFrame,
                                       scale: placement.screen.backingScaleFactor)
        let nextLevel = NSWindow.Level(rawValue: max(NSWindow.Level.popUpMenu.rawValue, placement.hostLevel + 1))
        if level != nextLevel { level = nextLevel }
        let window = frame.canvas.offsetBy(dx: box.minX, dy: box.minY)
        let reshaped = self.frame.size != window.size
        if self.frame != window { setFrame(window, display: false) }
        let shadow = !frame.usesScene && !frame.flat && surface.settings.shadowMode == PanelShadowMode.system.rawValue
        if hasShadow != shadow { hasShadow = shadow }
        if !isVisible { orderFrontRegardless() }
        if let accessory, let look = surface.noticeLook {
            accessory.fit(look.box, color: look.color, scale: look.scale)
            accessory.isHidden = false
        }
        if surface.page == nil { clicks.orderOut(nil) } else { clicks.cover(box, level: nextLevel) }
        if shadow, reshaped || frame.canvas != CGRect(origin: .zero, size: frame.box) { invalidateShadow() }
    }

    /// 新的一帧换上之前先藏着，免得露在旧画面上
    private func setAccessory(_ next: (any NoticeAccessory)?) {
        guard accessory !== next else { return }
        accessory?.removeFromSuperview()
        accessory = next
        guard let next else { return }
        next.isHidden = true
        surface.addSubview(next)
    }

    /// 停用前端时调用，之后不再使用
    func shutdown() {
        hide()
        clicks.close()
        close()
    }

    func hide() {
        orderOut(nil)
        clicks.orderOut(nil)
        setAccessory(nil)
        placement = nil
        onAction = nil
        // A panel outlives the host session. Drop its candidate strings too.
        surface.clear()
    }
}
