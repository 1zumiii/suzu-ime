import AppKit
import CoreText

struct CandidatePage: Equatable, Sendable {
    struct Row: Equatable, Sendable {
        let text: String
        let comment: String?
        let label: String?
    }

    let rows: [Row]
    let highlighted: Int
    let number: Int
    let last: Bool
}

/// 候选框里能点的东西
enum CandidateAction: Equatable {
    case select(Int), previous, next
}

/// 一次排版的结果。坐标为物理像素、y 向下，原点在候选框左上角
struct CandidateLayout: @unchecked Sendable {
    struct Text {
        let string: NSAttributedString
        let origin: CGPoint        // 基线起点
        let selected: Bool
        let clipped: Bool          // 属于候选列表，只在可见范围内画
        let hasAttachment: Bool
        var part: Part?            // 注释和标记分成两份，各自平移
        var rect = CGRect.zero     // 分成两份的各占哪里，点选用
        var dry: NSAttributedString?, wet: NSAttributedString?   // 候选没选中、选中时的样子，场景接管文字时才有
        var node: TextNode?        // 按哪种文字取样式，拼音行没有
        var dim = false            // 翻不动的箭头
    }
    enum Part { case comment, marker }
    struct Highlight {
        let rect: CGRect; let radius: CGFloat; let color: NSColor
        var gradient: PanelGradient?
        var sheen = false
        var gloss = false        // 上半截的反光，浅色底上才有
    }
    /// 底板。圆角为像素，由排版模板决定；flat 为极简模板，不画描边和阴影
    struct Panel { var radius: CGFloat; var opacity: CGFloat = 1; var flat = false }
    /// 独立卡片模板里没选中的候选
    struct Card { let rect: CGRect; let radius: CGFloat; let color: NSColor; let lineWidth: CGFloat? }

    let scale: CGFloat
    let size: CGSize               // 候选框大小
    private(set) var texts: [Text]
    let highlight: Highlight?
    var panel = Panel(radius: 0)
    var cards: [Card] = []
    let viewport: CGRect
    let rowsWidth: CGFloat
    let cells: [CGRect]
    let list: RenderList
    let isNotice: Bool
    var pager = Pager()
    var glows: TextGlows?
    /// 翻页格的宽度和两格的间距（pt）。箭头变大时格子一起变大
    struct Pager { var cell: CGFloat = 12; var spacing: CGFloat = 2 }
    var pointSize: CGSize { CGSize(width: size.width / scale, height: size.height / scale) }
}

/// 两个颜色的线性渐变。角度 0 向右、90 向下，两端落在矩形边上，与 Windows 一致
struct PanelGradient {
    let from: NSColor, to: NSColor
    let angle: Double

    init(from: NSColor, to: NSColor, angle: Double) { self.from = from; self.to = to; self.angle = angle }

    init?(from: String, to: String?, angle: Double) {
        guard let to else { return nil }
        let start = AppearanceSettings.nsColor(hex: from, fallback: .white)
        self.init(from: start, to: AppearanceSettings.nsColor(hex: to, fallback: start), angle: angle)
    }

    /// 起点和终点，单位坐标，y 向上
    var ends: (start: CGPoint, end: CGPoint) {
        let a = angle * .pi / 180, x = cos(a) / 2, y = sin(a) / 2
        return (CGPoint(x: 0.5 - x, y: 0.5 + y), CGPoint(x: 0.5 + x, y: 0.5 - y))
    }

    /// 填满当前的裁切范围；r 的 y 向上
    func fill(_ r: CGRect, in ctx: CGContext) {
        guard let g = CGGradient(colorsSpace: CGColorSpace(name: CGColorSpace.sRGB), colors: [from.cgColor, to.cgColor] as CFArray, locations: nil) else { return }
        let e = ends
        func at(_ p: CGPoint) -> CGPoint { CGPoint(x: r.minX + p.x * r.width, y: r.minY + p.y * r.height) }
        ctx.drawLinearGradient(g, start: at(e.start), end: at(e.end), options: [.drawsBeforeStartLocation, .drawsAfterEndLocation])
    }
}

/// 核心排版结果的副本，场景渲染和点选用
final class RenderList: @unchecked Sendable {
    let handle: OpaquePointer
    init(_ handle: OpaquePointer) { self.handle = handle }
    deinit { suzu_render_list_destroy(handle) }
}

