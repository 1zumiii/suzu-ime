import AppKit
import QuartzCore
import SwiftUI

/// 进出方寸绘境的过场：星图暗房上下合幕，中央取景角标对焦扫光，换页后视口向四周撑开。
/// 换页时主线程会短暂停顿，动画全部交由 Core Animation 合成器播放，保持高帧率不掉帧。
struct ApertureSweep: Equatable {
    let dark: Bool
    /// 返回设置时更轻快，不显示标题字样
    var back = false
    var leaves = false

    var covering: Double { back ? 0.21 : 0.25 }
    var holding: Double { back ? 0.08 : 0.12 }
    var leaving: Double { back ? 0.25 : 0.31 }
}

/// 与 WindowDotWipe 一样，挂在标题栏和内容共同的父视图上，才能完整盖住整个窗口
struct WindowAperture: NSViewRepresentable {
    let sweep: ApertureSweep

    func makeNSView(context: Context) -> Mount { Mount() }
    func updateNSView(_ view: Mount, context: Context) {
        view.sweep = sweep
        view.refresh()
    }
    static func dismantleNSView(_ view: Mount, coordinator: ()) { view.aperture?.removeFromSuperview() }

    final class Mount: NSView {
        var sweep: ApertureSweep?
        fileprivate var aperture: ApertureView?

        override func viewDidMoveToWindow() {
            super.viewDidMoveToWindow()
            refresh()
        }

        func refresh() {
            guard let sweep, let frameView = window?.contentView?.superview else { return }
            if aperture == nil {
                let scale = window?.backingScaleFactor ?? NSScreen.main?.backingScaleFactor ?? 2.0
                let view = ApertureView(frame: frameView.bounds, sweep: sweep, scale: scale)
                view.autoresizingMask = [.width, .height]
                frameView.addSubview(view, positioned: .above, relativeTo: nil)
                view.cover()
                aperture = view
            }
            if sweep.leaves { aperture?.leave() }
        }
    }
}

final class ApertureView: NSView {
    private let sweep: ApertureSweep
    private let scale: CGFloat
    private var left = false

    private let backdropStage = CALayer()
    private let coverMask = CALayer()
    private let topMask = CALayer()
    private let bottomMask = CALayer()
    private let topEdgeGlow = CAGradientLayer()
    private let bottomEdgeGlow = CAGradientLayer()
    private let upperArc = CAShapeLayer()
    private let lowerArc = CAShapeLayer()

    private let reticleRoot = CALayer()
    private let scanBeam = CAGradientLayer()
    private var scanSpan: (from: CGFloat, to: CGFloat) = (0, 0)
    private let apertureStroke = CAShapeLayer()

    private static let coverCurve = CAMediaTimingFunction(controlPoints: 0.22, 1.0, 0.36, 1.0)
    private static let focusCurve = CAMediaTimingFunction(controlPoints: 0.25, 0.85, 0.35, 1.0)
    private static let revealCurve = CAMediaTimingFunction(controlPoints: 0.76, 0.0, 0.24, 1.0)

    private struct Palette {
        let panelCenter: NSColor
        let panelOuter: NSColor
        let accent: NSColor
        let cyan: NSColor
        let subtext: NSColor

        init(dark: Bool) {
            if dark {
                panelCenter = Self.rgb(0x17171E)
                panelOuter = Self.rgb(0x111117)
                accent = Self.rgb(0x9B7BF7)
                cyan = Self.rgb(0x6FB8F2)
                subtext = Self.rgb(0x8D8B9F)
            } else {
                panelCenter = Self.rgb(0xF5F2EC)
                panelOuter = Self.rgb(0xEAE5DB)
                accent = Self.rgb(0x4F80CF)
                cyan = Self.rgb(0x6CAAE0)
                subtext = Self.rgb(0x7A736A)
            }
        }

        private static func rgb(_ hex: UInt32) -> NSColor {
            NSColor(
                srgbRed: CGFloat((hex >> 16) & 0xFF) / 255.0,
                green: CGFloat((hex >> 8) & 0xFF) / 255.0,
                blue: CGFloat(hex & 0xFF) / 255.0,
                alpha: 1
            )
        }
    }

