import AppKit
import QuartzCore

/// 画出来的候选框：底板、背景图、选中框、文字、描边、图片边框、挂件和场景。候选窗、设置预览和画廊共用。
/// 没有场景时当场画完；有场景时在后台画，画好才换上，onPresent 在换上的同一时刻调用
@MainActor
final class CandidateSurface: NSView {
    struct Decorations {
        var background: CGImage?
        var widget: SkinAnimation?
        var frame: SkinFrame.Pieces = [:]

        init(background: CGImage? = nil, widget: SkinAnimation? = nil, frame: SkinFrame.Pieces = [:]) {
            self.background = background; self.widget = widget; self.frame = frame
        }

        init(_ s: AppearanceSettings, in dir: URL) { (background, widget, frame) = SkinImages.decorations(s, in: dir) }
    }

    /// 换上了新的一帧。box 是候选框大小；canvas 是全部内容（阴影、挂件、场景光影）的范围，原点在候选框左下角、y 向上
    struct Presented {
        let box: CGSize
        let canvas: CGRect
        let usesScene: Bool
        var flat = false       // 极简模板没有阴影
        let solid: CGRect      // 不该压住光标的范围，以候选框左下角为原点
    }

    var onPresent: ((Presented) -> Void)?
    /// 场景读好或读坏
    var onSceneChange: ((SceneSource.Result) -> Void)?
    /// 场景会动时是否持续重画。不重画的用完就释放场景画布，画廊里同时有很多张
    var animates = true { didSet { updateTimer() } }
    /// 停下所有动画，只显示静止画面（见 CalmMotion）
    var holdsStill = false {
        didSet {
            guard holdsStill != oldValue else { return }
            applyChrome()
            updateTimer()
            if page != nil || message != nil { refresh() }
        }
    }
    var isAnimating: Bool { timer != nil }
    /// 场景想要时，在底板后面垫一层系统的背景模糊。只有直接浮在别的窗口上的候选窗用得上
    var blursBehind = false
    /// 绘境的画布用：图放得很大，几个线程一起画；这里没有人等着选字，画得慢时也不放慢动画
    var favorsSmoothness = false
    /// 画布放大后露在外面的一块（pt，y 向下，原点同候选框）。动画的下一帧只重画这里，为空时画整张
    var visible: CGRect?
    /// 高光可以比白色更亮，候选窗和画布用。缩略图保持普通范围
    var allowsExtended = false
    /// 屏幕正在以扩展范围显示这一帧
    private(set) var showsExtended = false { didSet { if showsExtended != oldValue { onExtendedChange?(showsExtended) } } }
    var onExtendedChange: ((Bool) -> Void)?
    private lazy var headroom = SceneHeadroom(view: self, layer: sceneLayer)
    /// 设置里的预览会缩放显示，放大时平滑过渡
    var smoothScaling = false {
        didSet { for l in [sceneLayer, content] { l.magnificationFilter = smoothScaling ? .linear : .nearest } }
    }

    private(set) var settings: AppearanceSettings
    private(set) var decorations = Decorations()
    private(set) var sceneResult = SceneSource.Result(theme: nil, failed: false, reason: nil)
    private(set) var layoutResult: CandidateLayout?
    private(set) var page: CandidatePage?
    private(set) var presentedCanvas: CGRect = .zero
    private var typesetter: CandidateTypesetter?
    private var message: String?
    private var hostWidth: CGFloat = 0
    private var backing: CGFloat = 2
    /// 整体放大的倍数。里面仍按主题原来的尺寸摆放，出图时乘上它，最后由图层变换放大，所以不会发虚
    var zoom: CGFloat = 1 {
        didSet {
            guard zoom != oldValue else { return }
            typesetter?.zoom = zoom
            if page != nil || message != nil { refresh() }
        }
    }
    private var maxWidth: CGFloat { hostWidth / zoom }
    private var scale: CGFloat { backing * zoom }
    private var scrollX: CGFloat = 0

    private var userDataDir = AppearanceSettings.defaultUserDataDir
    private var draft: Data?
    private let source = SceneSource()
    private let renderer = SceneRenderer()
    private let epoch = CACurrentMediaTime()
    private var generation: UInt64 = 0
    private var busy = false
    private var pending: Job?
    private var timer: Timer?
    private var nextTick: CFTimeInterval = 0     // 动画的下一帧不早于这时

    private let glass = NSVisualEffectView()
    private var glassCorners: BoxCorners?
    private let sceneLayer = CALayer()
    private let shadowLayer = CALayer()
    private let body = CALayer()             // 候选框本体。底色画在子图层上，由它统一裁一次圆角：
    private let base = CAGradientLayer()     // 底色直接画在 body 上时，与背景图各自的半透明圆角边缘叠加，角上会透出一圈底色
    private let art = CALayer()
    private let sheen = CAGradientLayer()    // 玻璃高光：上半截的反光和一圈内描边
    private let sheenShade = CAGradientLayer()   // 浅色底上看不出白光，往下逐渐压暗来衬出反光
    private let sheenEdge = CAShapeLayer()
    private let bodyMask = CAShapeLayer()    // 四个角不一样时用它裁
    private let highlightShadow = CALayer()
    private let content = CALayer()
    private let highlightBorder = CAShapeLayer()
    private let border = CAShapeLayer()
    private let frameView = SkinFrameView()  // 图片边框，盖在候选框上，不裁圆角
    private let widgetView = NSView()

