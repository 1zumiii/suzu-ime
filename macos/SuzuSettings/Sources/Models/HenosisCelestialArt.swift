import SwiftUI

// MARK: - Henosis 配色与材质

enum HenosisPalette {
    static let purple = Color(red: 0.545, green: 0.424, blue: 1.0)      // #8B6CFF
    static let purpleSoft = Color(red: 0.784, green: 0.620, blue: 1.0)  // #C89EFF
    static let gold = Color(red: 0.961, green: 0.812, blue: 0.529)      // #F5CF87
    /// 权重条上协同模型那一段，与基础模型的主题色错开
    static func partner(_ scheme: ColorScheme) -> Color {
        scheme == .dark ? Color(red: 0.44, green: 0.72, blue: 0.95) : Color(red: 0.69, green: 0.55, blue: 0.88)
    }
    static let goldDeep = Color(red: 0.902, green: 0.725, blue: 0.416)  // #E6B96A

    static func cardBackground(tier: InferenceMode, scheme: ColorScheme) -> LinearGradient {
        if scheme == .dark {
            switch tier {
            case .henosis:
                return LinearGradient(
                    stops: [
                        .init(color: Color(red: 44 / 255, green: 34 / 255, blue: 68 / 255).opacity(0.76), location: 0.0),
                        .init(color: Color(red: 25 / 255, green: 23 / 255, blue: 38 / 255).opacity(0.90), location: 0.55),
                        .init(color: Color(red: 43 / 255, green: 35 / 255, blue: 28 / 255).opacity(0.62), location: 1.0),
                    ],
                    startPoint: .topLeading,
                    endPoint: .bottomTrailing
                )
            case .syzygy:
                return LinearGradient(
                    colors: [
                        Color(red: 40 / 255, green: 33 / 255, blue: 60 / 255).opacity(0.78),
                        Color(red: 26 / 255, green: 24 / 255, blue: 36 / 255).opacity(0.90),
                    ],
                    startPoint: .topLeading,
                    endPoint: .bottomTrailing
                )
            case .single:
                return LinearGradient(
                    colors: [
                        Color.white.opacity(0.05),
                        Color.white.opacity(0.03),
                    ],
                    startPoint: .topLeading,
                    endPoint: .bottomTrailing
                )
            }
        } else {
            switch tier {
            case .henosis:
                return LinearGradient(
                    stops: [
                        .init(color: Color(red: 248 / 255, green: 244 / 255, blue: 255 / 255).opacity(0.92), location: 0.0),
                        .init(color: Color(red: 252 / 255, green: 249 / 255, blue: 242 / 255).opacity(0.95), location: 0.65),
                        .init(color: Color(red: 250 / 255, green: 240 / 255, blue: 222 / 255).opacity(0.88), location: 1.0),
                    ],
                    startPoint: .topLeading,
                    endPoint: .bottomTrailing
                )
            case .syzygy:
                return LinearGradient(
                    colors: [
                        Color(red: 245 / 255, green: 242 / 255, blue: 255 / 255).opacity(0.92),
                        Color.white.opacity(0.88),
                    ],
                    startPoint: .topLeading,
                    endPoint: .bottomTrailing
                )
            case .single:
                return LinearGradient(
                    colors: [Color.white.opacity(0.86), Color.white.opacity(0.78)],
                    startPoint: .topLeading,
                    endPoint: .bottomTrailing
                )
            }
        }
    }

    static func cardBorder(tier: InferenceMode, scheme: ColorScheme) -> Color {
        if scheme == .dark {
            switch tier {
            case .henosis: return Color(red: 238 / 255, green: 200 / 255, blue: 130 / 255).opacity(0.28)
            case .syzygy: return Color(red: 154 / 255, green: 126 / 255, blue: 255 / 255).opacity(0.24)
            case .single: return Color.white.opacity(0.10)
            }
        } else {
            switch tier {
            case .henosis: return Color(red: 206 / 255, green: 158 / 255, blue: 72 / 255).opacity(0.35)
            case .syzygy: return SyzygyTheme.accent.opacity(0.25)
            case .single: return Color.black.opacity(0.08)
            }
        }
    }

    static func badgeColor(tier: InferenceMode, scheme: ColorScheme) -> Color {
        switch tier {
        case .henosis:
            return scheme == .dark ? gold : Color(red: 0.72, green: 0.49, blue: 0.12)
        case .syzygy, .single:
            return scheme == .dark ? Color(red: 0.77, green: 0.70, blue: 1.0) : SyzygyTheme.accent
        }
    }
}

// MARK: - 全卡铺底的天象场景（原初、汇流），与 SyzygyCardArt 同源的精密天文画法