    init(frame: NSRect, sweep: ApertureSweep, scale: CGFloat) {
        self.sweep = sweep
        self.scale = max(1, scale)
        super.init(frame: frame)
        wantsLayer = true
        layer?.masksToBounds = true
        setAccessibilityHidden(true)
        build()
    }

    required init?(coder: NSCoder) { nil }
    override func hitTest(_ point: NSPoint) -> NSView? { nil }

    private func build() {
        let w = bounds.width, h = bounds.height
        guard w > 0, h > 0, let root = layer else { return }
        let p = Palette(dark: sweep.dark)
        let dark = sweep.dark

        // 1. 星图暗房底图，先画成图片再动。渐变很柔，低分辨率画好放大即可，点下去不用等
        backdropStage.frame = bounds
        backdropStage.masksToBounds = true
        for (soft, scale) in [(true, 0.5), (false, scale)] {
            let imageLayer = CALayer()
            imageLayer.frame = bounds
            imageLayer.contentsScale = scale
            imageLayer.contents = renderStarMapImage(size: bounds.size, scale: scale, soft: soft, palette: p, dark: dark)
            backdropStage.addSublayer(imageLayer)
        }

        // 两条大半径星图扫弧，转场期间缓慢微旋
        buildArc(
            upperArc,
            center: CGPoint(x: w * 0.86, y: h * 0.86),
            radius: w * 0.46,
            start: -.pi * 1.45,
            end: -0.30,
            color: p.accent.withAlphaComponent(dark ? 0.18 : 0.20)
        )
        buildArc(
            lowerArc,
            center: CGPoint(x: w * 0.08, y: h * 0.06),
            radius: w * 0.52,
            start: -0.20,
            end: .pi * 0.70,
            color: p.cyan.withAlphaComponent(dark ? 0.13 : 0.16)
        )
        backdropStage.addSublayer(upperArc)
        backdropStage.addSublayer(lowerArc)

        // 合幕遮罩：上下两片哑光幕从顶底两端向中心合拢
        coverMask.frame = bounds
        topMask.backgroundColor = NSColor.white.cgColor
        topMask.anchorPoint = CGPoint(x: 0.5, y: 1)
        topMask.position = CGPoint(x: w / 2, y: h)
        topMask.bounds = CGRect(x: 0, y: 0, width: w, height: 0)

        bottomMask.backgroundColor = NSColor.white.cgColor
        bottomMask.anchorPoint = CGPoint(x: 0.5, y: 0)
        bottomMask.position = CGPoint(x: w / 2, y: 0)
        bottomMask.bounds = CGRect(x: 0, y: 0, width: w, height: 0)

        coverMask.addSublayer(topMask)
        coverMask.addSublayer(bottomMask)
        backdropStage.mask = coverMask
        root.addSublayer(backdropStage)

        // 合幕前沿 1.5pt 主题色渐隐微光线
        let edgeColors: [CGColor] = [
            p.accent.withAlphaComponent(0).cgColor,
            p.accent.withAlphaComponent(0.75).cgColor,
            p.accent.withAlphaComponent(0).cgColor
        ]
        for (edge, startY) in [(topEdgeGlow, h), (bottomEdgeGlow, 0.0)] {
            edge.colors = edgeColors
            edge.startPoint = CGPoint(x: 0, y: 0.5)
            edge.endPoint = CGPoint(x: 1, y: 0.5)
            edge.bounds = CGRect(x: 0, y: 0, width: w, height: 1.5)
            edge.position = CGPoint(x: w / 2, y: startY)
            edge.opacity = 0
            root.addSublayer(edge)
        }

        // 揭幕视口外沿流光线
        apertureStroke.frame = bounds
        apertureStroke.fillColor = nil
        apertureStroke.strokeColor = p.accent.withAlphaComponent(0.88).cgColor
        apertureStroke.lineWidth = 1.4
        apertureStroke.opacity = 0
        root.addSublayer(apertureStroke)

        // 2. 中央「方寸」取景角标 + 高斯对焦扫光 + 十字准星
        buildReticle(in: root, size: bounds.size, palette: p, dark: dark)
    }