/// 由外观和场景得出的字体与配色
struct CandidateStyle: @unchecked Sendable {
    let settings: AppearanceSettings
    let scene: SceneTheme?
    let textFont: NSFont, highlightFont: NSFont, labelFont: NSFont, commentFont: NSFont, pagerFont: NSFont
    let config: SuzuRenderBuildConfig
    let marker: SuzuRenderRgba, pagerColor: SuzuRenderRgba
    let selectedMarker: SuzuRenderRgba?   // 没有单独设时同选中的注释
    let pager: CandidateLayout.Pager
    let glows: TextGlows
    let disabledPager: SuzuRenderRgba?    // 没有单独设时是箭头颜色的一半不透明度
    let pagerLift: CGFloat          // 箭头按行高居中时字号越大越往下沉，抬高这么多（pt）与默认大小持平

    init(_ s: AppearanceSettings, scene: SceneTheme?) {
        settings = s
        self.scene = scene
        textFont = s.resolvedTextFont()
        highlightFont = s.resolvedHighlightFont()
        labelFont = s.resolvedLabelFont()
        commentFont = s.resolvedCommentFont()
        pagerFont = s.resolvedPagerFont()
        glows = TextGlows(s)
        pagerLift = Self.drop(pagerFont) - Self.drop(.systemFont(ofSize: 14, weight: .medium))
        pager = .init(cell: CGFloat(s.pagerFontSize) * 12 / 14, spacing: CGFloat(s.pagerSpacing))

        func gray(_ v: UInt8) -> SuzuRenderRgba { SuzuRenderRgba(r: v, g: v, b: v, a: 255) }
        var c = SuzuRenderBuildConfig()
        suzu_render_default_config(&c)
        c.show_comment = 1; c.comment_verbatim = 1
        c.show_pager = s.showPagination ? 1 : 0
        c.template_kind = CandidateTemplate(rawValue: s.renderTemplate ?? "")?.kind ?? 0
        c.shadow_mode = 0; c.border_width_pt = 0; c.decorations_enabled = 0   // 这几样由 CandidateSurface 的图层画
        c.font_size_pt = Float(s.fontSize)
        c.label_font_size_pt = Float(s.labelFontSize)
        c.comment_font_size_pt = Float(s.commentFontSize ?? s.labelFontSize)
        c.highlight_font_size_pt = Float(s.highlightFontSize ?? 0)
        c.font_weight = 400; c.label_weight = 400
        c.highlight_weight = 700                      // 只用来区分选中与否，字重已在字体里
        c.corner_radius_pt = Float(s.cornerRadius)
        c.item_height_pt = Float(s.itemHeight); c.item_height_fixed = 1
        c.item_padding_x_pt = Float(s.itemPaddingX)
        c.item_gap_pt = Float(s.itemSpacing)
        c.row_gap_pt = 2
        c.padding_x_pt = Float(s.panelPaddingX); c.padding_y_pt = Float(s.panelPaddingY)
        c.padding_left_pt = Float(s.panelPaddingLeft ?? -1); c.padding_right_pt = Float(s.panelPaddingRight ?? -1)
        c.padding_top_pt = Float(s.panelPaddingTop ?? -1); c.padding_bottom_pt = Float(s.panelPaddingBottom ?? -1)
        c.item_padding_left_pt = Float(s.itemPaddingLeft ?? -1); c.item_padding_right_pt = Float(s.itemPaddingRight ?? -1)
        c.hl_corner_radius_pt = Float(s.highlightCornerRadius ?? -1)
        c.hl_height_pt = Float(s.highlightHeight ?? 0)
        c.min_width_pt = Float(s.panelMinWidth ?? 60)
        c.min_height_pt = Float(s.itemHeight + (s.panelPaddingTop ?? s.panelPaddingY) + (s.panelPaddingBottom ?? s.panelPaddingY))
        c.label_rise_pt = 1
        // 间距写在文字的空格里，单独设了就在空格上加减
        c.label_gap_pt = 0; c.comment_gap_pt = 0
        if let own = s.labelSpacing { c.label_gap_pt = Float(own - Self.space(labelFont)) }
        if let own = s.commentSpacing { c.comment_gap_pt = Float(own - Self.space(commentFont)) }
        c.pager_offset_x_pt = Float(s.pagerOffsetX ?? 0); c.pager_offset_y_pt = Float(s.pagerOffsetY ?? 0)
        c.label_offset_x_pt = Float(s.labelOffsetX ?? 0); c.label_offset_y_pt = Float(s.labelOffsetY ?? 0)
        c.text_offset_x_pt = Float(s.textOffsetX ?? 0); c.text_offset_y_pt = Float(s.textOffsetY ?? 0)
        c.comment_offset_x_pt = Float(s.commentOffsetX ?? 0); c.comment_offset_y_pt = Float(s.commentOffsetY ?? 0)
        c.secondary_opacity = 0.85
        c.preedit_height_pt = 18; c.preedit_padding_x_pt = 4; c.preedit_below = 1
        c.pager_cell_width_pt = Float(pager.cell); c.pager_spacing_pt = Float(pager.spacing)
        c.subpixel = 1; c.overflow_scroll = 1

        c.bg_color = SuzuRenderRgba(hex: s.panelBackgroundHex, fallback: gray(255))
        c.hl_bg_color = SuzuRenderRgba(hex: s.highlightBackgroundHex, fallback: SuzuRenderRgba(r: 0, g: 0xB1, b: 0x75, a: 255))
        c.text_color = SuzuRenderRgba(hex: s.textColorHex, fallback: gray(66))
        c.hl_fg_color = SuzuRenderRgba(hex: s.highlightTextColorHex, fallback: gray(255))
        c.label_color = SuzuRenderRgba(hex: s.labelColorShown, fallback: gray(122))
        c.comment_color = SuzuRenderRgba(hex: s.commentColorShown, fallback: gray(153))
        c.preedit_color = c.comment_color
        var arrows = SuzuRenderRgba(hex: s.pagerColorHex, fallback: c.label_color)
        c.marker_color = c.comment_color
        if scene == nil, let own = s.markerColorHex { c.marker_color = SuzuRenderRgba(hex: own, fallback: c.comment_color) }
        if let scene {
            let user = c
            _ = suzu_render_scene_text_colors(scene.handle, &c)
            if !s.sceneCustomColors {
                // 场景没有单独的箭头颜色，用它的序号颜色；场景没指定序号颜色时仍用外观里的
                var p = user
                p.label_color = arrows
                if suzu_render_scene_text_colors(scene.handle, &p) != 0 { arrows = p.label_color }
            } else {
                // 设置里能改的以用户的为准；提示行没有单独的设置，仍用场景的
                if Self.differs(c.comment_color, user.comment_color) { c.marker_color = user.comment_color }
                c.text_color = user.text_color; c.hl_fg_color = user.hl_fg_color
                c.label_color = user.label_color; c.comment_color = user.comment_color
            }
            // 极简模板拿高亮底色写选中文字；普通外观的这个颜色在场景底板上不保证看得清
            c.hl_bg_color = c.text_color
            if let template = scene.template { c.template_kind = template }
        }
        // 用场景自己的配色时，选中的几种颜色也按场景的
        var selected: SuzuRenderRgba?
        if scene == nil || s.sceneCustomColors {
            if let own = s.highlightLabelColorHex { c.hl_label_color = SuzuRenderRgba(hex: own, fallback: c.hl_fg_color); c.has_hl_label_color = 1 }
            if let own = s.highlightMarkerColorHex { selected = SuzuRenderRgba(hex: own, fallback: c.hl_fg_color) }
            if let own = s.highlightCommentColorHex {
                c.hl_comment_color = SuzuRenderRgba(hex: own, fallback: c.hl_fg_color); c.has_hl_comment_color = 1
                if selected == nil {
                    var same = c.hl_fg_color
                    same.a = UInt8((Float(same.a) * c.secondary_opacity).rounded())
                    selected = same
                }
            }
        }
        selectedMarker = selected
        config = c
        marker = c.marker_color
        pagerColor = arrows
        let dimmed = scene == nil || s.sceneCustomColors ? s.nodeStyles?["disabledPagerColorHex"]?.text : nil
        disabledPager = dimmed.map { SuzuRenderRgba(hex: $0, fallback: arrows) }
    }

