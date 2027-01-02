import SwiftUI

/// 画布和外面的工具条之间共用的状态
@MainActor
@Observable
final class CanvasState {
    /// 工具栏上显示的倍数。适应窗口时倍数随画布变，不显示数字
    fileprivate(set) var label = "100%"
    /// 还没有画出第一帧
    fileprivate(set) var loading = true
    @ObservationIgnored fileprivate weak var view: StudioCanvasView?

    func fit() { view?.changeView { $0.fit() } }
    func setZoom(_ z: Double) { view?.changeView { $0.setZoom(z) } }
}

/// 绘境画布：中间是与候选窗同一套绘制画出的候选框，点哪个元素就选中哪个，挂件和场景部件可以直接拖。
/// 同一处再点一次选中下面一层；点空白处或按 Esc 取消选中。灯光没有形状，选中场景或它的部件时显示标记。
/// 鼠标滚轮和捏合缩放；拖动空白处或双指滑动平移
struct StudioCanvas: NSViewRepresentable {
    let store: SettingsStore
    let studio: SceneStudio
    let state: CanvasState
    let dark: Bool
    let showGuides: Bool
    let pinLights: Bool
    // 列在这里的变了才会更新
    let appearance: AppearanceSettings
    let draft: Data?
    let selected: CanvasTarget
    let highlighted: Int
    let states: [Bool]
    let hold: StateHold?

    func makeNSView(context: Context) -> StudioCanvasView {
        let v = StudioCanvasView(store: store, studio: studio, state: state)
        state.view = v
        studio.playAction = { [weak v] in v?.play($0) }
        return v
    }

    func updateNSView(_ v: StudioCanvasView, context: Context) {
        v.accent = SyzygyTheme.accentNSColor
        v.showGuides = showGuides
        v.pinLights = pinLights
        v.update(appearance: appearance, draft: draft, dark: dark, highlighted: highlighted,
                 decorations: .init(background: store.skinBackground, widget: store.skinWidget, frame: store.skinFrame))
        v.hold(hold)
    }

    static func dismantleNSView(_ v: StudioCanvasView, coordinator: ()) { v.surface.clear() }
}

@MainActor
final class StudioCanvasView: NSView {
    private let store: SettingsStore
    private let studio: SceneStudio
    private let state: CanvasState
    private let grid = Grid()
    private let holder: SurfaceHolder
    private let marks = Marks()
    var accent: NSColor {
        get { marks.accent }
        set { if marks.accent != newValue { marks.accent = newValue; marks.needsDisplay = true } }
    }
    var showGuides = true { didSet { if showGuides != oldValue { drawMarks() } } }
    var pinLights = false { didSet { if pinLights != oldValue { drawMarks() } } }
    var surface: CandidateSurface { holder.surface }

    private var viewport = CanvasViewport()
    private var presented: CandidateSurface.Presented?
    private var origin = CGPoint.zero            // 候选框左上角在画布上的位置，y 向下
    private var regions: [CanvasRegion] = []     // 引擎给的原样
    private var shown: [CanvasRegion] = []       // 画布外的灯光标记挪到边上之后的
    private var hover: (target: CanvasTarget, state: Bool?)?
    private var applied: (appearance: AppearanceSettings, draft: Data?, decorations: CandidateSurface.Decorations)?
    private var previewHighlighted = 0

    private static let sampleRows: [(String, String?)] = [("输入法", "◇"), ("输入", nil), ("宿儒", nil), ("酥乳", "sū rǔ"), ("苏茹", nil)]

    init(store: SettingsStore, studio: SceneStudio, state: CanvasState) {
        self.store = store
        self.studio = studio
        self.state = state
        holder = SurfaceHolder(settings: store.appearance)
        super.init(frame: .zero)
        wantsLayer = true
        layer?.masksToBounds = true
        for v in [grid, holder, marks] { addSubview(v) }
        marks.owner = self
        surface.onPresent = { [weak self] in self?.present($0) }
        surface.allowsExtended = true
        surface.favorsSmoothness = true
        surface.onExtendedChange = { [weak self] on in DispatchQueue.main.async { self?.studio.showsHDR = on } }
        surface.onSceneChange = { [weak self] r in
            let failed = r.failed && r.theme == nil
            // 正在更新视图时不能改被观察的状态
            DispatchQueue.main.async { if let s = self?.studio, s.sceneFailed != failed { s.sceneFailed = failed } }
        }
        setAccessibilityElement(true)
        setAccessibilityRole(.group)
        setAccessibilityLabel(String(localized: "候选框画布"))
    }