    init(settings: AppearanceSettings) {
        self.settings = settings
        super.init(frame: .zero)
        wantsLayer = true
        layerContentsRedrawPolicy = .never
        guard let layer else { return }
        for l in [sceneLayer, shadowLayer, body] { layer.addSublayer(l) }
        for l in [base, art, sheen, sheenShade, sheenEdge, highlightShadow, content, highlightBorder, border] { body.addSublayer(l) }
        sceneLayer.magnificationFilter = .nearest
        content.magnificationFilter = .nearest
        border.fillRule = .evenOdd
        sheen.colors = [CGColor(srgbRed: 1, green: 1, blue: 1, alpha: 52 / 255), CGColor(srgbRed: 1, green: 1, blue: 1, alpha: 0)]
        sheen.startPoint = CGPoint(x: 0.5, y: 1); sheen.endPoint = CGPoint(x: 0.5, y: 0)
        sheenShade.colors = [CGColor(srgbRed: 0, green: 0, blue: 0, alpha: 0), CGColor(srgbRed: 0, green: 0, blue: 0, alpha: 36 / 255)]
        sheenShade.startPoint = CGPoint(x: 0.5, y: 1); sheenShade.endPoint = CGPoint(x: 0.5, y: 0)
        sheenEdge.borderColor = CGColor(srgbRed: 0.82, green: 0.92, blue: 1, alpha: 0.28)
        sheenEdge.strokeColor = sheenEdge.borderColor
        sheenEdge.fillColor = nil
        widgetView.wantsLayer = true
        glass.blendingMode = .behindWindow
        glass.material = .hudWindow
        glass.state = .active       // 候选窗从不成为主窗口，默认会当成失去焦点而不模糊
        glass.isHidden = true
        glass.wantsLayer = true
        glass.layer?.zPosition = -1
        addSubview(glass)
        addSubview(frameView)
        addSubview(widgetView)
        setAccessibilityElement(false)
        typesetter = CandidateTypesetter(style: CandidateStyle(settings, scene: nil, in: userDataDir))
        applyChrome()
    }

    required init?(coder: NSCoder) { nil }

    override func hitTest(_ point: NSPoint) -> NSView? { nil }

    // MARK: 外观

    /// 装饰图片由调用方读好传进来，传 nil 表示沿用。draft 是正在编辑、还没写进文件的场景
    func apply(_ next: AppearanceSettings, decorations nextDecorations: Decorations? = nil, userDataDir dir: URL, draft nextDraft: Data? = nil) {
        settings = next
        userDataDir = dir
        draft = nextDraft
        if let nextDecorations { decorations = nextDecorations }
        typesetter?.style = CandidateStyle(next, scene: sceneResult.theme, in: dir)
        applyChrome()
        reloadScene()
        if page != nil || message != nil { refresh() }
    }

    /// 只改了正在编辑的场景。等读好了再画，不按旧的先画一遍
    func edit(_ next: Data?) {
        draft = next
        reloadScene()
    }

    /// 查一次场景文件有没有变，变了就重读
    func reloadScene() {
        if settings.sceneTheme.isEmpty, sceneResult.theme == nil, !sceneResult.failed { return }
        let request = SceneSource.Request(id: settings.sceneTheme, userDataDir: userDataDir, adjust: SceneAdjust(settings), draft: draft)
        source.load(request) { [weak self] in self?.adopt($0) }
    }

    /// 直接换上读好的场景，不经后台。画廊和检查程序用
    func adopt(_ result: SceneSource.Result) {
        let changed = result.theme !== sceneResult.theme
        sceneResult = result
        if changed {
            typesetter?.style = CandidateStyle(settings, scene: result.theme, in: userDataDir)
            applyChrome()
            if page != nil || message != nil { refresh() }
            if result.theme == nil { renderer.trim() }
            if result.theme?.hdr ?? 0 <= 0, allowsExtended { headroom.ask(false); showsExtended = false }
        }
        onSceneChange?(result)
    }

    private var scene: SceneTheme? { sceneResult.theme }

    /// 正显示的提示：框的位置（本视图里、没有放大的坐标，随场景抬高）、字的颜色和出图倍数。显示候选时为 nil
    var noticeLook: (box: CGRect, color: NSColor, scale: CGFloat)? {
        guard let layoutResult, layoutResult.isNotice, let text = layoutResult.texts.first, text.string.length > 0,
              let color = text.string.attribute(.foregroundColor, at: 0, effectiveRange: nil) as? NSColor else { return nil }
        let lift = (sceneLayer.isHidden ? nil : scene)?.lift(selected: text.selected, scale: layoutResult.scale) ?? 0
        let origin = CGPoint(x: -presentedCanvas.minX, y: -presentedCanvas.minY + lift / layoutResult.scale)
        return (CGRect(origin: origin, size: layoutResult.pointSize), color, layoutResult.scale)
    }