    /// 序号后面、注释前面的空格有多宽，也就是没有单独设时的间距
    static func space(_ font: NSFont) -> Double { Double((" " as NSString).size(withAttributes: [.font: font]).width) }

    /// 箭头的中心比行的中心低多少
    private static func drop(_ font: NSFont) -> CGFloat {
        let line = CTLineCreateWithAttributedString(NSAttributedString(string: "›", attributes: [.font: font]))
        return (font.ascender + font.descender) / 2 - CTLineGetBoundsWithOptions(line, .useGlyphPathBounds).midY
    }

    private static func differs(_ a: SuzuRenderRgba, _ b: SuzuRenderRgba) -> Bool {
        a.r != b.r || a.g != b.g || a.b != b.b || a.a != b.a
    }
}

/// 用 core/render 排版，文字由 CoreText 测量。只在主线程用
final class CandidateTypesetter {
    private enum Role: UInt8 { case preedit = 0, label, candidate, comment, pager, badge }
    private struct Key: Hashable { let role: UInt8; let selected: Bool; let text: String }
    private struct Measured { let width: CGFloat; let ascent: CGFloat; let descent: CGFloat }

    private let session: OpaquePointer
    private var cache: [Key: Measured] = [:]
    var style: CandidateStyle { didSet { cache.removeAll(keepingCapacity: true) } }