    required init?(coder: NSCoder) { nil }
    override var isFlipped: Bool { false }

    func update(appearance: AppearanceSettings, draft: Data?, dark: Bool, highlighted: Int, decorations: CandidateSurface.Decorations) {
        grid.dark = dark
        let draft = live?.doc.data ?? draft     // 拖到一半的还没告诉外面
        let same = applied.map {
            $0.appearance == appearance && $0.decorations.background === decorations.background
                && $0.decorations.widget?.frames.first === decorations.widget?.frames.first
                && $0.decorations.frame.mapValues(ObjectIdentifier.init) == decorations.frame.mapValues(ObjectIdentifier.init)
        } ?? false
        let switched = highlighted != previewHighlighted
        previewHighlighted = highlighted
        if same, draft != applied?.draft, draft != nil, applied?.draft != nil {
            show(draft)
            if switched { redraw() }
        } else if !same || draft != applied?.draft {
            applied = (appearance, draft, decorations)
            surface.apply(appearance, decorations: decorations, userDataDir: store.userDataDir, draft: draft)
            redraw()
        } else if switched {
            redraw()
        }
        drawMarks()
    }

    /// 只改了场景时用，不按旧的先画一遍
    private func show(_ draft: Data?) {
        applied?.draft = draft
        surface.edit(draft)
    }

    private var held: StateHold?
    /// 让正在编辑的部件停在某个状态，nil 即放开
    func hold(_ next: StateHold?) {
        guard next != held else { return }
        held = next
        let h = next ?? StateHold(part: .init(kind: .model, index: 0), state: -1)
        surface.holdState(kind: h.part.kind.holdKind, index: Int32(h.part.index), state: Int32(h.state))
        redraw()
    }

    /// 试看部件的动作
    func play(_ event: Int32) {
        surface.playAction(event)
        redraw()
    }

    private var drawnScale = 1.0
    private var redrawing = false

    /// 缩放倍数换了档，就按新的大小重新出图。等这一轮摆放完再画
    private func sharpen() {
        guard viewport.renderScale != drawnScale, !redrawing else { return }
        redrawing = true
        DispatchQueue.main.async { [weak self] in
            guard let self else { return }
            redrawing = false
            if viewport.renderScale != drawnScale { redraw() }
        }
    }

    /// 按当前缩放倍数出图
    private func redraw() {
        drawnScale = viewport.renderScale
        let scale = (window?.backingScaleFactor ?? 2) * drawnScale
        let page = SurfaceHolder.sample(Self.sampleRows, highlighted: previewHighlighted)
        surface.show(page: page, message: nil, maxWidth: 4000, scale: scale)
    }

    override func viewDidChangeBackingProperties() {
        super.viewDidChangeBackingProperties()
        if applied != nil { redraw() }
    }

    override func layout() {
        super.layout()
        for v in [grid, holder, marks] { v.frame = bounds }
        arrange()
    }

    func changeView(_ change: (inout CanvasViewport) -> Void) {
        change(&viewport)
        arrange()                                              // 先用手头的图拉伸，跟得上手，再按新的大小重新出图
    }

    // MARK: 摆放

    private func present(_ p: CandidateSurface.Presented) {
        presented = p
        let box = p.box, a = store.appearance, d = surface.decorations
        let k = 1 / (surface.layoutResult?.scale ?? 1)
        func down(_ r: CGRect) -> CGRect { CGRect(x: r.minX, y: box.height - r.maxY, width: r.width, height: r.height) }
        let boxRect = CGRect(origin: .zero, size: box), style = SkinFrame.Style(a)
        let parts: [CanvasPart] = surface.sceneParts().compactMap { q in
            guard let kind = ScenePartKind(rawValue: q.kind) else { return nil }
            let id = ScenePartID(kind: kind, index: Int(q.index))
            return CanvasPart(id: id, behind: q.behind != 0, center: CGPoint(x: CGFloat(q.x) * k, y: CGFloat(q.y) * k),
                              half: CGSize(width: CGFloat(q.half_w) * k, height: CGFloat(q.half_h) * k), tilt: Double(q.tilt),
                              stroke: Double(q.stroke) * k, sparse: studio.isSparse(id), anchor: surface.scaled(q.anchor))
        }
        // 场景里没有卡片时，点候选的空白处仍然算点到背景
        let native = surface.hitRegions().compactMap { r in CanvasTarget(native: r.kind).map { CanvasRegion(target: $0, rect: r.rect) } }
            .filter { $0.target != .card || studio.hasBoard(.item) }
        regions = CanvasHit.compose(
            native: native + studio.frameBars(in: box).map { CanvasRegion(target: .base, rect: $0) },
            box: box, background: d.background != nil && !p.usesScene,
            frames: d.frame.map { down(style.rect($0.key, image: $0.value, box: boxRect)) },
            widget: d.widget.map { down(SkinImages.widgetFrame(box: boxRect, size: SkinImages.widgetSize($0, height: a.widgetSize),
                                                               anchor: a.widgetAnchor, x: a.widgetX, y: a.widgetY)) },
            parts: parts)
        arrange()
        if state.loading { DispatchQueue.main.async { [state] in state.loading = false } }
    }