    private func buildArc(_ layer: CAShapeLayer, center: CGPoint, radius: CGFloat, start: CGFloat, end: CGFloat, color: NSColor) {
        let path = CGMutablePath()
        path.addArc(center: .zero, radius: radius, startAngle: start, endAngle: end, clockwise: false)
        layer.position = center
        layer.path = path
        layer.fillColor = nil
        layer.strokeColor = color.cgColor
        layer.lineWidth = 1.0
    }

    private func buildReticle(in root: CALayer, size: CGSize, palette p: Palette, dark: Bool) {
        let w = size.width, h = size.height
        let fw = min(280, max(190, w * 0.28))
        let fh = min(136, max(96, h * 0.24))
        let corner: CGFloat = 17

        reticleRoot.bounds = CGRect(x: 0, y: 0, width: fw, height: fh)
        reticleRoot.position = CGPoint(x: w / 2, y: h / 2)
        reticleRoot.opacity = 0
        reticleRoot.transform = CATransform3DMakeScale(1.15, 1.15, 1)

        // 中心弥散柔光
        let glow = CAGradientLayer()
        glow.type = .radial
        glow.frame = CGRect(x: -44, y: -44, width: fw + 88, height: fh + 88)
        glow.colors = [
            p.accent.withAlphaComponent(dark ? 0.20 : 0.13).cgColor,
            p.accent.withAlphaComponent(0).cgColor
        ]
        glow.startPoint = CGPoint(x: 0.5, y: 0.5)
        glow.endPoint = CGPoint(x: 1, y: 1)
        reticleRoot.addSublayer(glow)

        // 极细外框
        let frameOutline = CAShapeLayer()
        frameOutline.path = CGPath(rect: CGRect(x: 0, y: 0, width: fw, height: fh), transform: nil)
        frameOutline.fillColor = nil
        frameOutline.strokeColor = p.accent.withAlphaComponent(0.26).cgColor
        frameOutline.lineWidth = 1
        reticleRoot.addSublayer(frameOutline)

        // 柔化高斯对焦扫光（左右均渐隐，无硬切边）
        let scanClip = CALayer()
        scanClip.frame = CGRect(x: 0, y: 0, width: fw, height: fh)
        scanClip.masksToBounds = true
        let bandW: CGFloat = 88
        scanBeam.bounds = CGRect(x: 0, y: 0, width: bandW, height: fh)
        scanBeam.position = CGPoint(x: -bandW / 2, y: fh / 2)
        scanBeam.startPoint = CGPoint(x: 0, y: 0.5)
        scanBeam.endPoint = CGPoint(x: 1, y: 0.5)
        scanBeam.colors = [
            p.accent.withAlphaComponent(0).cgColor,
            p.accent.withAlphaComponent(0.22).cgColor,
            NSColor.white.withAlphaComponent(dark ? 0.36 : 0.48).cgColor,
            p.accent.withAlphaComponent(0.22).cgColor,
            p.accent.withAlphaComponent(0).cgColor
        ]
        scanBeam.locations = [0, 0.40, 0.50, 0.60, 1]
        scanClip.addSublayer(scanBeam)
        reticleRoot.addSublayer(scanClip)
        scanSpan = (from: -bandW * 0.55, to: fw + bandW * 0.55)

        // 四个 L 形精密取景角标
        let corners = CAShapeLayer()
        let cp = CGMutablePath()
        // 左下
        cp.move(to: CGPoint(x: 0, y: corner)); cp.addLine(to: .zero); cp.addLine(to: CGPoint(x: corner, y: 0))
        // 右下
        cp.move(to: CGPoint(x: fw - corner, y: 0)); cp.addLine(to: CGPoint(x: fw, y: 0)); cp.addLine(to: CGPoint(x: fw, y: corner))
        // 右上
        cp.move(to: CGPoint(x: fw, y: fh - corner)); cp.addLine(to: CGPoint(x: fw, y: fh)); cp.addLine(to: CGPoint(x: fw - corner, y: fh))
        // 左上
        cp.move(to: CGPoint(x: corner, y: fh)); cp.addLine(to: CGPoint(x: 0, y: fh)); cp.addLine(to: CGPoint(x: 0, y: fh - corner))
        corners.path = cp
        corners.fillColor = nil
        corners.strokeColor = p.accent.cgColor
        corners.lineWidth = 2.1
        corners.lineCap = .round
        corners.lineJoin = .round
        if dark {
            corners.shadowColor = p.accent.cgColor
            corners.shadowOpacity = 0.55
            corners.shadowRadius = 6
            corners.shadowOffset = .zero
        }
        reticleRoot.addSublayer(corners)

        // 中心十字准星
        let cross = CAShapeLayer()
        let xp = CGMutablePath()
        xp.move(to: CGPoint(x: fw / 2 - 7, y: fh / 2)); xp.addLine(to: CGPoint(x: fw / 2 + 7, y: fh / 2))
        xp.move(to: CGPoint(x: fw / 2, y: fh / 2 - 7)); xp.addLine(to: CGPoint(x: fw / 2, y: fh / 2 + 7))
        cross.path = xp
        cross.strokeColor = p.accent.withAlphaComponent(0.62).cgColor
        cross.lineWidth = 1
        reticleRoot.addSublayer(cross)

        // 进入绘境时在框下方显示克制的标识字样
        if !sweep.back {
            let localized = String(localized: "方寸绘境")
            let caption = localized.localizedCaseInsensitiveContains("studio")
                ? localized.uppercased()
                : "\(localized) · STUDIO"
            let label = CATextLayer()
            label.string = NSAttributedString(string: caption, attributes: [
                .font: NSFont.monospacedSystemFont(ofSize: 10.5, weight: .medium),
                .foregroundColor: p.subtext,
                .kern: 1.2
            ])
            label.alignmentMode = .center
            label.contentsScale = scale
            label.frame = CGRect(x: -40, y: -26, width: fw + 80, height: 16)
            reticleRoot.addSublayer(label)
        }

        root.addSublayer(reticleRoot)
    }