struct HenosisCelestialArt: View {
    let tier: InferenceMode
    @Environment(\.colorScheme) private var scheme
    @Environment(\.accessibilityReduceMotion) private var reduceMotion

    var body: some View {
        TimelineView(.animation(minimumInterval: 1.0 / 24.0, paused: reduceMotion)) { timeline in
            let t = reduceMotion ? 0 : timeline.date.timeIntervalSinceReferenceDate
            Canvas { ctx, size in
                let isDark = scheme == .dark
                let breath = 0.5 + 0.5 * sin(t * (2 * .pi / 5.4))

                switch tier {
                case .single:
                    drawArcheScene(in: &ctx, size: size, isDark: isDark, breath: breath)
                case .syzygy:
                    break   // 由 SyzygyCardArt 负责
                case .henosis:
                    drawHenosisScene(in: &ctx, size: size, isDark: isDark, breath: breath)
                }
            }
        }
        .allowsHitTesting(false)
        .accessibilityHidden(true)
    }

    // MARK: Arche · 原初：一道静谧宏大的地平星弧与孤星晨光

    private func drawArcheScene(in ctx: inout GraphicsContext, size: CGSize, isDark: Bool, breath: Double) {
        let w = size.width
        let h = size.height
        let rect = CGRect(origin: .zero, size: size)
        let fx = w * 0.83
        let fy = h * 0.30

        let r1 = h * 0.96
        let angDeg = -80.0
        let ang = angDeg * .pi / 180
        let c1 = CGPoint(x: fx - r1 * cos(ang), y: fy - r1 * sin(ang))

        // 1. 柔和星紫冷光晕
        let glowR = h * (0.38 + 0.03 * breath)
        let glowCenter = CGPoint(x: fx, y: fy)
        ctx.fill(
            Path(rect),
            with: .radialGradient(
                Gradient(stops: [
                    .init(color: (isDark ? HenosisPalette.purpleSoft : SyzygyTheme.accent).opacity(isDark ? 0.24 : 0.20), location: 0),
                    .init(color: HenosisPalette.purple.opacity(isDark ? 0.09 : 0.08), location: 0.48),
                    .init(color: .clear, location: 1),
                ]),
                center: glowCenter,
                startRadius: 0,
                endRadius: glowR
            )
        )

        // 2. 前景天体柔和剪影
        ctx.drawLayer { planet in
            let pRect = CGRect(x: c1.x - r1, y: c1.y - r1, width: r1 * 2, height: r1 * 2)
            planet.clip(to: Path(ellipseIn: pRect))
            let stops: [Gradient.Stop] = isDark
                ? [
                    .init(color: Color(red: 0.11, green: 0.10, blue: 0.17).opacity(0.36), location: 0),
                    .init(color: Color.clear, location: 1),
                ]
                : [
                    .init(color: Color(red: 0.88, green: 0.90, blue: 0.97).opacity(0.75), location: 0),
                    .init(color: Color.clear, location: 1),
                ]
            planet.fill(
                Path(rect),
                with: .radialGradient(Gradient(stops: stops),
                                      center: CGPoint(x: fx - h * 0.05, y: fy + h * 0.16),
                                      startRadius: 0, endRadius: h * 0.68)
            )
        }

        // 3. 单道地平主弧（宽光晕 + 细亮边）
        let bloom = (isDark ? HenosisPalette.purpleSoft : SyzygyTheme.accent).opacity(isDark ? 0.22 : 0.20)
        strokeConicArc(in: &ctx, center: c1, radius: r1, peakDeg: angDeg, spreadLeft: 32, spreadRight: 24,
                       lineWidth: 3.4, peak: bloom, mid: bloom.opacity(0.32), tail: .clear)

        let peak = isDark ? Color(red: 0.93, green: 0.90, blue: 1.0).opacity(0.86) : SyzygyTheme.accent.opacity(0.85)
        let mid = (isDark ? Color.white : SyzygyTheme.accent).opacity(0.28)
        let tail = (isDark ? Color.white : SyzygyTheme.accent).opacity(0.08)
        strokeConicArc(in: &ctx, center: c1, radius: r1, peakDeg: angDeg, spreadLeft: 72, spreadRight: 36,
                       lineWidth: 1.15, peak: peak, mid: mid, tail: tail)

        // 4. 孤星晨光星核
        let coreR = h * 0.022
        ctx.fill(
            Path(ellipseIn: CGRect(x: fx - coreR, y: fy - coreR, width: coreR * 2, height: coreR * 2)),
            with: .radialGradient(
                Gradient(stops: [
                    .init(color: .white.opacity(0.90), location: 0),
                    .init(color: HenosisPalette.purpleSoft.opacity(0.38), location: 0.55),
                    .init(color: .clear, location: 1),
                ]),
                center: CGPoint(x: fx, y: fy),
                startRadius: 0,
                endRadius: coreR
            )
        )
    }