    private func arrange() {
        guard let presented, bounds.width > 0, bounds.height > 0 else { return }
        let box = presented.box, c = presented.solid
        if let drag {
            origin = drag.pin   // 拖动部件时候选框不动，免得画面随外扩边距来回跳
        } else {
            origin = viewport.place(in: bounds.size, box: box, solid: CGRect(x: c.minX, y: box.height - c.maxY, width: c.width, height: c.height),
                                    backing: Double(window?.backingScaleFactor ?? 2))
            sharpen()
        }
        holder.place(origin: origin, zoom: viewport.zoom, frame: presented)
        surface.visible = CGRect(x: -origin.x / viewport.zoom, y: -origin.y / viewport.zoom, width: bounds.width / viewport.zoom, height: bounds.height / viewport.zoom)
        grid.shift = viewport.offset
        shown = regions.map { $0.target.isLight ? keepVisible($0) : $0 }
        drawMarks()
        publish()
    }

    /// 灯光标记的大小不随缩放变。灯常常在画布外面，标记停在最近的边上，仍然点得到
    private func keepVisible(_ r: CanvasRegion) -> CanvasRegion {
        guard let part = r.part else { return r }
        let size = CanvasHit.lightRadius * 2
        func fit(_ at: Double, _ room: Double) -> Double { (at - size / 2).clamped(to: 4...max(4, room - 4 - size)) }
        var out = r
        let x = fit(origin.x + part.center.x * viewport.zoom, bounds.width), y = fit(origin.y + part.center.y * viewport.zoom, bounds.height)
        out.rect = CGRect(x: (x - origin.x) / viewport.zoom, y: (y - origin.y) / viewport.zoom, width: size / viewport.zoom, height: size / viewport.zoom)
        return out
    }

    private func toStage(_ r: CGRect) -> CGRect {
        let z = viewport.zoom
        return CGRect(x: origin.x + r.minX * z, y: origin.y + r.minY * z, width: r.width * z, height: r.height * z)
    }

    private func drawMarks() {
        marks.items = []
        if lightsVisible {
            for r in shown where r.target.isLight {
                marks.items.append(.init(rect: toStage(r.rect), kind: .light(AppearanceSettings.nsColor(hex: studio.partColor(r.part!.id), fallback: .white))))
            }
        }
        guard showGuides else {
            marks.needsDisplay = true
            return
        }
        // 只框正在调的那种状态
        func outline(_ target: CanvasTarget, _ state: Bool?, strong: Bool) {
            for r in shown where r.target == target && (r.state == nil || state == nil || r.state == state) {
                let tilt = r.part.map { $0.id.kind == .ring ? $0.tilt : 0 } ?? 0
                if strong, let part = r.part, part.id.kind != .light {
                    let stageRect = toStage(r.rect)
                    let anchorCenter = toStage(CGRect(x: part.anchor.midX, y: part.anchor.midY, width: 0, height: 0)).origin
                    marks.items.append(.init(rect: stageRect, kind: .gizmo(anchor: anchorCenter, tilt: tilt)))
                } else {
                    marks.items.append(.init(rect: toStage(r.rect), kind: .corners(strong: strong, pad: Self.markPad(target), tilt: tilt)))
                }
            }
        }
        let now = studio.nodeState
        if let hover, hover.target != studio.selected || (hover.state != nil && hover.state != now) { outline(hover.target, hover.state, strong: false) }
        outline(studio.selected, now, strong: true)
        marks.needsDisplay = true
    }