    private func applyChrome() {
        withoutActions {
            border.fillColor = AppearanceSettings.nsColor(hex: settings.borderColorHex, fallback: .lightGray).cgColor
            highlightBorder.fillColor = AppearanceSettings.nsColor(hex: settings.highlightStrokeHex, fallback: .controlAccentColor).cgColor
            frameView.pieces = decorations.frame
            frameView.style = SkinFrame.Style(settings)
            if let layer = widgetView.layer, shownWidget != widgetKey {
                shownWidget = widgetKey
                SkinImages.apply(decorations.widget, to: layer, pixelated: settings.widgetPixelated, flipped: settings.widgetFlipped)
                if holdsStill { layer.removeAnimation(forKey: "skin") }
            }
        }
    }

    /// 挂件动图换了才重新装，免得改别的设置时从头播放
    private struct WidgetKey: Equatable { var frame: ObjectIdentifier?; var count = 0; var pixelated = false; var flipped = false; var still = false }
    private var shownWidget: WidgetKey?
    private var widgetKey: WidgetKey {
        WidgetKey(frame: decorations.widget.map { ObjectIdentifier($0.frames[0]) }, count: decorations.widget?.frames.count ?? 0,
                  pixelated: settings.widgetPixelated, flipped: settings.widgetFlipped, still: holdsStill)
    }

    // MARK: 内容

    /// 显示候选（page）或单独的提示（只有 message）
    func show(page next: CandidatePage?, message nextMessage: String?, maxWidth width: CGFloat, scale nextScale: CGFloat) {
        let page = next.flatMap { $0.rows.isEmpty ? nil : $0 }
        let moved = page?.highlighted != self.page?.highlighted || page?.rows != self.page?.rows || page?.number != self.page?.number
        self.page = page
        message = nextMessage
        hostWidth = width
        backing = nextScale
        refresh(revealHighlight: moved)
    }

    /// 清空内容。正在后台画的那一帧画好后也不会再换上
    func clear() {
        generation &+= 1
        pending = nil
        page = nil
        message = nil
        layoutResult = nil
        scrollX = 0
        typesetter?.forget()
        renderer.restart(at: elapsed)
        withoutActions { content.contents = nil; sceneLayer.contents = nil }
        if allowsExtended { headroom.ask(false); showsExtended = false }
        elements = []
        updateTimer()
    }

    /// 试看部件的动作，见 SceneRenderer.play。随后要重画一次
    func playAction(_ event: Int32) { renderer.play(event) }
    func holdState(kind: Int32, index: Int32, state: Int32) { renderer.hold(kind: kind, index: index, state: state) }

    private func refresh(revealHighlight: Bool = false) {
        guard let typesetter else { return }
        let layout: CandidateLayout?
        if let page {
            var next = typesetter.layout(page, message: message, maxWidth: maxWidth, scrollX: scrollX, scale: scale)
            if let now = next {
                // 可滚动时让选中的候选露出来；列表变窄后把滚动位置收回来
                let limit = max(0, now.rowsWidth - now.viewport.width) / scale
                var x = min(scrollX, limit)
                if revealHighlight, limit > 0, now.cells.indices.contains(page.highlighted) {
                    let cell = now.cells[page.highlighted].offsetBy(dx: x * scale - now.viewport.minX, dy: 0)
                    x = min(max(x, (cell.maxX - now.viewport.width) / scale), cell.minX / scale)
                }
                if x != scrollX {
                    scrollX = x
                    next = typesetter.layout(page, message: message, maxWidth: maxWidth, scrollX: x, scale: scale)
                }
            }
            layout = next
        } else {
            layout = message.flatMap { typesetter.notice($0, scale: scale) }
        }
        guard let layout else { return }
        layoutResult = layout
        guard let scene else {
            generation &+= 1
            pending = nil
            present(layout, content: layout.drawContent(scene: nil), sceneImage: nil, margin: 0)
            return
        }
        submit(Job(layout: layout, scene: scene, generation: generation, drawsContent: true))
    }

    func scroll(by shown: CGFloat) {
        let delta = shown / zoom
        guard page != nil, let now = layoutResult, now.rowsWidth > now.viewport.width else { return }
        let next = min(max(0, scrollX + delta), (now.rowsWidth - now.viewport.width) / now.scale)
        guard next != scrollX else { return }
        scrollX = next
        refresh()
    }

    /// point 在候选框内（pt，y 向上）
    func action(at point: CGPoint) -> CandidateAction? {
        guard let page, let layoutResult else { return nil }
        return layoutResult.action(at: CGPoint(x: point.x / zoom, y: point.y / zoom), page: page)
    }