    // MARK: Henosis · 汇流：三流归元、紫蓝金星轨汇入一轮日食金冕

    private func drawHenosisScene(in ctx: inout GraphicsContext, size: CGSize, isDark: Bool, breath: Double) {
        let w = size.width
        let h = size.height
        let rect = CGRect(origin: .zero, size: size)

        // 汇流核心位于卡片右上四分位，避开左侧标题与下方进度条
        let fx = w * 0.82
        let fy = h * 0.27
        let coronaR = min(h * 0.145, 36)

        // 1. 铺满右半区的紫金日冕大光晕（温柔呼吸）
        let haloR = h * (0.58 + 0.03 * breath)
        ctx.fill(
            Path(rect),
            with: .radialGradient(
                Gradient(stops: isDark
                    ? [
                        .init(color: HenosisPalette.gold.opacity(0.34 + 0.05 * breath), location: 0.0),
                        .init(color: Color(red: 0.85, green: 0.62, blue: 0.44).opacity(0.18), location: 0.26),
                        .init(color: HenosisPalette.purple.opacity(0.14), location: 0.56),
                        .init(color: .clear, location: 1.0),
                    ]
                    : [
                        .init(color: Color(red: 0.96, green: 0.74, blue: 0.36).opacity(0.34), location: 0.0),
                        .init(color: HenosisPalette.purple.opacity(0.12), location: 0.48),
                        .init(color: .clear, location: 1.0),
                    ]),
                center: CGPoint(x: fx, y: fy),
                startRadius: 0,
                endRadius: haloR
            )
        )

        // 2. 三道大尺度汇流弧线（紫 · 基础、冰蓝 · 协同、暖金 · 思虑），共汇于日冕边缘
        //    弧 1：自左下 sweeping 上来（主汇流弧，暖金高光）
        let r1 = h * 0.88
        let ang1Deg = -74.0
        let ang1 = ang1Deg * .pi / 180
        let c1 = CGPoint(x: fx - r1 * cos(ang1), y: fy - r1 * sin(ang1))

        //    弧 2：自上方斜切汇入（协同冰蓝/淡紫流）
        let r2 = h * 0.72
        let ang2Deg = -18.0
        let ang2 = ang2Deg * .pi / 180
        let c2 = CGPoint(x: fx - r2 * cos(ang2), y: fy - r2 * sin(ang2))

        //    弧 3：自右侧/上方回卷汇入（星紫流）
        let r3 = h * 0.56
        let ang3Deg = -132.0
        let ang3 = ang3Deg * .pi / 180
        let c3 = CGPoint(x: fx - r3 * cos(ang3), y: fy - r3 * sin(ang3))

        //    弧 4：远景外围极淡大星环（营造“思虑场”包裹感）
        let outerRingR = coronaR * 2.55
        strokeConicArc(
            in: &ctx,
            center: CGPoint(x: fx, y: fy),
            radius: outerRingR,
            peakDeg: -50,
            spreadLeft: 135,
            spreadRight: 110,
            lineWidth: 0.9,
            peak: (isDark ? HenosisPalette.gold : Color(red: 0.78, green: 0.54, blue: 0.18)).opacity(isDark ? 0.24 : 0.22),
            mid: (isDark ? HenosisPalette.purpleSoft : SyzygyTheme.accent).opacity(0.12),
            tail: .clear
        )

        // 绘制冰蓝协同流与星紫基础流
        let partnerColor = HenosisPalette.partner(isDark ? .dark : .light)
        strokeConicArc(
            in: &ctx, center: c2, radius: r2, peakDeg: ang2Deg, spreadLeft: 66, spreadRight: 14, lineWidth: 1.1,
            peak: (isDark ? Color(red: 0.96, green: 0.88, blue: 0.74) : Color(red: 0.80, green: 0.54, blue: 0.20)).opacity(0.68),
            mid: partnerColor.opacity(isDark ? 0.36 : 0.34),
            tail: partnerColor.opacity(0.08)
        )
        strokeConicArc(
            in: &ctx, center: c3, radius: r3, peakDeg: ang3Deg, spreadLeft: 14, spreadRight: 58, lineWidth: 1.1,
            peak: (isDark ? Color(red: 0.96, green: 0.88, blue: 0.74) : Color(red: 0.80, green: 0.54, blue: 0.20)).opacity(0.68),
            mid: (isDark ? HenosisPalette.purpleSoft : SyzygyTheme.accent).opacity(0.36),
            tail: HenosisPalette.purple.opacity(0.08)
        )

        // 3. 前景大天体柔和剪影，稳住下方光晕层次
        ctx.drawLayer { planet in
            let pRect = CGRect(x: c1.x - r1, y: c1.y - r1, width: r1 * 2, height: r1 * 2)
            planet.clip(to: Path(ellipseIn: pRect))
            let stops: [Gradient.Stop] = isDark
                ? [
                    .init(color: Color(red: 0.11, green: 0.10, blue: 0.17).opacity(0.38), location: 0),
                    .init(color: Color(red: 0.13, green: 0.11, blue: 0.19).opacity(0.18), location: 0.45),
                    .init(color: .clear, location: 1),
                ]
                : [
                    .init(color: Color(red: 0.96, green: 0.93, blue: 0.88).opacity(0.84), location: 0),
                    .init(color: .clear, location: 1),
                ]
            planet.fill(
                Path(rect),
                with: .radialGradient(Gradient(stops: stops),
                                      center: CGPoint(x: fx - h * 0.06, y: fy + h * 0.15),
                                      startRadius: 0, endRadius: h * 0.72)
            )
        }

        // 4. 前景主汇流弧（鎏金宽辉光 + 锐利亮边）
        let rimBloom = (isDark ? HenosisPalette.gold : Color(red: 0.92, green: 0.64, blue: 0.24)).opacity(isDark ? 0.30 : 0.28)
        strokeConicArc(in: &ctx, center: c1, radius: r1, peakDeg: ang1Deg, spreadLeft: 32, spreadRight: 22,
                       lineWidth: 4.0, peak: rimBloom, mid: rimBloom.opacity(0.32), tail: .clear)

        let rimPeak = isDark ? Color(red: 1.0, green: 0.94, blue: 0.82).opacity(0.95) : Color(red: 0.84, green: 0.56, blue: 0.18).opacity(0.92)
        let rimMid = (isDark ? HenosisPalette.gold : Color(red: 0.84, green: 0.58, blue: 0.24)).opacity(0.42)
        let rimTail = (isDark ? HenosisPalette.purpleSoft : SyzygyTheme.accent).opacity(0.14)
        strokeConicArc(in: &ctx, center: c1, radius: r1, peakDeg: ang1Deg, spreadLeft: 74, spreadRight: 36,
                       lineWidth: 1.3, peak: rimPeak, mid: rimMid, tail: rimTail)

        // 5. 日全食「太一金冕环」：中心深邃天体暗核 + 外缘完整鎏金日冕细环 + 钻戒微芒
        let eclipseRect = CGRect(x: fx - coronaR, y: fy - coronaR, width: coronaR * 2, height: coronaR * 2)
        // 环外辉光
        ctx.stroke(
            Path(ellipseIn: eclipseRect),
            with: .color(HenosisPalette.gold.opacity(isDark ? 0.24 : 0.22)),
            lineWidth: 4.5
        )
        // 中心深邃暗核（让环显得像真正的日全食天象，而不是实心大灯泡）
        ctx.fill(
            Path(ellipseIn: eclipseRect),
            with: .radialGradient(
                Gradient(stops: isDark
                    ? [
                        .init(color: Color(red: 0.10, green: 0.09, blue: 0.15).opacity(0.92), location: 0.0),
                        .init(color: Color(red: 0.14, green: 0.12, blue: 0.20).opacity(0.76), location: 0.72),
                        .init(color: HenosisPalette.gold.opacity(0.18), location: 1.0),
                    ]
                    : [
                        .init(color: Color(red: 0.99, green: 0.97, blue: 0.93).opacity(0.92), location: 0.0),
                        .init(color: Color(red: 0.97, green: 0.91, blue: 0.80).opacity(0.72), location: 0.75),
                        .init(color: HenosisPalette.goldDeep.opacity(0.24), location: 1.0),
                    ]),
                center: CGPoint(x: fx, y: fy),
                startRadius: 0,
                endRadius: coronaR
            )
        )
        // 日冕精细金环（conic 渐变，切点处最亮）
        let diamondAngle = -42.0
        strokeConicArc(
            in: &ctx,
            center: CGPoint(x: fx, y: fy),
            radius: coronaR,
            peakDeg: diamondAngle,
            spreadLeft: 175,
            spreadRight: 175,
            lineWidth: 1.35,
            peak: isDark ? Color(red: 1.0, green: 0.97, blue: 0.90).opacity(0.98) : Color(red: 0.86, green: 0.58, blue: 0.18).opacity(0.95),
            mid: (isDark ? HenosisPalette.gold : Color(red: 0.84, green: 0.60, blue: 0.24)).opacity(0.55),
            tail: (isDark ? HenosisPalette.purpleSoft : SyzygyTheme.accent).opacity(0.22)
        )

        // 6. 日食环上的「钻戒」切线微芒
        let dRad = diamondAngle * .pi / 180
        let dx = fx + coronaR * cos(dRad)
        let dy = fy + coronaR * sin(dRad)
        ctx.drawLayer { glint in
            glint.translateBy(x: dx, y: dy)
            glint.rotate(by: .degrees(diamondAngle + 90))
            glint.scaleBy(x: 2.0, y: 0.68)
            let gr = h * 0.032
            glint.fill(
                Path(ellipseIn: CGRect(x: -gr, y: -gr, width: gr * 2, height: gr * 2)),
                with: .radialGradient(
                    Gradient(stops: [
                        .init(color: Color.white.opacity(isDark ? 0.94 : 0.98), location: 0),
                        .init(color: HenosisPalette.gold.opacity(0.45), location: 0.42),
                        .init(color: .clear, location: 1),
                    ]),
                    center: .zero,
                    startRadius: 0,
                    endRadius: gr
                )
            )
        }
    }