    /// soft 为底色和星云，否则为点阵、基准线和刻度
    private func renderStarMapImage(size: CGSize, scale: CGFloat, soft: Bool, palette p: Palette, dark: Bool) -> CGImage? {
        let pxW = Int((size.width * scale).rounded(.up))
        let pxH = Int((size.height * scale).rounded(.up))
        guard pxW > 0, pxH > 0,
              let colorSpace = CGColorSpace(name: CGColorSpace.sRGB),
              let ctx = CGContext(
                  data: nil,
                  width: pxW,
                  height: pxH,
                  bitsPerComponent: 8,
                  bytesPerRow: 0,
                  space: colorSpace,
                  bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue
              )
        else { return nil }

        ctx.scaleBy(x: scale, y: scale)
        let w = size.width, h = size.height
        let cx = w / 2, cy = h / 2

        // 1. 光学暗角底板
        if soft, let grad = CGGradient(
            colorsSpace: colorSpace,
            colors: [p.panelCenter.cgColor, p.panelOuter.cgColor] as CFArray,
            locations: [0, 1]
        ) {
            ctx.drawRadialGradient(
                grad,
                startCenter: CGPoint(x: cx, y: cy),
                startRadius: 10,
                endCenter: CGPoint(x: cx, y: cy),
                endRadius: max(w, h) * 0.72,
                options: [.drawsBeforeStartLocation, .drawsAfterEndLocation]
            )
        }

        // 2. 右上 / 左下双色微光星云
        func drawGlow(center: CGPoint, radius: CGFloat, color: NSColor, alpha: CGFloat) {
            guard let g = CGGradient(
                colorsSpace: colorSpace,
                colors: [color.withAlphaComponent(alpha).cgColor, color.withAlphaComponent(0).cgColor] as CFArray,
                locations: [0, 1]
            ) else { return }
            ctx.drawRadialGradient(g, startCenter: center, startRadius: 0, endCenter: center, endRadius: radius, options: [])
        }
        if soft {
            drawGlow(center: CGPoint(x: w * 0.80, y: h * 0.82), radius: w * 0.56, color: p.accent, alpha: dark ? 0.17 : 0.13)
            drawGlow(center: CGPoint(x: w * 0.18, y: h * 0.16), radius: w * 0.50, color: p.cyan, alpha: dark ? 0.11 : 0.11)
            return ctx.makeImage()
        }

        // 3. 中心渐亮、向边缘淡出的 18pt 精密星图点阵
        let step = DotWipe.step
        let maxDist = hypot(w * 0.52, h * 0.52)
        let peakAlpha: CGFloat = dark ? 0.24 : 0.20
        var x = (w.truncatingRemainder(dividingBy: step)) / 2
        while x < w {
            var y = (h.truncatingRemainder(dividingBy: step)) / 2
            while y < h {
                let d = hypot(x - cx, y - cy) / maxDist
                let a = max(0.03, 1 - d * 0.82) * peakAlpha
                ctx.setFillColor(p.accent.withAlphaComponent(a).cgColor)
                ctx.fill(CGRect(x: x - 0.8, y: y - 0.8, width: 1.6, height: 1.6))
                y += step
            }
            x += step
        }

        // 4. 极细构图延伸基准线（水平 + 垂直，向四周渐隐）
        func drawAxisLine(rect: CGRect, start: CGPoint, end: CGPoint, midAlpha: CGFloat, peak: CGFloat) {
            ctx.saveGState()
            ctx.clip(to: rect)
            if let g = CGGradient(
                colorsSpace: colorSpace,
                colors: [
                    p.accent.withAlphaComponent(0).cgColor,
                    p.accent.withAlphaComponent(midAlpha).cgColor,
                    p.accent.withAlphaComponent(peak).cgColor,
                    p.accent.withAlphaComponent(midAlpha).cgColor,
                    p.accent.withAlphaComponent(0).cgColor
                ] as CFArray,
                locations: [0, 0.25, 0.5, 0.75, 1]
            ) {
                ctx.drawLinearGradient(g, start: start, end: end, options: [])
            }
            ctx.restoreGState()
        }
        drawAxisLine(
            rect: CGRect(x: 0, y: cy - 0.5, width: w, height: 1),
            start: CGPoint(x: 0, y: cy),
            end: CGPoint(x: w, y: cy),
            midAlpha: dark ? 0.11 : 0.13,
            peak: dark ? 0.18 : 0.20
        )
        drawAxisLine(
            rect: CGRect(x: cx - 0.5, y: 0, width: 1, height: h),
            start: CGPoint(x: cx, y: 0),
            end: CGPoint(x: cx, y: h),
            midAlpha: dark ? 0.10 : 0.12,
            peak: dark ? 0.15 : 0.17
        )

        // 5. 四边相机取景器微刻度尺 + 四角小十字校准点
        ctx.setStrokeColor(p.accent.withAlphaComponent(dark ? 0.22 : 0.26).cgColor)
        ctx.setLineWidth(1)
        let tickSpan: CGFloat = 32
        for i in -5...5 {
            let tx = cx + CGFloat(i) * tickSpan
            let len: CGFloat = i == 0 ? 7 : 3.5
            ctx.move(to: CGPoint(x: tx, y: 16)); ctx.addLine(to: CGPoint(x: tx, y: 16 + len))
            ctx.move(to: CGPoint(x: tx, y: h - 16)); ctx.addLine(to: CGPoint(x: tx, y: h - 16 - len))
        }
        for i in -3...3 {
            let ty = cy + CGFloat(i) * tickSpan
            let len: CGFloat = i == 0 ? 7 : 3.5
            ctx.move(to: CGPoint(x: 18, y: ty)); ctx.addLine(to: CGPoint(x: 18 + len, y: ty))
            ctx.move(to: CGPoint(x: w - 18, y: ty)); ctx.addLine(to: CGPoint(x: w - 18 - len, y: ty))
        }
        let pad: CGFloat = 28
        for pt in [CGPoint(x: pad, y: pad), CGPoint(x: w - pad, y: pad), CGPoint(x: pad, y: h - pad), CGPoint(x: w - pad, y: h - pad)] {
            ctx.move(to: CGPoint(x: pt.x - 3.5, y: pt.y)); ctx.addLine(to: CGPoint(x: pt.x + 3.5, y: pt.y))
            ctx.move(to: CGPoint(x: pt.x, y: pt.y - 3.5)); ctx.addLine(to: CGPoint(x: pt.x, y: pt.y + 3.5))
        }
        ctx.strokePath()

        return ctx.makeImage()
    }