    init?(style: CandidateStyle) {
        guard let s = suzu_render_session_create() else { return nil }
        session = s
        self.style = style
    }

    deinit { suzu_render_session_destroy(session) }

    /// 隐藏时丢掉候选文字
    func forget() { cache.removeAll(keepingCapacity: true) }

    // MARK: 候选

    /// maxWidth 为候选框最宽多少（pt），放不下时按 scrollX 横向滚动
    func layout(_ page: CandidatePage, message: String?, maxWidth: CGFloat, scrollX: CGFloat, scale: CGFloat) -> CandidateLayout? {
        self.scale = scale
        var c = style.config
        c.dpi_scale = Float(scale)
        c.page_no = Int32(page.number)
        c.is_last_page = page.last ? 1 : 0
        c.show_preedit = message == nil ? 0 : 1
        c.max_width_pt = Float(min(maxWidth, CGFloat(style.settings.panelMaxWidth ?? .infinity)))
        c.scroll_x_pt = Float(scrollX)

        // 所有字符串放进一块缓冲，调用期间保持有效
        var pool: [CChar] = []
        func put(_ s: String) -> Int { let at = pool.count; pool.append(contentsOf: s.utf8CString); return at }
        let s = style.settings
        let rows = page.rows.enumerated().map { i, row in
            let shown = row.comment.flatMap { BadgeGlyph.visibleComment($0, text: s.showCommentText, badge: s.showModelBadge) }
            return (put(row.label ?? String(i + 1)), put(row.text), shown.map { put(" " + $0) })
        }
        let suffix = put(" "), previous = put("‹"), next = put("›"), preedit = put(message ?? "")
        var view = SuzuRenderFrameView()
        let ok = pool.withUnsafeBufferPointer { p -> Int32 in
            let base = p.baseAddress!
            c.label_suffix_utf8 = base + suffix
            c.pager_prev_utf8 = base + previous
            c.pager_next_utf8 = base + next
            let candidates = rows.map { SuzuRenderCandidate(label: base + $0.0, text: base + $0.1, comment: $0.2.map { base + $0 }) }
            return suzu_render_build(session, &c, base + preedit, candidates, candidates.count, Int32(page.highlighted),
                                     { user, text, length, role, _, weight in
                let me = Unmanaged<CandidateTypesetter>.fromOpaque(user!).takeUnretainedValue()
                let string = String(decoding: UnsafeRawBufferPointer(start: text, count: length), as: UTF8.self)
                let m = me.measure(string, role: role, selected: weight >= 700)
                let k = CGFloat(me.scale)
                return SuzuRenderTextMetrics(width: Float(m.width * k), height: Float((m.ascent + m.descent) * k), baseline: Float(m.ascent * k))
            }, Unmanaged.passUnretained(self).toOpaque(), &view)
        }
        guard ok != 0, view.panel_w > 0, view.panel_h > 0, let list = suzu_render_list_copy(session) else { return nil }

        var texts: [CandidateLayout.Text] = []
        var highlight: CandidateLayout.Highlight?
        var panel = CandidateLayout.Panel(radius: CGFloat(s.cornerRadius) * scale, flat: c.template_kind == CandidateTemplate.minimalInline.kind)
        var cards: [CandidateLayout.Card] = []
        let textPool = UnsafeRawBufferPointer(start: view.text_pool, count: view.text_pool_len)
        for cmd in UnsafeBufferPointer(start: view.commands, count: view.command_count) {
            if cmd.kind == 0, cmd.layer == 1 {
                panel.radius = CGFloat(cmd.radius); panel.opacity = CGFloat(cmd.opacity)
            } else if cmd.kind == 0, cmd.layer == 3, cmd.selected != 0 {
                highlight = .init(rect: CGRect(cmd.rect), radius: CGFloat(cmd.radius), color: NSColor(cmd.color),
                                  gradient: PanelGradient(from: s.highlightBackgroundHex, to: s.highlightGradientEndHex, angle: s.highlightGradientAngle ?? 0),
                                  sheen: s.glassSheen == true, gloss: s.glassSheen == true && s.lightPanel && !panel.flat)
            } else if cmd.kind <= 1, cmd.layer == 3 {
                let color = NSColor(cmd.color)
                cards.append(.init(rect: CGRect(cmd.rect), radius: CGFloat(cmd.radius),
                                   color: color.withAlphaComponent(color.alphaComponent * CGFloat(cmd.opacity)),
                                   lineWidth: cmd.kind == 1 ? CGFloat(cmd.stroke_width) : nil))
            }
            guard cmd.kind == 2 else { continue }
            let string = String(decoding: textPool[Int(cmd.text_offset)..<Int(cmd.text_offset + cmd.text_length)], as: UTF8.self)
            let selected = cmd.selected != 0
            let m = measure(string, role: cmd.text_role, selected: selected && cmd.text_role == Role.candidate.rawValue)
            var color = NSColor(cmd.text_role == Role.pager.rawValue ? style.pagerColor : cmd.color)
            let role = Role(rawValue: cmd.text_role) ?? .candidate
            if cmd.dim != 0 {
                if role == .pager, let own = style.disabledPager { color = NSColor(own) } else { color = color.withAlphaComponent(color.alphaComponent * Self.disabledOpacity) }
            }
            let node: TextNode? = switch role { case .label: .label; case .candidate: .text; case .comment: .comment; case .pager: .pager; default: nil }
            let out = attributed(string, role: role, selected: selected, color: color,
                                 marker: selected ? (style.selectedMarker.map { NSColor($0) } ?? color) : NSColor(style.marker))
            var inks: (dry: NSAttributedString, wet: NSAttributedString)?
            if style.scene?.takesText == true, role == .label || role == .candidate || role == .comment {
                let plain = NSColor(role == .label ? c.label_color : role == .comment ? c.comment_color : c.text_color), lit = NSColor(c.hl_fg_color), mark = NSColor(style.marker)
                let own: SuzuRenderRgba? = role == .label && c.has_hl_label_color != 0 ? c.hl_label_color : role == .comment && c.has_hl_comment_color != 0 ? c.hl_comment_color : nil
                let soft = own.map { NSColor($0) } ?? (role != .comment ? lit : lit.withAlphaComponent(lit.alphaComponent * 0.72))
                inks = (attributed(string, role: role, selected: selected, color: plain, marker: plain),   // AI 标平时也只是一道刻痕，泡到才亮
                        attributed(string, role: role, selected: selected, color: soft, marker: style.selectedMarker.map { NSColor($0) } ?? mark))
            }
            let isRow = role == .label || role == .candidate || role == .comment
            // 提示行和翻页箭头沿用原来系统控件里文字的位置
            let nudge = role == .preedit ? CGPoint(x: 2 * scale, y: 1.5 * scale) : role == .pager ? CGPoint(x: -0.25 * scale, y: style.pagerLift * scale) : .zero
            // 基线落在整像素上，半像素时靠上
            let y = (CGFloat(cmd.rect.top) + m.ascent * scale - nudge.y - 0.01).rounded()
            let origin = CGPoint(x: CGFloat(cmd.rect.left) + nudge.x, y: y)
            func add(_ s: NSAttributedString, _ at: CGPoint, _ part: CandidateLayout.Part?, _ rect: CGRect, _ range: NSRange? = nil) {
                func cut(_ t: NSAttributedString?) -> NSAttributedString? { range.flatMap { t?.attributedSubstring(from: $0) } ?? t }
                texts.append(.init(string: s, origin: at, selected: selected, clipped: isRow, hasAttachment: Self.hasAttachment(s), part: part, rect: rect,
                                   dry: cut(inks?.dry), wet: cut(inks?.wet), node: part == .marker ? .marker : node, dim: cmd.dim != 0))
            }
            let rect = CGRect(cmd.rect)
            guard role == .comment, let start = BadgeGlyph.markStart(string: out.string) else {
                add(out, origin, role == .comment ? .comment : nil, rect)
                continue
            }
            // 标记不跟着注释平移，用自己的偏移
            let cut = CGFloat(CTLineGetOffsetForStringIndex(CTLineCreateWithAttributedString(out), start, nil)) * scale
            let words = out.attributedSubstring(from: NSRange(location: 0, length: start))
            if !words.string.allSatisfy(\.isWhitespace) { add(words, origin, .comment, CGRect(x: rect.minX, y: rect.minY, width: cut, height: rect.height), NSRange(location: 0, length: start)) }
            let own = style.settings
            let dx = CGFloat((own.badgeShiftX ?? 0) - (own.commentOffsetX ?? 0)) * scale, dy = CGFloat(own.commentOffsetY ?? 0) * scale
            add(out.attributedSubstring(from: NSRange(location: start, length: out.length - start)), CGPoint(x: origin.x + cut + dx, y: (y + dy).rounded()),
                .marker, CGRect(x: rect.minX + cut + dx, y: rect.minY + dy - CGFloat(own.badgeOffsetY) * scale, width: rect.width - cut, height: rect.height), NSRange(location: start, length: out.length - start))
        }
        return CandidateLayout(scale: scale, size: CGSize(width: Int(view.panel_w), height: Int(view.panel_h)), texts: texts,
                               highlight: highlight, panel: panel, cards: cards, viewport: CGRect(view.viewport), rowsWidth: CGFloat(view.rows_w),
                               cells: UnsafeBufferPointer(start: view.cells, count: view.cell_count).map { CGRect($0) },
                               list: RenderList(list), isNotice: false, pager: style.pager, glows: style.glows)
    }