    /// 四角的取景框离元素多远。容器自己有描边和投影，留得宽一些
    private static func markPad(_ target: CanvasTarget) -> Double {
        switch target {
        case .panel, .background: 7
        case .highlight, .card: 4
        default: 3
        }
    }

    private func publish() {
        let label = "\(Int((viewport.zoom * 100).rounded()))%"
        DispatchQueue.main.async { [state] in if state.label != label { state.label = label } }
    }

    // MARK: 点选和拖动

    private struct Drag {
        var target: CanvasTarget
        var region: CanvasRegion
        var grab: CGPoint            // 按下处相对挂件左上角、部件中心
        var pin: CGPoint
        var box: CGSize
        var click: CanvasTarget?     // 按下后没有拖动，松开时改选这个
    }
    private var drag: Drag?
    /// 拖动中的场景和它是从哪一份改起的。图层列表和属性栏跟着变一次要几十毫秒，只先画在画布上，停手或松开才交出去
    private var live: (doc: SceneDocument, from: String)?
    private var handOver: DispatchWorkItem?
    private static let handOverAfter = 0.12
    private static let snap = 3.0                // 离正中几个屏幕点以内吸附
    private var pan: CGPoint?
    private var pressedAt = CGPoint(x: -100, y: -100)
    private var pressedTime = 0.0
    private var moved = false
    private static let againWithin = 1.5         // 隔这么久以内在同一处再点，才算往下选一层

    private var lightsVisible: Bool { pinLights || studio.selected == .scene || studio.selected.part != nil }

    private func toCanvas(_ p: CGPoint) -> CGPoint { CGPoint(x: (p.x - origin.x) / viewport.zoom, y: (p.y - origin.y) / viewport.zoom) }

    private func hits(at p: CGPoint, exact: Bool = true) -> [CanvasTarget] {
        let q = toCanvas(p)
        var out = CanvasHit.at(shown, q, slop: 3 / viewport.zoom, lights: lightsVisible)
        // 点到部件时，再往下一层是整个场景；候选框以外的投影也算场景
        if out.contains(where: { $0.part != nil }) || (out.isEmpty && exact && studio.sceneActive && surface.scenePainted(at: q)) { out.append(.scene) }
        return out.isEmpty ? [.nothing] : out
    }

    private func canDrag(_ t: CanvasTarget) -> Bool {
        t.offsetKeys != nil ? !store.themeBusy : t == .widget ? !store.skinBusy && !store.themeBusy : t.part != nil && studio.editable
    }

    private func beginDrag(_ target: CanvasTarget, at p: CGPoint, click: CanvasTarget?) {
        guard let presented, let r = shown.last(where: { $0.target == target }) else { return }
        let q = toCanvas(p)
        var base = r.part?.center ?? r.rect.origin   // 灯光标记可能被挪到边上，仍按灯的真实位置算，拖起来不会跳
        // 文字按拖动的距离移动：每个候选都有一份，按下的是哪一份都一样
        if let k = target.offsetKeys { base = CGPoint(x: store.appearance[keyPath: k.x] ?? 0, y: -(store.appearance[keyPath: k.y] ?? 0)) }
        drag = Drag(target: target, region: r, grab: CGPoint(x: q.x - base.x, y: q.y - base.y), pin: origin, box: presented.box, click: click)
    }

    /// 点的是哪个候选里的，就看哪个状态
    private func choose(_ target: CanvasTarget, at p: CGPoint) {
        studio.select(target)
        if let on = CanvasHit.state(shown, toCanvas(p), of: target, slop: 3 / viewport.zoom) { studio.nodeState = on }
    }