    // MARK: 后台绘制

    private struct Job: Sendable {
        let layout: CandidateLayout
        let scene: SceneTheme
        let generation: UInt64
        let drawsContent: Bool     // 只是动画的下一帧时，文字不用重画
    }

    /// 被抬高的选中文字会超出候选框，内容图四周多留一圈
    private static let sceneMargin: CGFloat = 24

    /// 绘境画布用几个线程画，最多四个，给界面留一半核心
    private static let editorThreads = min(4, max(1, ProcessInfo.processInfo.activeProcessorCount / 2))
    private static let viewPadding: CGFloat = 12

    private var sceneSettling = false
    private var staleHeadroom = false     // 正在画的时候余量变了，画完再补一帧
    private var reduced: Bool { holdsStill || !animates }     // 只画一帧的缩略图直接画动作做完的样子
    private var elapsed: CFTimeInterval { reduced ? 0 : CACurrentMediaTime() - epoch }     // 静止时每次都画同一刻，打字时不会跳
    private var timerInterval: TimeInterval = 0

    private func submit(_ job: Job) {
        guard !busy else { pending = job; return }
        busy = true
        staleHeadroom = false
        let reduced = self.reduced, elapsed = self.elapsed
        let margin = Int(Self.sceneMargin * job.layout.scale), backdrop = blursBehind
        if allowsExtended, headroom.onChange == nil { headroom.onChange = { [weak self] in self?.redrawScene() } }
        let room = allowsExtended ? headroom.step(job.scene, still: reduced) : 1
        let smooth = favorsSmoothness, threads = smooth ? Self.editorThreads : 1
        // 换了内容要画整张；一直在动的场景只画看得见的，四周多画一点，平移画布时下一帧就补上。会停下来的不行：停下之后没有下一帧
        let view = job.drawsContent || !job.scene.animated ? nil : visible.map { $0.insetBy(dx: -Self.viewPadding, dy: -Self.viewPadding).applying(CGAffineTransform(scaleX: job.layout.scale, y: job.layout.scale)) }
        renderer.async { [renderer, weak self] in
            let ink = job.drawsContent ? job.layout.ink(scene: job.scene, margin: margin) : nil
            if job.drawsContent { renderer.setInk(ink) }
            let begin = CACurrentMediaTime()
            let image = renderer.draw(job.layout.list, scene: job.scene, scale: job.layout.scale, elapsed: elapsed, backdrop: backdrop, reducedMotion: reduced, headroom: room,
                                      view: view, threads: threads, roomy: smooth)
            let cost = CACurrentMediaTime() - begin
            let content = job.drawsContent && ink == nil ? job.layout.drawContent(scene: job.scene, margin: margin) : nil
            DispatchQueue.main.async {
                MainActor.assumeIsolated {
                    // 正在拖动或调参数时每一帧都是新内容，动画顺带往前走，不另外画，免得排在手前面
                    self?.nextTick = smooth ? (job.drawsContent ? CACurrentMediaTime() + 0.05 : 0) : Self.nextFrame(after: CACurrentMediaTime(), cost: cost)
                    self?.finish(job, image: image, content: content, margin: margin)
                }
            }
        }
    }

    /// 一帧要画很久的主题放慢动画：把大半时间空出来，按键换候选时不用排在动画后面
    nonisolated static func nextFrame(after now: CFTimeInterval, cost: CFTimeInterval) -> CFTimeInterval {
        cost > 0.03 ? now + cost * 3 : now
    }

    private func finish(_ job: Job, image: SceneRenderer.Image?, content: CGImage?, margin: Int) {
        busy = false
        if !animates { renderer.trim() }
        if job.generation == generation {
            sceneSettling = image?.settling ?? false
            if allowsExtended {
                headroom.saw(image?.peak ?? 0, job.scene)
                showsExtended = image?.extended == true && headroom.granted
            }
            updateTimer()
            if !job.drawsContent {
                if let image { withoutActions { sceneLayer.contents = image.image } }
            } else {
                // 场景画不出来时按普通样式显示，候选窗不能消失
                present(job.layout, content: image == nil ? job.layout.drawContent(scene: nil) : content, sceneImage: image,
                        margin: image == nil ? 0 : margin)
            }
        }
        if let next = pending {
            pending = nil
            if next.generation == generation { submit(next) }
        }
        if staleHeadroom, !busy { redrawScene() }
    }

    private func updateTimer() {
        let wanted = animates && !holdsStill && (scene?.animated == true || sceneSettling || allowsExtended && headroom.moving) && page != nil && window != nil
        let interval: TimeInterval = sceneSettling ? (1.0 / 60) : (1.0 / 30)
        if !wanted {
            timer?.invalidate()
            timer = nil
            timerInterval = 0
        } else if timer == nil || timerInterval != interval {
            timer?.invalidate()
            let t = Timer(timeInterval: interval, repeats: true) { [weak self] _ in
                MainActor.assumeIsolated { self?.tick() }
            }
            RunLoop.main.add(t, forMode: .common)
            timer = t
            timerInterval = interval
        }
    }

