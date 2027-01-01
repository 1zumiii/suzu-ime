import AppKit

/// 绘境画布上可以单独设置的元素；part 是场景里的部件，可以有多个
enum CanvasTarget: Hashable, Sendable {
    case overall, panel, base
    case item, card, highlight, text, highlightText, label, comment, marker      // 候选词；底板和文字在选中时是另一个
    case pages, pagerPlate, pager
    case scene, part(ScenePartID)
    case decor, background, widget, frame
    case nothing      // 点了画布的空白处

    var part: ScenePartID? { if case .part(let p) = self { p } else { nil } }
    var isLight: Bool { part?.kind == .light }

    /// 可以平移的文字用哪一组偏移。两种候选文字共用一组
    var offsetKeys: (x: WritableKeyPath<AppearanceSettings, Double?>, y: WritableKeyPath<AppearanceSettings, Double?>)? {
        switch self {
        case .label: (\.labelOffsetX, \.labelOffsetY)
        case .text, .highlightText: (\.textOffsetX, \.textOffsetY)
        case .comment: (\.commentOffsetX, \.commentOffsetY)
        case .marker: (\.badgeShiftX, \.badgeShiftY)
        case .pager: (\.pagerOffsetX, \.pagerOffsetY)
        default: nil
        }
    }

    /// 没有单独设时跟随别处的几项，“重置”清掉它们
    var ownNumbers: [WritableKeyPath<AppearanceSettings, Double?>] {
        let own: [WritableKeyPath<AppearanceSettings, Double?>] = switch self {
        case .panel: [\.panelPaddingTop, \.panelPaddingRight, \.panelPaddingBottom, \.panelPaddingLeft, \.panelMinWidth, \.panelMaxWidth,
                 \.panelGradientAngle]
        case .item: [\.itemPaddingLeft, \.itemPaddingRight]
        case .highlight: [\.highlightHeight, \.highlightCornerRadius, \.highlightGradientAngle]
        case .text: [\.textGlowSize, \.textGlowStrength]
        case .highlightText: [\.highlightFontSize, \.highlightTextGlowSize, \.highlightTextGlowStrength]
        case .label: [\.labelSpacing]
        case .comment: [\.commentFontSize, \.commentFontWeight, \.commentSpacing]
        case .marker: [\.badgeStroke]
        default: []
        }
        return own + (offsetKeys.map { [$0.x, $0.y] } ?? [])
    }

    var ownStrings: [WritableKeyPath<AppearanceSettings, String?>] {
        switch self {
        case .overall: [\.renderTemplate]
        case .text: [\.textGlowColorHex]
        case .highlightText: [\.highlightTextGlowColorHex]
        case .panel: [\.panelGradientEndHex]
        case .highlight: [\.highlightGradientEndHex]
        case .label: [\.labelFontFamily, \.highlightLabelColorHex]
        case .comment: [\.commentFontFamily, \.highlightCommentColorHex]
        case .marker: [\.markerColorHex, \.highlightMarkerColorHex]
        case .pager: [\.pagerFontFamily]
        default: []
        }
    }

    /// 引擎给的编号（suzu::render::HitKind）对应的元素。Mac 的提示行没有单独的设置，归到底板
    init?(native kind: Int32) {
        switch kind {
        case 1, 7: self = .panel
        case 2: self = .highlight
        case 3: self = .text
        case 4: self = .highlightText
        case 5: self = .label
        case 6: self = .comment
        case 9: self = .pager
        case 10: self = .marker
        case 11: self = .card
        default: return nil
        }
    }
}

/// 引擎给出的场景部件：静止时的中心和半宽半高。坐标以候选框左上角为原点、y 向下，单位 pt。灯光没有大小
struct CanvasPart: Equatable {
    var id: ScenePartID
    var behind = false
    var center: CGPoint
    var half: CGSize = .zero
    var tilt = 0.0            // 光环的倾斜（弧度）和线宽
    var stroke = 0.0
    var sparse = false        // 光环只画出一部分，见 SceneDocument.isSparse
    var anchor = CGRect.zero  // 它所跟随的矩形，拖动时换算比例用
}

/// 画布上一个元素占的位置，坐标同 CanvasPart
struct CanvasRegion: Equatable {
    var target: CanvasTarget
    var rect: CGRect          // 部件是没有倾斜时的外框
    var part: CanvasPart?
    /// 两种状态共用一个元素时，这一处是哪种：序号、注释、标记在选中的候选里，箭头不可翻页。没有状态之分时为 nil
    var state: Bool?