    private var scale: CGFloat = 1

    // MARK: 单独的提示（中/英等）

    static let noticeRadius: CGFloat = 7

    func notice(_ message: String, scale: CGFloat) -> CandidateLayout? {
        let single = message.count == 1
        let font = single ? NSFont.systemFont(ofSize: 15, weight: .semibold) : NSFont.systemFont(ofSize: 13, weight: .medium)
        let asSelected = style.scene?.hasPanel == false
        let color: SuzuRenderRgba = asSelected ? style.config.hl_fg_color : style.config.text_color
        func written(_ color: SuzuRenderRgba) -> NSAttributedString { NSAttributedString(string: message, attributes: [.font: font, .foregroundColor: NSColor(color)]) }
        let string = written(color)
        let m = Self.bounds(string)
        let size = CGSize(width: single ? 32 : max(32, m.width.rounded(.up) + 22), height: 32)
        let px = CGSize(width: (size.width * scale).rounded(), height: (size.height * scale).rounded())
        guard let list = suzu_render_list_notice(Int32(px.width), Int32(px.height), Float(Self.noticeRadius * scale),
                                                 asSelected ? 1 : 0) else { return nil }
        // 用字形实际轮廓垂直居中；无底板场景把提示当选中卡片画时，文字同步随卡片抬高
        let glyph = CTLineGetBoundsWithOptions(CTLineCreateWithAttributedString(string), .useGlyphPathBounds)
        let baselineY = glyph.height > 0 ? size.height / 2 + glyph.midY : (size.height + m.ascent - m.descent) / 2
        let origin = CGPoint(x: (size.width - m.width) / 2, y: baselineY)
        return CandidateLayout(scale: scale, size: px,
                               texts: [.init(string: string, origin: CGPoint(x: origin.x * scale, y: origin.y * scale), selected: asSelected,
                                             clipped: false, hasAttachment: false,
                                             dry: written(style.config.text_color), wet: written(style.config.hl_fg_color), node: .text)],
                               highlight: nil, viewport: .zero, rowsWidth: 0, cells: [], list: RenderList(list), isNotice: true, glows: style.glows)
    }