    /// 屏幕的余量变了。会动的画面下一帧自然用上
    private func redrawScene() {
        guard timer == nil, page != nil, sceneLayer.contents != nil, scene?.hdr ?? 0 > 0 else { staleHeadroom = false; return }
        if busy { staleHeadroom = true; return }
        nextTick = 0     // 放慢的是动画，这一帧不能省
        tick()
    }

    private func tick() {
        guard !busy, CACurrentMediaTime() >= nextTick, let scene, let layout = layoutResult, !layout.isNotice, window?.occlusionState.contains(.visible) == true else { return }
        submit(Job(layout: layout, scene: scene, generation: generation, drawsContent: false))
    }

    override func viewDidMoveToWindow() {
        super.viewDidMoveToWindow()
        updateTimer()
    }

    // MARK: 换帧

    /// 提示中间一块实际画出来的底色：场景，或者底色加背景图和蒙版。没有画出来时为 nil
    private func colorUnder(_ size: CGSize, _ sceneImage: SceneRenderer.Image?, scale s: CGFloat) -> NSColor? {
        let n = 16
        var px = [UInt8](repeating: 0, count: n * n * 4)
        let middle = CGRect(origin: .zero, size: size).insetBy(dx: size.width / 4, dy: size.height / 4)
        let drawn = px.withUnsafeMutableBytes { buf -> Bool in
            guard let ctx = CGContext(data: buf.baseAddress, width: n, height: n, bitsPerComponent: 8, bytesPerRow: n * 4,
                                      space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) else { return false }
            let all = CGRect(x: 0, y: 0, width: n, height: n)
            if let sceneImage {
                let r = CGRect(x: sceneImage.origin.x + middle.minX * s, y: sceneImage.origin.y + middle.minY * s, width: middle.width * s, height: middle.height * s)
                guard let part = sceneImage.image.cropping(to: r) else { return false }
                ctx.draw(part, in: all)
            } else {
                ctx.scaleBy(x: CGFloat(n) / middle.width, y: CGFloat(n) / middle.height)
                ctx.translateBy(x: -middle.minX, y: -middle.minY)
                base.render(in: ctx)
                if !art.isHidden { art.render(in: ctx) }
            }
            return true
        }
        guard drawn else { return nil }
        let sum = stride(from: 0, to: px.count, by: 4).reduce(into: [0.0, 0, 0, 0]) { t, i in for c in 0..<4 { t[c] += Double(px[i + c]) } }
        guard sum[3] > 0 else { return nil }
        return NSColor(srgbRed: sum[0] / sum[3], green: sum[1] / sum[3], blue: sum[2] / sum[3], alpha: sum[3] / Double(n * n * 255))
    }

    /// 圆角矩形，四角不拉伸
    private static func mask(_ corners: BoxCorners) -> NSImage {
        let r = corners.largest, side = r * 2 + 1
        let image = NSImage(size: NSSize(width: side, height: side), flipped: false) { rect in
            NSColor.black.setFill()
            guard let ctx = NSGraphicsContext.current?.cgContext else { return false }
            ctx.addPath(corners.path(rect))
            ctx.fillPath()
            return true
        }
        image.capInsets = NSEdgeInsets(top: r, left: r, bottom: r, right: r)
        image.resizingMode = .stretch
        return image
    }