    func cover() {
        let w = bounds.width, h = bounds.height
        guard w > 0, h > 0 else { return }
        let dur = sweep.covering
        let hold = sweep.holding
        let halfH = h / 2 + 1

        // 1. 上下幕布向中线合拢
        for mask in [topMask, bottomMask] {
            let grow = CABasicAnimation(keyPath: "bounds.size.height")
            grow.fromValue = 0.0
            grow.toValue = halfH
            play(grow, on: mask, for: dur, curve: Self.coverCurve)
            disableActions { mask.bounds.size.height = halfH }
        }

        // 前沿微光线跟随合拢并淡出
        for (edge, fromY) in [(topEdgeGlow, h), (bottomEdgeGlow, 0.0)] {
            let move = CABasicAnimation(keyPath: "position.y")
            move.fromValue = fromY
            move.toValue = h / 2
            play(move, on: edge, for: dur, curve: Self.coverCurve)

            let fade = CAKeyframeAnimation(keyPath: "opacity")
            fade.values = [0.0, 0.9, 0.75, 0.0]
            fade.keyTimes = [0, 0.15, 0.85, 1]
            play(fade, on: edge, for: dur + 0.04, curve: Self.coverCurve)
            disableActions {
                edge.position.y = h / 2
                edge.opacity = 0
            }
        }

        // 两条星图扫弧贯穿全程匀速微旋。换页要停多久说不准，时长留足，免得半路转完跳回原位
        let spinning = (dur + hold + sweep.leaving) * 5
        for (arc, angle) in [(upperArc, 0.4), (lowerArc, -0.3)] {
            let spin = CABasicAnimation(keyPath: "transform.rotation.z")
            spin.fromValue = 0.0
            spin.toValue = angle
            play(spin, on: arc, for: spinning, curve: CAMediaTimingFunction(name: .linear))
            disableActions { arc.transform = CATransform3DMakeRotation(angle, 0, 0, 1) }
        }

        // 2. 取景角标淡入并微收对焦（紧接在 cover 后的对焦与扫光也预先排进 CA，换页停顿时照常流畅）
        let retFade = CABasicAnimation(keyPath: "opacity")
        retFade.fromValue = 0.0
        retFade.toValue = 1.0
        play(retFade, on: reticleRoot, for: dur * 0.65, after: dur * 0.30, curve: Self.coverCurve)

        let retScale = CAKeyframeAnimation(keyPath: "transform.scale")
        retScale.values = [1.15, 1.03, 0.98]
        retScale.keyTimes = [0, NSNumber(value: dur / (dur + hold)), 1]
        retScale.timingFunctions = [Self.coverCurve, Self.focusCurve]
        play(retScale, on: reticleRoot, for: dur + hold, curve: Self.coverCurve)
        disableActions {
            reticleRoot.opacity = 1
            reticleRoot.transform = CATransform3DMakeScale(0.98, 0.98, 1)
        }

        // 高斯柔光掠过取景框
        let scan = CABasicAnimation(keyPath: "position.x")
        scan.fromValue = scanSpan.from
        scan.toValue = scanSpan.to
        play(scan, on: scanBeam, for: max(0.14, hold + 0.06), after: max(0, dur - 0.02), curve: Self.focusCurve)
        disableActions { scanBeam.position.x = scanSpan.to }
    }