    fileprivate func press(at p: CGPoint, time: TimeInterval) {
        guard presented != nil, drag == nil, pan == nil else { return }
        window?.makeFirstResponder(marks)            // 从名称框里出来，Delete 等快捷键才会作用在选中的部件上
        let all = hits(at: p)
        let again = abs(p.x - pressedAt.x) < 4 && abs(p.y - pressedAt.y) < 4 && time - pressedTime < Self.againWithin
        (pressedAt, pressedTime, moved) = (p, time, false)
        let next = CanvasHit.pick(all, current: studio.selected, again: again)
        if canDrag(studio.selected), all.contains(studio.selected) {
            // 已选中的优先拖，即使上面盖着别的；没有拖动就当作点选，松开时再换
            return beginDrag(studio.selected, at: p, click: next)
        }
        choose(next, at: p)
        drawMarks()
        // 垫在后面的光晕比候选框还大，文字占满了候选框：第一下只选中，免得想平移画布却拖走了它
        if !again, canDrag(next), next.offsetKeys == nil, !shown.contains(where: { $0.target == next && $0.part?.behind == true && $0.part?.id.kind == .halo }) {
            beginDrag(next, at: p, click: nil)
        } else {
            pan = p                                  // 拖不动的地方，拖动就是平移画布
        }
    }

    fileprivate func move(to p: CGPoint) {
        if !moved, abs(p.x - pressedAt.x) < 4, abs(p.y - pressedAt.y) < 4 { return }   // 手抖不算拖
        moved = true
        pressedAt = CGPoint(x: -100, y: -100)
        if let from = pan {
            pan = p
            changeView { $0.pan(dx: p.x - from.x, dy: p.y - from.y) }
            return
        }
        guard var d = drag else { return }
        d.click = nil
        drag = d
        let q = toCanvas(p), x = q.x - d.grab.x, y = q.y - d.grab.y
        if let part = d.region.part {
            movePart(part, to: CGPoint(x: x - part.anchor.minX, y: y - part.anchor.minY))
        } else if let k = d.target.offsetKeys {
            let range = AppearanceSettings.textOffsetRange   // 标记的上下平移范围小一些，由 badgeShiftY 收好
            store.updateAppearance {
                $0[keyPath: k.x] = ((x * 2).rounded() / 2).clamped(to: range)
                $0[keyPath: k.y] = ((-y * 2).rounded() / 2).clamped(to: range)
            }
        } else {
            // 按挂件中心落在候选框的哪一段，自动贴左端、中点或右端
            let snap = SkinImages.snapWidget(minX: x, width: d.region.rect.width, boxWidth: d.box.width)
            store.updateAppearance {
                $0.widgetAnchor = snap.anchor
                $0.widgetX = snap.x.clamped(to: AppearanceSettings.widgetXRange).rounded()
                $0.widgetY = (-(y + d.region.rect.height)).clamped(to: AppearanceSettings.widgetYRange).rounded()
            }
        }
    }

    private func movePart(_ part: CanvasPart, to at: CGPoint) {
        let snap = min(Self.snap, Self.snap / viewport.zoom)
        // 自带的场景一改就另存一份，第一下直接交出去
        guard studio.editable, let scene = studio.scene, scene.owner != .original else {
            return studio.movePart(part.id, to: at, in: part.anchor.size, snap: snap)
        }
        if live?.from != scene.text { live = (scene, scene.text) }
        studio.movePart(part.id, in: &live!.doc, to: at, part.anchor.size, snap: snap)
        if let data = live?.doc.data, data != applied?.draft { show(data) }
        handOver?.cancel()
        let item = DispatchWorkItem { [weak self] in self?.commitLive() }
        handOver = item
        DispatchQueue.main.asyncAfter(deadline: .now() + Self.handOverAfter, execute: item)
    }

    private func commitLive() {
        handOver?.cancel()
        handOver = nil
        guard let live else { return }
        self.live = nil
        if studio.scene?.text == live.from { studio.edit { $0 = live.doc } }
    }

    fileprivate func release() {
        commitLive()
        let click = drag?.click
        drag = nil
        pan = nil
        if let click { choose(click, at: pressedAt) }
        arrange()
    }

    /// 右键先选中点到的元素，再给出它的菜单；点在已选中的元素上就不换
    fileprivate func menu(at p: CGPoint) -> NSMenu? {
        guard presented != nil, drag == nil, pan == nil else { return nil }
        window?.makeFirstResponder(marks)
        let all = hits(at: p)
        choose(all.contains(studio.selected) ? studio.selected : CanvasHit.pick(all, current: studio.selected, again: false), at: p)
        drawMarks()
        let actions = studio.layerActions(studio.selected)
        guard !actions.isEmpty else { return nil }
        let menu = NSMenu()
        menu.autoenablesItems = false
        for a in actions {
            if a.section { menu.addItem(.separator()) }
            menu.addItem(ActionItem(a))
        }
        return menu
    }