    private func present(_ layout: CandidateLayout, content image: CGImage?, sceneImage: SceneRenderer.Image?, margin: Int) {
        let s = layout.scale
        let size = layout.pointSize
        let box = CGRect(origin: .zero, size: size)
        let usesScene = sceneImage != nil
        let hasRows = !layout.isNotice
        let corners = layout.isNotice ? BoxCorners(CandidateTypesetter.noticeRadius) : layout.panel.corners.map { $0 / s }
        let flat = !usesScene && hasRows && layout.panel.flat
        let gradient = hasRows ? PanelGradient(from: settings.panelBackgroundHex, to: settings.panelGradientEndHex,
                                               angle: settings.panelGradientAngle ?? AppearanceSettings.panelGradientAngleDefault) : nil

        // 各部分的范围，都以候选框左下角为原点
        let framed = hasRows && !decorations.frame.isEmpty
        // 整个范围要落在整像素上，倍数不是整数时整点数对不齐像素
        func outward(_ r: CGRect) -> CGRect {
            if s == s.rounded() { return r.integral }
            let x = (r.minX * s).rounded(.down), y = (r.minY * s).rounded(.down)
            return CGRect(x: x / s, y: y / s, width: ((r.maxX * s).rounded(.up) - x) / s, height: ((r.maxY * s).rounded(.up) - y) / s)
        }
        let frameRect = framed ? (frameView.style?.canvas(decorations.frame, box: box)).map(outward) ?? box : box
        let widgetRect: CGRect? = (hasRows ? decorations.widget : nil).map { anim in
            let r = SkinImages.widgetFrame(box: box, size: SkinImages.widgetSize(anim, height: settings.widgetSize),
                                           anchor: settings.widgetAnchor, x: settings.widgetX, y: settings.widgetY)
            return CGRect(x: (r.minX * s).rounded() / s, y: (r.minY * s).rounded() / s, width: r.width, height: r.height)
        }
        var canvas = frameRect.union(widgetRect ?? box)
        let panelShadow = PanelShadow(hex: settings.shadowColorHex, radius: settings.shadowRadius, spread: settings.shadowSpread,
                                      x: settings.shadowOffsetX, y: settings.shadowOffsetY)
        let customShadow = !usesScene && !flat && settings.shadowMode == PanelShadowMode.custom.rawValue && panelShadow.color.alphaComponent > 0
        if customShadow { canvas = outward(canvas.union(panelShadow.extent(of: box))) }
        var sceneRect = CGRect.zero
        if let sceneImage {
            let w = CGFloat(sceneImage.image.width) / s, h = CGFloat(sceneImage.image.height) / s
            sceneRect = CGRect(x: -sceneImage.origin.x / s, y: size.height + sceneImage.origin.y / s - h, width: w, height: h)
            canvas = canvas.union(sceneRect)
        }
        presentedCanvas = canvas
        func place(_ r: CGRect) -> CGRect { r.offsetBy(dx: -canvas.minX, dy: -canvas.minY) }

        withoutActions {
            enlarge(canvas.size)
            glass.isHidden = !(usesScene && blursBehind && scene?.frosted == true)
            if !glass.isHidden {
                glass.appearance = NSAppearance(named: scene?.darkPanel == true ? .darkAqua : .aqua)
                glass.frame = place(box)
                if glassCorners != corners { glass.maskImage = Self.mask(corners); glassCorners = corners }
            }

            sceneLayer.isHidden = !usesScene
            sceneLayer.contents = sceneImage?.image
            sceneLayer.frame = place(sceneRect)

            shadowLayer.isHidden = !customShadow
            if customShadow {
                shadowLayer.frame = place(box)
                panelShadow.apply(to: shadowLayer, size: size, corners: corners)
            }

            body.frame = place(box)
            body.cornerRadius = usesScene || !corners.even ? 0 : corners.largest
            body.masksToBounds = !usesScene
            body.mask = usesScene || corners.even ? nil : bodyMask
            if body.mask != nil {
                bodyMask.frame = box
                bodyMask.contentsScale = s
                bodyMask.path = corners.path(box)
            }
            // 单独的提示沿用自己的细描边
            body.borderWidth = layout.isNotice && !usesScene ? 1 : 0
            body.borderColor = AppearanceSettings.nsColor(hex: settings.textColorHex, fallback: NSColor(white: 0.26, alpha: 1))
                .withAlphaComponent(0.18).cgColor

            base.isHidden = usesScene
            base.frame = box
            base.opacity = hasRows ? Float(layout.panel.opacity) : 1
            base.colors = gradient.map { [$0.from.cgColor, $0.to.cgColor] }
            if let ends = gradient?.ends { base.startPoint = ends.start; base.endPoint = ends.end }
            // 有渐变时不再垫底色，否则半透明的颜色会叠两遍
            base.backgroundColor = gradient == nil ? AppearanceSettings.nsColor(hex: settings.panelBackgroundHex, fallback: .white).cgColor : nil
            art.isHidden = usesScene || decorations.background == nil
            art.frame = box
            if !art.isHidden {
                var style = SkinBackground.Style(settings)
                if holdsStill { style.speed = 0 }
                SkinBackground.layout(decorations.background, in: art, size: size, style: style, scale: s)
            }

            sheen.isHidden = usesScene || !hasRows || settings.glassSheen != true
            sheenEdge.isHidden = sheen.isHidden
            sheenShade.isHidden = sheen.isHidden || !settings.lightPanel
            if !sheen.isHidden {
                let h = size.height * 0.48
                sheen.frame = CGRect(x: 0, y: size.height - h, width: size.width, height: h)
                sheenShade.frame = CGRect(x: 0, y: 0, width: size.width, height: size.height - h)
                sheenEdge.frame = box.insetBy(dx: 0.5 / s, dy: 0.5 / s)
                sheenEdge.cornerRadius = corners.even ? max(0, corners.largest - 0.5 / s) : 0
                sheenEdge.borderWidth = corners.even ? 1 / s : 0
                sheenEdge.lineWidth = 1 / s
                sheenEdge.contentsScale = s
                sheenEdge.path = corners.even ? nil : corners.map { $0 - 1 / s }.path(sheenEdge.bounds.insetBy(dx: 0.5 / s, dy: 0.5 / s))
            }

            var image = image
            if layout.isNotice, image != nil, let better = layout.readable(on: colorUnder(size, sceneImage, scale: s)) {
                layoutResult = better
                image = better.drawContent(scene: usesScene ? scene : nil, margin: margin)
            }

            highlightShadow.isHidden = true
            highlightBorder.isHidden = true
            if !usesScene, let h = layout.highlight, h.rect.width > 0 {
                let rect = CGRect(x: h.rect.minX / s, y: size.height - h.rect.maxY / s, width: h.rect.width / s, height: h.rect.height / s)
                if settings.highlightShadow, !flat {
                    highlightShadow.frame = rect
                    PanelShadow(hex: settings.highlightShadowColorHex, radius: settings.highlightShadowRadius, spread: settings.highlightShadowSpread,
                                x: settings.highlightShadowOffsetX, y: settings.highlightShadowOffsetY)
                        .apply(to: highlightShadow, size: rect.size, corners: h.corners.map { $0 / s })
                    highlightShadow.isHidden = false
                }
                // 选中框自己的圆角（h.corners 是像素），描边贴着它的内侧
                if let path = settings.stroke(.highlight).path(size: rect.size, corners: h.corners.map { $0 / s }, flipped: false) {
                    highlightBorder.frame = rect
                    highlightBorder.contentsScale = s
                    highlightBorder.path = path
                    highlightBorder.isHidden = false
                }
            }

            content.contents = image
            content.frame = box.insetBy(dx: -CGFloat(margin) / s, dy: -CGFloat(margin) / s)

            border.isHidden = usesScene || layout.isNotice || flat
            border.frame = box
            border.contentsScale = s
            border.path = border.isHidden ? nil : PanelBorder.path(size: size, corners: corners, insets: settings, flipped: false)

            frameView.isHidden = !framed
            frameView.panelRect = box.offsetBy(dx: -frameRect.minX, dy: -frameRect.minY)
            frameView.frame = place(frameRect)
            widgetView.isHidden = widgetRect == nil
            if let widgetRect { widgetView.frame = place(widgetRect) }

            var solid = box
            if let r = sceneImage?.solid, !r.isEmpty {
                solid = box.union(CGRect(x: r.minX / s, y: size.height - r.maxY / s, width: r.width / s, height: r.height / s))
            }
            let z = CGAffineTransform(scaleX: zoom, y: zoom)
            onPresent?(Presented(box: size.applying(z), canvas: canvas.applying(z), usesScene: usesScene, flat: flat, solid: solid.applying(z)))
        }
        updateTimer()
        updateElements(layout, box: place(box))
    }