    func leave() {
        guard !left else { return }
        left = true
        let w = bounds.width, h = bounds.height
        guard w > 0, h > 0 else { return }
        let dur = sweep.leaving

        // 1. 切换为 evenOdd 视口挖空遮罩，沿 easeInOutCubic 采样 24 帧从中心无缝撑开
        let steps = 24
        var maskPaths: [CGPath] = []
        var strokePaths: [CGPath] = []
        maskPaths.reserveCapacity(steps + 1)
        strokePaths.reserveCapacity(steps + 1)

        for i in 0...steps {
            let t = Double(i) / Double(steps)
            let e = t < 0.5 ? 4 * t * t * t : 1 - pow(-2 * t + 2, 3) / 2
            let holeW = max(2, w * CGFloat(0.01 + 1.11 * e))
            let holeH = max(2, h * CGFloat(0.01 + 1.11 * e))
            let hole = CGRect(x: (w - holeW) / 2, y: (h - holeH) / 2, width: holeW, height: holeH)
            let r = min(min(holeW, holeH) / 2, max(0, CGFloat(18 * (1 - e))))
            let inner = CGPath(roundedRect: hole, cornerWidth: r, cornerHeight: r, transform: nil)
            let outer = CGMutablePath()
            outer.addRect(bounds)
            outer.addPath(inner)
            maskPaths.append(outer)
            strokePaths.append(inner)
        }

        let revealMask = CAShapeLayer()
        revealMask.frame = bounds
        revealMask.fillRule = .evenOdd
        revealMask.fillColor = NSColor.white.cgColor
        revealMask.path = maskPaths.last
        disableActions {
            backdropStage.mask = revealMask
            apertureStroke.path = strokePaths.last
        }

        let openMask = CAKeyframeAnimation(keyPath: "path")
        openMask.values = maskPaths
        openMask.calculationMode = .linear
        play(openMask, on: revealMask, for: dur, curve: CAMediaTimingFunction(name: .linear))

        let bgFade = CABasicAnimation(keyPath: "opacity")
        bgFade.fromValue = 1.0
        bgFade.toValue = 0.65
        play(bgFade, on: backdropStage, for: dur, curve: Self.revealCurve)
        disableActions { backdropStage.opacity = 0.65 }

        // 视口边缘流光同步撑开并渐隐
        let openStroke = CAKeyframeAnimation(keyPath: "path")
        openStroke.values = strokePaths
        openStroke.calculationMode = .linear
        play(openStroke, on: apertureStroke, for: dur, curve: CAMediaTimingFunction(name: .linear))

        let strokeFade = CABasicAnimation(keyPath: "opacity")
        strokeFade.fromValue = 0.88
        strokeFade.toValue = 0.0
        play(strokeFade, on: apertureStroke, for: dur, curve: Self.revealCurve)
        disableActions { apertureStroke.opacity = 0 }

        // 2. 取景角标向外加速撑开并淡出
        let retExpand = CABasicAnimation(keyPath: "transform.scale")
        retExpand.fromValue = 0.98
        retExpand.toValue = 1.95
        play(retExpand, on: reticleRoot, for: dur, curve: Self.revealCurve)

        let retFadeOut = CABasicAnimation(keyPath: "opacity")
        retFadeOut.fromValue = 1.0
        retFadeOut.toValue = 0.0
        play(retFadeOut, on: reticleRoot, for: dur * 0.68, curve: Self.revealCurve)
        disableActions {
            reticleRoot.transform = CATransform3DMakeScale(1.95, 1.95, 1)
            reticleRoot.opacity = 0
        }
    }

    private func play(_ animation: CAPropertyAnimation, on layer: CALayer, for seconds: Double, after delay: Double = 0, curve: CAMediaTimingFunction) {
        animation.duration = seconds
        animation.timingFunction = curve
        animation.beginTime = layer.convertTime(CACurrentMediaTime(), from: nil) + delay
        animation.fillMode = .both
        layer.add(animation, forKey: animation.keyPath)
    }

    private func disableActions(_ block: () -> Void) {
        CATransaction.begin()
        CATransaction.setDisableActions(true)
        block()
        CATransaction.commit()
    }
}