    private func strokeConicArc(
        in ctx: inout GraphicsContext,
        center: CGPoint,
        radius: CGFloat,
        peakDeg: Double,
        spreadLeft: Double,
        spreadRight: Double,
        lineWidth: CGFloat,
        peak: Color,
        mid: Color,
        tail: Color
    ) {
        let fl = min(spreadLeft / 360.0, 0.495)
        let fr = min(spreadRight / 360.0, 0.495)
        let clear = tail.opacity(0)
        let grad = Gradient(stops: [
            .init(color: clear, location: 0.0),
            .init(color: clear, location: max(0.001, 0.5 - fl)),
            .init(color: tail, location: 0.5 - fl * 0.58),
            .init(color: mid, location: 0.5 - fl * 0.24),
            .init(color: peak, location: 0.5),
            .init(color: mid, location: 0.5 + fr * 0.24),
            .init(color: tail, location: 0.5 + fr * 0.58),
            .init(color: clear, location: min(0.999, 0.5 + fr)),
            .init(color: clear, location: 1.0),
        ])
        let circle = Path(ellipseIn: CGRect(x: center.x - radius, y: center.y - radius, width: radius * 2, height: radius * 2))
        ctx.stroke(
            circle,
            with: .conicGradient(grad, center: center, angle: .degrees(peakDeg - 180)),
            style: StrokeStyle(lineWidth: lineWidth, lineCap: .round)
        )
    }
}