    /// 放大里面的全部图层，左下角不动
    private func enlarge(_ canvas: CGSize) {
        guard let layer else { return }
        var m = CATransform3DIdentity
        if zoom != 1 {
            // 变换绕图层的锚点进行，平移量把锚点的偏移补回来
            m = CATransform3DMakeScale(zoom, zoom, 1)
            m.m41 = (zoom - 1) * canvas.width * zoom * layer.anchorPoint.x
            m.m42 = (zoom - 1) * canvas.height * zoom * layer.anchorPoint.y
        }
        layer.sublayerTransform = m
    }

    // MARK: 点选（设置里的画布用）

    /// 核心给出的可点选区域。坐标以候选框左上角为原点、y 向下，单位 pt
    func hitRegions() -> [(kind: Int32, rect: CGRect)] {
        guard let layoutResult else { return [] }
        let list = layoutResult.list.handle
        var out = [SuzuRenderHitRegion](repeating: SuzuRenderHitRegion(), count: suzu_render_list_hit_regions(list, nil, 0))
        _ = suzu_render_list_hit_regions(list, &out, out.count)
        let row = layoutResult.viewport.applying(CGAffineTransform(scaleX: 1 / layoutResult.scale, y: 1 / layoutResult.scale))
        let k = CGAffineTransform(scaleX: 1 / layoutResult.scale, y: 1 / layoutResult.scale)
        // 核心把注释和标记算成一份，这里换成分开的两份
        var comments: [(kind: Int32, rect: CGRect)] = []
        for t in layoutResult.texts {
            guard let part = t.part else { continue }
            let r = t.rect.intersection(layoutResult.viewport)
            if !r.isEmpty { comments.append((part == .marker ? 10 : 6, r.applying(k))) }
        }
        let others: [(kind: Int32, rect: CGRect)] = out.filter { $0.kind != 6 && $0.kind != 10 }.map {
            let r = scaled($0.rect)
            guard $0.kind == 9 else { return ($0.kind, r) }
            // 翻页箭头的字号可以比行还高，选中框不超出这一行
            let top = max(r.minY, row.minY), bottom = min(r.maxY, row.maxY)
            return ($0.kind, CGRect(x: r.minX, y: top, width: r.width, height: max(0, bottom - top)))
        }
        return others + comments
    }