    // MARK: 文字

    static let disabledOpacity: CGFloat = 0.5

    private func font(_ role: Role, selected: Bool) -> NSFont {
        switch role {
        case .candidate: selected ? style.highlightFont : style.textFont
        case .pager: style.pagerFont
        case .comment: style.commentFont
        default: style.labelFont
        }
    }

    private func attributed(_ s: String, role: Role, selected: Bool, color: NSColor, marker: NSColor) -> NSAttributedString {
        if role == .comment {
            let a = style.settings
            return BadgeGlyph.attributed(s, font: style.commentFont, color: color, badgeColor: marker,
                                         offset: CGPoint(x: a.badgeOffsetX, y: a.badgeOffsetY), scale: a.badgeScale,
                                         stroke: CGFloat(a.badgeStroke ?? 1))
        }
        return NSAttributedString(string: s, attributes: [.font: font(role, selected: selected), .foregroundColor: color])
    }

    private func measure(_ s: String, role: UInt8, selected: Bool) -> Measured {
        let key = Key(role: role, selected: selected, text: s)
        if let hit = cache[key] { return hit }
        let m = Self.bounds(attributed(s, role: Role(rawValue: role) ?? .candidate, selected: selected, color: .black, marker: .black))
        if cache.count > 512 { cache.removeAll(keepingCapacity: true) }
        cache[key] = m
        return m
    }

    private static func hasAttachment(_ s: NSAttributedString) -> Bool { s.string.contains("\u{FFFC}") }