    private final class ActionItem: NSMenuItem {
        private let run: @MainActor () -> Void

        init(_ a: LayerAction) {
            run = a.run
            super.init(title: a.title, action: #selector(choose), keyEquivalent: a.key)
            if a.destructive { keyEquivalentModifierMask = [] }
            isEnabled = a.enabled
            image = NSImage(systemSymbolName: a.symbol, accessibilityDescription: nil)
            target = self
        }

        required init(coder: NSCoder) { fatalError() }
        @objc private func choose() {
            let run = run
            MainActor.assumeIsolated { run() }
        }
    }

    fileprivate func setHover(_ p: CGPoint?) {
        let next = p.map { hits(at: $0, exact: false)[0] }
        (next == nil || next == .nothing ? NSCursor.arrow : next.map(canDrag) == true ? .openHand : .pointingHand).set()
        let state = next.flatMap { t in p.flatMap { CanvasHit.state(shown, toCanvas($0), of: t, slop: 3 / viewport.zoom) } }
        guard next != hover?.target || state != hover?.state else { return }
        hover = next.map { ($0, state) }
        drawMarks()
    }

    fileprivate func scroll(_ e: NSEvent, at p: CGPoint) {
        guard drag == nil, pan == nil else { return }
        pressedAt = CGPoint(x: -100, y: -100)
        if e.hasPreciseScrollingDeltas, !e.modifierFlags.contains(.command) {
            changeView { $0.pan(dx: e.scrollingDeltaX, dy: e.scrollingDeltaY) }
        } else {
            let steps = e.hasPreciseScrollingDeltas ? e.scrollingDeltaY / 40 : e.scrollingDeltaY.clamped(to: -3...3)
            zoom(by: pow(1.15, steps), at: p)
        }
    }

    fileprivate func zoom(by k: Double, at p: CGPoint) {
        changeView { $0.zoom(by: k, at: CGPoint(x: p.x - bounds.width / 2, y: p.y - bounds.height / 2)) }
    }

    fileprivate func duplicate() -> Bool { studio.part != nil ? { studio.duplicatePart(); return true }() : false }
    fileprivate func delete() -> Bool { studio.part != nil ? { studio.deletePart(); return true }() : false }
    fileprivate func history(undo: Bool) { undo ? studio.undo() : studio.redo() }
    fileprivate func canStep(undo: Bool) -> Bool { undo ? studio.canUndo : studio.canRedo }

    // MARK: 子视图

    /// 点阵底纹，跟着平移，看得出画布在动
    private final class Grid: NSView {
        var dark = false { didSet { if dark != oldValue { needsDisplay = true } } }
        var shift = CGPoint.zero { didSet { if shift != oldValue { needsDisplay = true } } }
        override var isFlipped: Bool { true }
        override func hitTest(_ point: NSPoint) -> NSView? { nil }

        override func draw(_ dirty: NSRect) {
            let step = 28.0
            (dark ? NSColor.white.withAlphaComponent(0.12) : NSColor.black.withAlphaComponent(0.11)).setFill()
            func start(_ s: CGFloat) -> CGFloat { s.truncatingRemainder(dividingBy: step) - step / 2 }
            for y in stride(from: start(shift.y), to: bounds.height + step, by: step) {
                for x in stride(from: start(shift.x), to: bounds.width + step, by: step) {
                    NSBezierPath(ovalIn: NSRect(x: x - 1, y: y - 1, width: 2, height: 2)).fill()
                }
            }
        }
    }

    /// 最上面一层：画选中框和灯光标记，接收鼠标和快捷键
    private final class Marks: NSView {
        struct Item {
            /// corners：只在外侧四角画取景框；gizmo：选中场景实体时画引擎风格 XY 轴与锚点连线
            enum Kind { case corners(strong: Bool, pad: Double, tilt: Double), gizmo(anchor: CGPoint, tilt: Double), light(NSColor) }
            var rect: CGRect
            var kind: Kind
        }
        weak var owner: StudioCanvasView?
        var accent = NSColor.controlAccentColor
        var items: [Item] = []

        override var isFlipped: Bool { true }
        override var acceptsFirstResponder: Bool { true }
        override func acceptsFirstMouse(for event: NSEvent?) -> Bool { false }

        private func point(_ e: NSEvent) -> CGPoint { convert(e.locationInWindow, from: nil) }