// MARK: - 汇流的流光条

struct HenosisFlowBar: View {
    var progress: Double = 1.0
    var height: CGFloat = 7
    @Environment(\.accessibilityReduceMotion) private var reduceMotion

    /// 一段紫 → 淡紫 → 金 → 紫，首尾同色，连着铺两段就能无缝循环
    private static let stops: [Gradient.Stop] = {
        let colors = [HenosisPalette.purple, HenosisPalette.purpleSoft, HenosisPalette.gold,
                      Color(red: 0.655, green: 0.545, blue: 0.980), HenosisPalette.purple]
        return (0..<2).flatMap { tile in
            colors.enumerated().map { .init(color: $1, location: (Double(tile) + Double($0) / 4) / 2) }
        }
    }()

    var body: some View {
        TimelineView(.animation(minimumInterval: 1.0 / 30.0, paused: reduceMotion)) { timeline in
            let phase = reduceMotion ? 0 : (timeline.date.timeIntervalSinceReferenceDate / 6).truncatingRemainder(dividingBy: 1)
            Canvas { ctx, size in
                let w = size.width
                ctx.fill(Path(roundedRect: CGRect(origin: .zero, size: size), cornerRadius: size.height / 2),
                         with: .color(.primary.opacity(0.10)))
                let fill = CGRect(x: 0, y: 0, width: w * min(max(progress, 0), 1), height: size.height)
                // 一段与整条等宽，任何时刻都能看到完整的紫金过渡
                let start = -CGFloat(phase) * w
                ctx.fill(Path(roundedRect: fill, cornerRadius: size.height / 2),
                         with: .linearGradient(Gradient(stops: Self.stops),
                                               startPoint: CGPoint(x: start, y: 0),
                                               endPoint: CGPoint(x: start + w * 2, y: 0)))
            }
        }
        .frame(height: height)
        .accessibilityHidden(true)
    }
}