    private static func bounds(_ s: NSAttributedString) -> Measured {
        let line = CTLineCreateWithAttributedString(s)
        var width = CGFloat(CTLineGetTypographicBounds(line, nil, nil, nil))
        if hasAttachment(s) {
            // CoreText 不认图片附件，附件按自己的宽度算
            let ns = s.string as NSString
            for i in 0..<ns.length where ns.character(at: i) == 0xFFFC {
                guard let a = s.attribute(.attachment, at: i, effectiveRange: nil) as? NSTextAttachment else { continue }
                let start = CTLineGetOffsetForStringIndex(line, i, nil), end = CTLineGetOffsetForStringIndex(line, i + 1, nil)
                width += a.bounds.width - (end - start)
            }
        }
        // 上下范围按 AppKit 的行高算（取整过），与系统控件里文字居中的位置一致
        let box = s.boundingRect(with: .zero, options: [])
        return Measured(width: width, ascent: box.maxY, descent: -box.minY)
    }
}

extension CandidateLayout {
    /// 提示的字和底色太接近时换成黑或白，不用换时为 nil。看不见提示，用户会以为输入法失效了。规则与 Windows 的 ReadableOn 相同
    func readable(on under: NSColor?) -> CandidateLayout? {
        guard isNotice, let string = texts.first?.string, string.length > 0,
              let bg = under?.usingColorSpace(.sRGB), bg.alphaComponent >= 0.5,     // 底色主要取决于后面的窗口，判断不了
              let fg = (string.attribute(.foregroundColor, at: 0, effectiveRange: nil) as? NSColor)?.usingColorSpace(.sRGB) else { return nil }
        func luminance(_ r: CGFloat, _ g: CGFloat, _ b: CGFloat) -> CGFloat {
            func linear(_ v: CGFloat) -> CGFloat { v <= 0.04045 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4) }
            return 0.2126 * linear(r) + 0.7152 * linear(g) + 0.0722 * linear(b)
        }
        let a = fg.alphaComponent, below = luminance(bg.redComponent, bg.greenComponent, bg.blueComponent)
        func over(_ t: CGFloat, _ b: CGFloat) -> CGFloat { t * a + b * (1 - a) }
        let text = luminance(over(fg.redComponent, bg.redComponent), over(fg.greenComponent, bg.greenComponent), over(fg.blueComponent, bg.blueComponent))
        guard (max(text, below) + 0.05) / (min(text, below) + 0.05) < 2 else { return nil }
        let next = NSMutableAttributedString(attributedString: string)
        next.addAttribute(.foregroundColor, value: below > 0.18 ? NSColor(white: 0.12, alpha: 1) : .white, range: NSRange(location: 0, length: next.length))
        let t = texts[0]
        var out = self
        out.texts[0] = Text(string: next, origin: t.origin, selected: t.selected, clipped: t.clipped, hasAttachment: t.hasAttachment, node: t.node)
        return out
    }

    /// 把选中底色与文字画成一张图，四周多留 margin 像素（场景会把选中的文字抬高）
    func drawContent(scene: SceneTheme?, margin: Int = 0, _ pick: (Text) -> (NSAttributedString, lit: Bool) = { ($0.string, $0.selected) }) -> CGImage? {
        let w = Int(size.width) + 2 * margin, h = Int(size.height) + 2 * margin
        guard let ctx = CGContext(data: nil, width: w, height: h, bitsPerComponent: 8, bytesPerRow: 0,
                                  space: CGColorSpace(name: CGColorSpace.sRGB)!,
                                  bitmapInfo: CGImageAlphaInfo.premultipliedFirst.rawValue | CGBitmapInfo.byteOrder32Little.rawValue)
        else { return nil }
        ctx.translateBy(x: CGFloat(margin), y: CGFloat(margin))
        func flip(_ r: CGRect) -> CGRect { CGRect(x: r.minX, y: size.height - r.maxY, width: r.width, height: r.height) }
        func rounded(_ rect: CGRect, _ radius: CGFloat) -> CGPath {
            let r = max(0, min(radius, rect.width / 2, rect.height / 2))
            return CGPath(roundedRect: rect, cornerWidth: r, cornerHeight: r, transform: nil)
        }
        if scene == nil {
            ctx.saveGState()
            ctx.clip(to: flip(viewport))
            for c in cards where c.rect.width > 0 && c.rect.height > 0 {
                ctx.addPath(rounded(flip(c.rect), c.radius))
                if let w = c.lineWidth {
                    ctx.setStrokeColor(c.color.cgColor); ctx.setLineWidth(w); ctx.strokePath()
                } else {
                    ctx.setFillColor(c.color.cgColor); ctx.fillPath()
                }
            }
            if let highlight, highlight.rect.width > 0 {
                let rect = flip(highlight.rect)
                ctx.addPath(rounded(rect, highlight.radius))
                if let gradient = highlight.gradient {
                    ctx.saveGState()
                    ctx.clip()
                    gradient.fill(rect, in: ctx)
                    ctx.restoreGState()
                } else {
                    ctx.setFillColor(highlight.color.cgColor)
                    ctx.fillPath()
                }
                if highlight.gloss {
                    let half = CGRect(x: rect.minX, y: rect.maxY - rect.height * 0.48, width: rect.width, height: rect.height * 0.48)
                    ctx.saveGState()
                    ctx.addPath(rounded(rect, highlight.radius)); ctx.clip()
                    ctx.clip(to: half)
                    PanelGradient(from: NSColor(srgbRed: 1, green: 1, blue: 1, alpha: 110 / 255),
                                  to: NSColor(srgbRed: 1, green: 1, blue: 1, alpha: 0), angle: 90).fill(half, in: ctx)
                    ctx.restoreGState()
                }
                if highlight.sheen, rect.width > 2, rect.height > 2 {
                    ctx.addPath(rounded(rect.insetBy(dx: 0.75, dy: 0.75), highlight.radius - 0.75))
                    ctx.setStrokeColor(CGColor(srgbRed: 1, green: 1, blue: 1, alpha: 0.42)); ctx.setLineWidth(1); ctx.strokePath()
                }
            }
            ctx.restoreGState()
        }
        let clip = flip(viewport).insetBy(dx: 0, dy: CGFloat(-margin))
        let previous = NSGraphicsContext.current
        NSGraphicsContext.current = NSGraphicsContext(cgContext: ctx, flipped: false)
        defer { NSGraphicsContext.current = previous }
        for t in texts {
            ctx.saveGState()
            if t.clipped { ctx.clip(to: clip) }
            let lift = scene?.lift(selected: t.selected, scale: scale) ?? 0
            ctx.translateBy(x: t.origin.x, y: size.height - t.origin.y + lift)
            ctx.scaleBy(x: scale, y: scale)
            let (string, lit) = pick(t)
            func draw() {
                if t.hasAttachment {
                    string.draw(with: .zero, options: [], context: nil)
                } else {
                    ctx.textPosition = .zero
                    CTLineDraw(CTLineCreateWithAttributedString(string), ctx)
                }
            }
            if let node = t.node { glows?.glow(node, active: node == .pager ? t.dim : lit)?.draw(in: ctx, scale: scale, width: CGFloat(w), draw) }
            draw()
            ctx.restoreGState()
        }
        return ctx.makeImage()
    }

    /// 交给场景画的文字：同样的排版画两份，一份全用没选中的颜色，一份全用选中的
    func ink(scene: SceneTheme, margin: Int) -> SceneRenderer.Ink? {
        guard scene.takesText, let a = drawContent(scene: scene, margin: margin, { ($0.dry ?? $0.string, false) }),
              let b = drawContent(scene: scene, margin: margin, { ($0.wet ?? $0.string, true) }),
              let dry = a.dataProvider?.data as Data?, let wet = b.dataProvider?.data as Data?, a.bytesPerRow == b.bytesPerRow,
              dry.count >= a.bytesPerRow * a.height, wet.count >= a.bytesPerRow * a.height else { return nil }
        return .init(dry: dry, wet: wet, width: a.width, height: a.height, stride: a.bytesPerRow, margin: margin)
    }

    /// 点（候选框内，pt，y 向上）落在哪
    func action(at p: CGPoint, page: CandidatePage) -> CandidateAction? {
        let q = CGPoint(x: p.x * scale, y: size.height - p.y * scale)
        if viewport.contains(q), let i = cells.firstIndex(where: { $0.contains(q) }) { return .select(i) }
        guard pagerVisible else { return nil }
        // 两个翻页格靠右，外侧留 2，高至少 22，与文字行居中对齐
        let w = pager.cell * scale, h = max(22, pager.cell + 2) * scale
        let previous = CGRect(x: viewport.maxX + 2 * scale, y: viewport.midY - h / 2, width: w, height: h)
        if previous.contains(q) { return page.number > 0 ? .previous : nil }
        if previous.offsetBy(dx: w + pager.spacing * scale, dy: 0).contains(q) { return page.last ? nil : .next }
        return nil
    }

    private var pagerVisible: Bool { texts.contains { $0.string.string == "‹" } }
}

extension CGRect {
    init(_ r: SuzuRenderRectF) {
        self.init(x: CGFloat(r.left), y: CGFloat(r.top), width: CGFloat(r.right - r.left), height: CGFloat(r.bottom - r.top))
    }
}

extension NSColor {
    convenience init(_ c: SuzuRenderRgba) {
        self.init(srgbRed: CGFloat(c.r) / 255, green: CGFloat(c.g) / 255, blue: CGFloat(c.b) / 255, alpha: CGFloat(c.a) / 255)
    }
}