    func contains(_ p: CGPoint, slop: Double) -> Bool {
        guard let part else {
            return p.x >= rect.minX - slop && p.x < rect.maxX + slop && p.y >= rect.minY - slop && p.y < rect.maxY + slop
        }
        guard rect.width > 0, rect.height > 0 else { return false }
        // 部件都是圆或椭圆；光环只有线条附近算点中
        let dx = p.x - rect.midX, dy = p.y - rect.midY, c = cos(part.tilt), s = sin(part.tilt)
        let r = hypot((dx * c + dy * s) / (rect.width / 2), (dy * c - dx * s) / (rect.height / 2))
        if part.id.kind == .ring { return r > 0 && abs(r - 1) * hypot(dx, dy) / r <= part.stroke / 2 + slop }
        return r <= 1 + (part.behind ? 0 : 2 * slop / min(rect.width, rect.height))
    }
}

/// 画布点选：哪些元素在哪里、点到了谁。不依赖界面，便于测试
enum CanvasHit {
    /// 灯光标记的半径
    static let lightRadius = 11.0

    /// 按从下到上的顺序排出全部区域：垫在后面的部件、底板、背景图片、选中框、前面的光晕、光环、文字等、前面的模型、边缘装饰、挂件、灯光标记。
    /// 光环和光晕排在文字下面，免得点字时点到横过的线、点到盖住整个候选框的光；重合的几个环里，整圈的线排在最上面，点到的应当是看得见的那条
    static func compose(native: [CanvasRegion], box: CGSize, background: Bool = false, frames: [CGRect] = [], widget: CGRect? = nil,
                        parts: [CanvasPart] = []) -> [CanvasRegion] {
        func add(_ which: (CanvasPart) -> Bool) -> [CanvasRegion] {
            parts.filter(which).map { p in
                let half = p.id.kind == .light ? CGSize(width: lightRadius, height: lightRadius) : p.half
                return CanvasRegion(target: .part(p.id), rect: CGRect(x: p.center.x - half.width, y: p.center.y - half.height,
                                                                      width: half.width * 2, height: half.height * 2), part: p)
            }
        }
        // 粒子的范围常常就是整个候选框，垫在最下面，点底板和文字时不挡着
        var all = add { $0.id.kind == .particles } + add { $0.behind && $0.id.kind != .light && $0.id.kind != .particles }
        all += native.filter { $0.target == .panel }
        if background { all.append(CanvasRegion(target: .background, rect: CGRect(origin: .zero, size: box))) }
        all += native.filter { $0.target == .card }
        all += native.filter { $0.target == .highlight }
        all += native.filter { $0.target == .base }
        all += add { !$0.behind && $0.id.kind == .halo }
        all += add { !$0.behind && $0.id.kind == .ring && $0.sparse }
        all += add { !$0.behind && $0.id.kind == .ring && !$0.sparse }
        // 示例是第一页，左边的箭头不可翻页
        let chosen = native.first { $0.target == .highlight }?.rect, left = native.filter { $0.target == .pager }.map(\.rect.minX).min()
        all += native.filter { ![.panel, .card, .highlight, .base].contains($0.target) }.map {
            var r = $0
            switch r.target {
            case .label, .comment, .marker: r.state = chosen.map { $0.minX <= r.rect.midX && r.rect.midX < $0.maxX }
            case .pager: r.state = r.rect.minX == left
            default: break
            }
            return r
        }
        all += add { !$0.behind && ($0.id.kind == .model || $0.id.kind == .sprite) }
        all += frames.map { CanvasRegion(target: .frame, rect: $0) }
        if let widget { all.append(CanvasRegion(target: .widget, rect: widget)) }
        return all + add { $0.id.kind == .light }
    }

    /// 这一点上的元素，最上面的在前，不重复。slop 是小元素四周放宽的距离；lights 为 false 时灯光标记没有显示，不算
    static func at(_ regions: [CanvasRegion], _ p: CGPoint, slop: Double, lights: Bool = true) -> [CanvasTarget] {
        var hits: [CanvasTarget] = []
        for r in regions.reversed() where lights || !r.target.isLight {
            let small = ![.panel, .card, .highlight, .base, .background].contains(r.target)
            if r.contains(p, slop: small ? slop : 0), !hits.contains(r.target) { hits.append(r.target) }
        }
        return hits
    }

    /// 这一点上的某个元素是哪种状态
    static func state(_ regions: [CanvasRegion], _ p: CGPoint, of target: CanvasTarget, slop: Double) -> Bool? {
        regions.last { $0.target == target && $0.contains(p, slop: slop) }?.state
    }

    /// 这次点击选中谁。again 是紧接着在同一处又点了一次：往下选一层，到底后回到最上面。
    /// 否则选最上面的；但已选中的部件也在这里、又和最上面的同类时保持不变，免得调完参数点回来却换成了另一个环
    static func pick(_ hits: [CanvasTarget], current: CanvasTarget, again: Bool) -> CanvasTarget {
        if again {
            guard let i = hits.firstIndex(of: current), i + 1 < hits.count else { return hits[0] }
            return hits[i + 1]
        }
        if let kind = current.part?.kind, hits[0].part?.kind == kind, hits.contains(current) { return current }
        return hits[0]
    }
}