    /// 场景里没有隐藏的部件，坐标为像素
    func sceneParts() -> [SuzuRenderScenePart] {
        guard let layoutResult, let scene, !sceneLayer.isHidden else { return [] }
        let list = layoutResult.list.handle, k = Float(layoutResult.scale)
        var out = [SuzuRenderScenePart](repeating: SuzuRenderScenePart(), count: suzu_render_scene_parts(list, scene.handle, k, nil, 0))
        _ = suzu_render_scene_parts(list, scene.handle, k, &out, out.count)
        return out
    }

    func scaled(_ r: SuzuRenderRectF) -> CGRect {
        let k = 1 / (layoutResult?.scale ?? 1)
        return CGRect(r).applying(CGAffineTransform(scaleX: k, y: k))
    }

    /// 场景在这一点上画了看得见的东西。坐标同 hitRegions
    func scenePainted(at p: CGPoint) -> Bool {
        guard !sceneLayer.isHidden, let contents = sceneLayer.contents, let layoutResult else { return false }
        let image = contents as! CGImage
        let s = layoutResult.scale, frame = sceneLayer.frame, box = body.frame
        let x = Int(((p.x + box.minX - frame.minX) * s).rounded(.down)), y = Int(((p.y + frame.maxY - box.maxY) * s).rounded(.down))
        guard x >= 0, y >= 0, x < image.width, y < image.height, let data = image.dataProvider?.data else { return false }
        let bytes = CFDataGetBytePtr(data)! + y * image.bytesPerRow + x * image.bitsPerPixel / 8
        // 扩展范围的图是半精度：高字节为 0x2E 时约 0.094
        return image.bitsPerComponent == 16 ? bytes[7] >= 0x2E : bytes[3] > 24
    }

    private func withoutActions(_ work: () -> Void) {
        CATransaction.begin()
        CATransaction.setDisableActions(true)
        work()
        CATransaction.commit()
    }

    // MARK: 辅助功能

    /// 点了某个候选。设了它，辅助功能里的候选才能按
    var onAction: ((CandidateAction) -> Void)?
    private var elements: [Element] = []

    private final class Element: NSAccessibilityElement {
        var press: (() -> Void)?
        override func accessibilityPerformPress() -> Bool { press?(); return press != nil }
    }

    override func accessibilityChildren() -> [Any]? { elements }

    private func updateElements(_ layout: CandidateLayout, box: CGRect) {
        // 辅助功能按视图坐标找位置，不认图层变换
        let z = CGAffineTransform(scaleX: zoom, y: zoom)
        guard let page, !layout.isNotice else {
            elements = message.map { text in
                let e = Element()
                e.setAccessibilityRole(.staticText)
                e.setAccessibilityValue(text)
                e.setAccessibilityParent(self)
                e.setAccessibilityFrameInParentSpace(box.applying(z))
                return [e]
            } ?? []
            return
        }
        let s = layout.scale
        elements = zip(page.rows.indices, layout.cells).map { i, cell in
            let row = page.rows[i], e = Element()
            e.setAccessibilityRole(.button)
            e.setAccessibilityLabel([row.label ?? String(i + 1), row.text, row.comment].compactMap { $0 }.joined(separator: " "))
            e.setAccessibilitySelected(i == page.highlighted)
            e.setAccessibilityParent(self)
            e.setAccessibilityFrameInParentSpace(CGRect(x: box.minX + cell.minX / s, y: box.maxY - cell.maxY / s,
                                                        width: cell.width / s, height: cell.height / s).applying(z))
            if onAction != nil { e.press = { [weak self] in MainActor.assumeIsolated { self?.onAction?(.select(i)) } } }
            return e
        }
    }
}

/// 阴影的颜色、模糊和偏移；offset 已换成 y 向上的 AppKit 方向
struct PanelShadow {
    let color: NSColor
    let radius: CGFloat
    let spread: CGFloat
    let offset: CGSize

    init(hex: String, radius: Double, spread: Double, x: Double, y: Double) {
        color = AppearanceSettings.nsColor(hex: hex, fallback: NSColor(white: 0, alpha: 0.35))
        self.radius = CGFloat(radius)
        self.spread = CGFloat(spread)
        offset = CGSize(width: x, height: -y)
    }

    /// 阴影可能画到的范围，用来放大窗口
    func extent(of rect: CGRect) -> CGRect {
        let grow = -2 * radius - spread - 1
        return rect.insetBy(dx: grow, dy: grow).offsetBy(dx: offset.width, dy: offset.height)
    }

    /// 阴影的形状：size 大小的圆角矩形向四周扩展 spread
    func apply(to layer: CALayer, size: CGSize, corners: BoxCorners) {
        let rect = CGRect(origin: .zero, size: size).insetBy(dx: -spread, dy: -spread)
        layer.shadowColor = color.withAlphaComponent(1).cgColor
        layer.shadowOpacity = Float(color.alphaComponent)
        layer.shadowRadius = radius
        layer.shadowOffset = offset
        layer.shadowPath = corners.map { $0 + spread }.path(rect)
        layer.masksToBounds = false
    }
}