        override func updateTrackingAreas() {
            super.updateTrackingAreas()
            trackingAreas.forEach(removeTrackingArea)
            addTrackingArea(NSTrackingArea(rect: .zero, options: [.mouseMoved, .mouseEnteredAndExited, .activeInKeyWindow, .inVisibleRect], owner: self))
        }

        override func mouseMoved(with e: NSEvent) { owner?.setHover(point(e)) }
        override func mouseExited(with e: NSEvent) { owner?.setHover(nil) }
        override func mouseDown(with e: NSEvent) { owner?.press(at: point(e), time: e.timestamp) }
        override func mouseDragged(with e: NSEvent) { owner?.move(to: point(e)) }
        override func mouseUp(with e: NSEvent) { owner?.release() }
        override func menu(for e: NSEvent) -> NSMenu? { owner?.menu(at: point(e)) }
        override func scrollWheel(with e: NSEvent) { owner?.scroll(e, at: point(e)) }
        override func magnify(with e: NSEvent) { owner?.zoom(by: 1 + e.magnification, at: point(e)) }
        override func smartMagnify(with e: NSEvent) { owner?.changeView { $0.fit() } }

        override func keyDown(with e: NSEvent) {
            if e.keyCode == 51 || e.keyCode == 117, owner?.delete() == true { return }
            if e.keyCode == 53, let owner, owner.studio.selected != .nothing { return owner.studio.select(.nothing) }   // Esc
            super.keyDown(with: e)
        }

        /// 正在输入框里打字时，把快捷键留给输入框自己
        override func performKeyEquivalent(with e: NSEvent) -> Bool {
            guard let owner, !(window?.firstResponder is NSText) else { return false }
            let flags = e.modifierFlags.intersection([.command, .shift, .option, .control])
            guard flags == .command || flags == [.command, .shift] else { return false }
            let shift = flags.contains(.shift)
            switch e.charactersIgnoringModifiers?.lowercased() {
            case "z": owner.history(undo: !shift)
            case "y" where !shift: owner.history(undo: false)
            case "d" where !shift: return owner.duplicate()
            case "0" where !shift: owner.changeView { $0.fit() }
            case "=", "+": owner.zoom(by: 1.25, at: CGPoint(x: bounds.midX, y: bounds.midY))
            case "-" where !shift: owner.zoom(by: 0.8, at: CGPoint(x: bounds.midX, y: bounds.midY))
            case "\u{7F}" where !shift: return owner.delete()
            default: return false
            }
            return true
        }

        @objc func undo(_ sender: Any?) { owner?.history(undo: true) }
        @objc func redo(_ sender: Any?) { owner?.history(undo: false) }
        @objc func validateMenuItem(_ item: NSMenuItem) -> Bool {
            switch item.action {
            case #selector(undo(_:)): owner?.canStep(undo: true) ?? false
            case #selector(redo(_:)): owner?.canStep(undo: false) ?? false
            default: true
            }
        }