/// 绘境画布的视口：缩放倍数和候选框在画布上的位置，100% 是候选框的实际大小，坐标 y 向下。
/// “适应窗口”时按候选框的大小放大或缩小，连同伸出去的部件一起居中，光影不参与计算；缩放或平移过之后由用户决定，
/// 画布变大变小时位置相对画布中心不变。规则与 Windows 相同
struct CanvasViewport: Equatable {
    static let range = 0.25...4.0
    private static let keep = 48.0   // 平移到头时，候选框至少还露出这么多
    private static let fitWidth = 0.84   // 适应窗口时，候选框最多占画布宽度的这么多
    private static let fitWhole = 0.92   // 连同两边伸出去的部件，最多占这么多
    private static let fitGap = 72.0     // 上下各留这么高，避开画布上的工具栏和按钮
    private static let fitEdge = 24.0    // 上下伸出去的部件离画布边缘至少这么远
    private static let sharp = 2.0       // 最多按两倍出图，适应窗口也不放得更大

    private(set) var isFit = true
    private(set) var zoom = 1.0
    /// 候选框中心相对画布中心的偏移
    private(set) var offset = CGPoint.zero
    private var fitScale = 1.0

    /// 按几倍出图：跟着缩放走，文字才清楚；最多两倍，再大就拉伸，免得动画跟不上。按 0.25 一档，连续缩放时不必每一下都换尺寸
    var renderScale: Double { isFit ? fitScale : Self.step(zoom) }
    private static func step(_ zoom: Double) -> Double { ((zoom * 4 - 1e-6).rounded(.up) / 4).clamped(to: 1...sharp) }

    mutating func fit() { isFit = true }

    /// 缩放到指定倍数，候选框回到正中
    mutating func setZoom(_ z: Double) {
        isFit = false
        zoom = z.clamped(to: Self.range)
        offset = .zero
    }

    /// 以 p（相对画布中心）为不动点缩放
    mutating func zoom(by factor: Double, at p: CGPoint) {
        let next = (zoom * factor).clamped(to: Self.range)
        offset = CGPoint(x: p.x - (p.x - offset.x) * next / zoom, y: p.y - (p.y - offset.y) * next / zoom)
        zoom = next
        isFit = false
    }

    mutating func pan(dx: Double, dy: Double) {
        offset.x += dx
        offset.y += dy
        isFit = false
    }

    /// 候选框左上角在画布上的位置。solid 是连同伸出去的部件在内的范围，相对候选框左上角；光影不算在内。backing 是屏幕缩放
    mutating func place(in stage: CGSize, box: CGSize, solid: CGRect, backing: Double) -> CGPoint {
        if isFit {
            let all = solid.union(CGRect(origin: .zero, size: box))
            zoom = min(Self.sharp, stage.width * Self.fitWidth / box.width, stage.width * Self.fitWhole / all.width,
                       max(40, stage.height - Self.fitGap * 2) / box.height, max(40, stage.height - Self.fitEdge * 2) / all.height)
            offset = CGPoint(x: (box.width / 2 - all.midX) * zoom, y: (box.height / 2 - all.midY) * zoom)
            // 换出图倍数后候选框的大小会取整，倍数随之微动；在档位边上不来回换
            if zoom > fitScale + 0.02 || zoom < fitScale - 0.27 { fitScale = Self.step(zoom) }
        } else {
            func reach(_ room: Double, _ length: Double) -> Double { room / 2 + max(0, length / 2 - Self.keep) }
            let x = reach(stage.width, box.width * zoom), y = reach(stage.height, box.height * zoom)
            offset = CGPoint(x: offset.x.clamped(to: -x...x), y: offset.y.clamped(to: -y...y))
        }
        // 对齐物理像素，文字才不会发虚
        return CGPoint(x: ((stage.width / 2 + offset.x - box.width * zoom / 2) * backing).rounded() / backing,
                       y: ((stage.height / 2 + offset.y - box.height * zoom / 2) * backing).rounded() / backing)
    }
}

/// 卡片里的小预览：全部画面都放得下，只缩小不放大
enum CanvasThumbnail {
    private static let gap = 20.0    // 画面离边缘至少这么远

    /// 候选框左上角的位置和倍数。content 是全部画面相对候选框左上角的范围，backing 是屏幕缩放
    static func place(in stage: CGSize, box: CGSize, content: CGRect, backing: Double) -> (origin: CGPoint, zoom: Double) {
        let zoom = min(1, max(40, stage.width - gap * 2) / content.width, max(40, stage.height - gap * 2) / content.height)
        // 候选框居中；四周的光影放不下时整体挪一点
        func start(_ room: Double, _ length: Double, _ from: Double, _ all: Double) -> Double {
            let low = room - gap - all * zoom
            let edge = (room / 2 - (length / 2 - from) * zoom).clamped(to: min(gap, low)...max(gap, low))
            return ((edge - from * zoom) * backing).rounded() / backing
        }
        return (CGPoint(x: start(stage.width, box.width, content.minX, content.width), y: start(stage.height, box.height, content.minY, content.height)), zoom)
    }
}
