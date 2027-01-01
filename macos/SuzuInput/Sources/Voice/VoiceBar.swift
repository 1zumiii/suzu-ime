import AppKit

/// 听写时光标旁的小条：图标、名字和声波。就是切换中英用的那种提示，底板、场景和颜色都跟着主题
@MainActor
final class VoiceBar {
    /// 名字由提示来写，前后空出图标和声波的位置。全角空格与字号等宽
    static let message = "\u{3000}\u{3000}千语" + String(repeating: "\u{3000}", count: 9)

    private let wave = VoiceWave()
    private var left: CGFloat?
    private var shown: NSRect?

    var mode: VoiceWave.Mode {
        get { wave.mode }
        set { wave.mode = newValue }
    }

    func push(_ level: Float) { wave.push(CGFloat(level)) }

    /// 文字变长、换行时跟着往下走，左边不动
    func show(on panel: CandidatePanel, at anchor: NSRect, hostLevel: Int) {
        var place = anchor
        place.origin.x = left ?? anchor.minX
        left = place.minX
        guard place != shown || panel.accessory !== wave else { return }
        shown = place
        panel.show(page: nil, message: Self.message, anchor: place, hostLevel: hostLevel, accessory: wave) { _ in }
        wave.start()
    }

    /// 候选框已经在显示别的内容时不去动它
    func hide(from panel: CandidatePanel) {
        if panel.accessory === wave { panel.hide() }
        wave.stop()
        left = nil
        shown = nil
    }
}

/// 名字左边是千言万语的图标，右边是声波：安静时是一排小点，说话时点按音量拉成竖条，从右往左走
final class VoiceWave: NSView, NoticeAccessory {
    enum Mode {
        /// 麦克风还没打开
        case still
        case live
        /// 说完了，等最后一句的结果：声波落回小点，亮处来回走
        case settling
    }

    var mode = Mode.still {
        didSet { if mode == .live, oldValue != .live { levels = Array(repeating: 0, count: levels.count) } }
    }

    private var ink = NSColor.labelColor
    private var density: CGFloat = 2
    private var levels = [CGFloat](repeating: 0, count: 64)   // 从新到旧
    private var pushed: TimeInterval = 0
    private var link: CADisplayLink?

    override init(frame: NSRect) {
        super.init(frame: frame)
        wantsLayer = true
        layerContentsRedrawPolicy = .never   // 候选框整体放大时也要清楚，所以自己按倍数出图
        setAccessibilityElement(false)
    }

    required init?(coder: NSCoder) { nil }

    override func hitTest(_ point: NSPoint) -> NSView? { nil }

    /// 左右边距与提示里的文字相同
    func fit(_ box: CGRect, color: NSColor, scale: CGFloat) {
        frame = box.insetBy(dx: 11, dy: 0)
        ink = color
        density = scale
        render()
    }

    func push(_ level: CGFloat) {
        if mode == .still { mode = .live }
        guard mode == .live else { return }
        levels.insert(level, at: 0)
        levels.removeLast()
        pushed = ProcessInfo.processInfo.systemUptime
    }

    func start() {
        guard link == nil else { return }
        levels = Array(repeating: 0, count: levels.count)
        link = displayLink(target: self, selector: #selector(step))
        link?.add(to: .main, forMode: .common)
    }

    func stop() {
        link?.invalidate()
        link = nil
    }

    @objc private func step() {
        if mode == .settling { levels = levels.map { $0 * 0.86 } }
        render()
    }

    func render() {
        let px = CGSize(width: (bounds.width * density).rounded(), height: (bounds.height * density).rounded())
        guard px.width > 0, px.height > 0, let space = CGColorSpace(name: CGColorSpace.sRGB),
              let ctx = CGContext(data: nil, width: Int(px.width), height: Int(px.height), bitsPerComponent: 8, bytesPerRow: 0,
                                  space: space, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) else { return }
        ctx.scaleBy(x: density, y: density)
        drawIcon(in: ctx)
        let start = bounds.width * 4 / CGFloat(VoiceBar.message.count) + Self.gap   // 图标和名字占四个字宽
        ctx.translateBy(x: start, y: 0)
        drawWave(in: ctx, size: CGSize(width: bounds.width - start, height: bounds.height))
        CATransaction.begin()
        CATransaction.setDisableActions(true)
        layer?.contents = ctx.makeImage()
        CATransaction.commit()
    }

    private static let iconSize: CGFloat = 18
    private static let gap: CGFloat = 8

    /// 直角引号里的声音：说的话变成文字。按 24 格画板画，y 向上
    private func drawIcon(in ctx: CGContext) {
        func line(_ points: (CGFloat, CGFloat)...) {
            ctx.addLines(between: points.map { CGPoint(x: $0.0, y: $0.1) })
            ctx.strokePath()
        }
        ctx.saveGState()
        defer { ctx.restoreGState() }
        ctx.translateBy(x: 0, y: (bounds.height - Self.iconSize) / 2)
        ctx.scaleBy(x: Self.iconSize / 24, y: Self.iconSize / 24)
        ctx.setStrokeColor(ink.cgColor)
        ctx.setLineCap(.round)
        ctx.setLineJoin(.round)
        ctx.setLineWidth(2)
        line((2.5, 14), (2.5, 21.5), (9, 21.5))
        line((21.5, 10), (21.5, 2.5), (15, 2.5))
        ctx.setLineWidth(2.2)
        line((7.5, 10), (7.5, 14))
        line((12, 6.5), (12, 17.5))
        line((16.5, 9), (16.5, 15))
    }

    private func drawWave(in ctx: CGContext, size: CGSize) {
        let now = ProcessInfo.processInfo.systemUptime
        let thickness: CGFloat = 2.5, pitch: CGFloat = 5
        // 两块录音之间匀速移动，不一格一格地跳
        let length = Double(VoiceRecorder.block) / Double(VoiceRecorder.sampleRate)
        let moved = mode == .live ? CGFloat(min(max((now - pushed) / length, 0), 1)) : 1
        let reach = size.height * 0.56 - thickness
        for (i, stored) in levels.enumerated() {
            let x = size.width - thickness / 2 + pitch * (1 - moved) - CGFloat(i) * pitch
            if x < thickness / 2 { break }
            if x > size.width { continue }
            let level = i == 0 ? stored * moved : stored
            let along = x / size.width
            let dim: CGFloat = 0.35
            let light: CGFloat = switch mode {
            case .still: dim
            case .live: dim + (1 - dim) * min(1, level * 2.5)
            case .settling: dim + (1 - dim) * 0.5 * (1 + sin(along * 7 - CGFloat(now) * 5.5))
            }
            ctx.setFillColor(ink.withAlphaComponent(ink.alphaComponent * light * min(1, along / 0.3)).cgColor)
            let height = thickness + reach * level
            ctx.addPath(CGPath(roundedRect: CGRect(x: x - thickness / 2, y: (size.height - height) / 2, width: thickness, height: height),
                               cornerWidth: thickness / 2, cornerHeight: thickness / 2, transform: nil))
            ctx.fillPath()
        }
    }
}
