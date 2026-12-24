import AppKit

/// 文字背后的一圈光
struct TextGlow {
    let color: NSColor
    let size: CGFloat       // pt
    let strength: CGFloat   // 超过 1 的部分再叠一层

    /// 没有颜色就是不发光
    init?(hex: String?, size: Double?, strength: Double?) {
        guard let hex else { return nil }
        color = AppearanceSettings.nsColor(hex: hex, fallback: .white)
        self.size = CGFloat(size ?? AppearanceSettings.glowSizeDefault)
        self.strength = CGFloat(strength ?? 1)
    }

    /// 只画光，不画字：字挪到画布外，影子再挪回来，免得字叠画两遍变粗
    func draw(in ctx: CGContext, scale: CGFloat, width: CGFloat, _ text: () -> Void) {
        let away = width * 2
        for a in [min(strength, 1), strength - 1] where a > 0 {
            ctx.saveGState()
            ctx.setShadow(offset: CGSize(width: away, height: 0), blur: size * scale, color: color.withAlphaComponent(color.alphaComponent * a).cgColor)
            ctx.translateBy(x: -away / scale, y: 0)
            text()
            ctx.restoreGState()
        }
    }
}