        override func draw(_ dirty: NSRect) {
            func stroke(_ path: NSBezierPath, _ color: NSColor, _ width: CGFloat) { color.setStroke(); path.lineWidth = width; path.stroke() }
            // 主题可能和主题色撞色：线提亮，外面垫一圈深色，什么底色上都分得出来
            let bright = accent.blended(withFraction: 0.55, of: .white) ?? .white
            func outlined(_ path: NSBezierPath, _ color: NSColor, _ width: CGFloat) {
                stroke(path, .black.withAlphaComponent(0.62 * color.alphaComponent), width + 2)
                stroke(path, color, width)
            }
            for item in items {
                switch item.kind {
                case .light(let color):
                    let path = NSBezierPath(ovalIn: item.rect.insetBy(dx: 1, dy: 1))
                    color.setFill()
                    path.fill()
                    stroke(path, .black.withAlphaComponent(0.55), 1.5)
                    let config = NSImage.SymbolConfiguration(pointSize: 11, weight: .semibold).applying(.init(paletteColors: [.black.withAlphaComponent(0.7)]))
                    if let bulb = NSImage(systemSymbolName: "lightbulb.fill", accessibilityDescription: nil)?.withSymbolConfiguration(config) {
                        bulb.draw(in: NSRect(x: item.rect.midX - bulb.size.width / 2, y: item.rect.midY - bulb.size.height / 2,
                                             width: bulb.size.width, height: bulb.size.height), from: .zero, operation: .sourceOver, fraction: 1,
                                  respectFlipped: true, hints: nil)
                    }
                case .gizmo(let anchor, let tilt):
                    let c = CGPoint(x: item.rect.midX, y: item.rect.midY)
                    // 锚点虚线
                    let tether = NSBezierPath()
                    tether.move(to: anchor)
                    tether.line(to: c)
                    tether.setLineDash([5, 4], count: 2, phase: 0)
                    outlined(tether, bright.withAlphaComponent(0.8), 1.3)
                    let anchorDot = NSBezierPath(ovalIn: NSRect(x: anchor.x - 3, y: anchor.y - 3, width: 6, height: 6))
                    outlined(anchorDot, bright.withAlphaComponent(0.95), 1.5)
                    // 外围虚线环
                    let radius = max(18, min(max(item.rect.width, item.rect.height) * 0.52, 54))
                    let ring = NSBezierPath(ovalIn: NSRect(x: c.x - radius, y: c.y - radius, width: radius * 2, height: radius * 2))
                    ring.setLineDash([5, 4], count: 2, phase: 0)
                    outlined(ring, bright.withAlphaComponent(0.9), 1.5)
                    // 红 X / 绿 Y 坐标轴
                    let axisLen = min(max(radius + 10, 32), 48)
                    let xCol = NSColor(srgbRed: 0.94, green: 0.42, blue: 0.42, alpha: 0.92)
                    let yCol = NSColor(srgbRed: 0.34, green: 0.76, blue: 0.44, alpha: 0.92)
                    let xAxis = NSBezierPath()
                    xAxis.move(to: c); xAxis.line(to: NSPoint(x: c.x + axisLen, y: c.y))
                    outlined(xAxis, xCol, 2)
                    let xHead = NSBezierPath()
                    xHead.move(to: NSPoint(x: c.x + axisLen + 4, y: c.y))
                    xHead.line(to: NSPoint(x: c.x + axisLen - 3, y: c.y - 3.5))
                    xHead.line(to: NSPoint(x: c.x + axisLen - 3, y: c.y + 3.5))
                    xHead.close(); xCol.setFill(); xHead.fill()
                    let yAxis = NSBezierPath()
                    yAxis.move(to: c); yAxis.line(to: NSPoint(x: c.x, y: c.y - axisLen))
                    outlined(yAxis, yCol, 2)
                    let yHead = NSBezierPath()
                    yHead.move(to: NSPoint(x: c.x, y: c.y - axisLen - 4))
                    yHead.line(to: NSPoint(x: c.x - 3.5, y: c.y - axisLen + 3))
                    yHead.line(to: NSPoint(x: c.x + 3.5, y: c.y - axisLen + 3))
                    yHead.close(); yCol.setFill(); yHead.fill()
                    // 中心轴点
                    let pivot = NSBezierPath(roundedRect: NSRect(x: c.x - 3.5, y: c.y - 3.5, width: 7, height: 7), xRadius: 1.5, yRadius: 1.5)
                    NSColor.black.withAlphaComponent(0.7).setFill(); pivot.fill()
                    stroke(pivot, .white.withAlphaComponent(0.92), 1.1)
                    _ = tilt
                case .corners(let strong, let pad, let tilt):
                    let r = item.rect.insetBy(dx: -pad, dy: -pad)
                    let side = min(r.width, r.height)
                    let arm = min(max(side * 0.26, 8), 15, side * 0.36)   // 元素很小时也留出缺口，不连成一圈
                    let path = NSBezierPath()
                    path.lineCapStyle = .round
                    path.lineJoinStyle = .round
                    for (x, dx) in [(r.minX, arm), (r.maxX, -arm)] {
                        for (y, dy) in [(r.minY, arm), (r.maxY, -arm)] {
                            path.move(to: NSPoint(x: x, y: y + dy))
                            path.line(to: NSPoint(x: x, y: y))
                            path.line(to: NSPoint(x: x + dx, y: y))
                        }
                    }
                    if tilt != 0 {
                        var turn = AffineTransform(translationByX: r.midX, byY: r.midY)
                        turn.rotate(byRadians: tilt)
                        turn.translate(x: -r.midX, y: -r.midY)
                        path.transform(using: turn)
                    }
                    outlined(path, bright.withAlphaComponent(strong ? 1 : 0.78), strong ? 2.2 : 1.6)
                }
            }
        }
    }
}
