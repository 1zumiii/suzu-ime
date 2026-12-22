import AppKit
import CoreText
import os

struct CandidatePage: Equatable {
    struct Row: Equatable {
        let text: String
        let comment: String?
        let label: String?
    }

    let rows: [Row]
    let highlighted: Int
    let number: Int
    let last: Bool

    init(rows: [Row], highlighted: Int, number: Int, last: Bool) {
        self.rows = rows
        self.highlighted = highlighted
        self.number = number
        self.last = last
    }

    init(_ snapshot: Snapshot) {
        rows = (0..<snapshot.candidateCount).map {
            let candidate = snapshot.candidate(at: $0)
            return Row(text: candidate.text, comment: candidate.comment, label: candidate.label)
        }
        highlighted = snapshot.highlighted
        number = snapshot.page
        last = snapshot.isLastPage
    }
}

enum PanelPlacement {
    static func screenIndex(for anchor: NSRect, frames: [NSRect]) -> Int? {
        guard anchor.minX.isFinite, anchor.minY.isFinite, anchor.maxX.isFinite, anchor.maxY.isFinite,
              anchor.width >= 0, anchor.height >= 0, anchor.size != .zero else { return nil }
        let point = NSPoint(x: anchor.midX, y: anchor.midY)
        return frames.firstIndex(where: { $0.contains(point) })
            ?? frames.firstIndex(where: { $0.intersects(anchor) })
    }

    static func frame(size: NSSize, anchor: NSRect, visible: NSRect, scale: CGFloat) -> NSRect {
        let usable = visible.insetBy(dx: 6, dy: 6)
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

@MainActor
final class CandidatePanel: NSPanel {
    enum Action {
        case select(Int), previous, next
    }

    private struct ResolvedTheme {
        let panelBackground: NSColor
        let highlightBackground: NSColor
        let textColor: NSColor
        let labelColor: NSColor
        let commentColor: NSColor
        let highlightTextColor: NSColor
        let highlightLabelColor: NSColor
        let highlightCommentColor: NSColor
        let textFont: NSFont
        let highlightTextFont: NSFont
        let labelFont: NSFont
        let commentFont: NSFont
        let cornerRadius: CGFloat
        let itemHeight: CGFloat
        let itemPaddingX: CGFloat
        let itemSpacing: CGFloat
        let padX: CGFloat
        let padY: CGFloat
        let showPagination: Bool
        let shadowMode: PanelShadowMode
        let panelShadow: Shadow
        let highlightShadow: Shadow?
        let badgeOffset: CGPoint
        let badgeScale: CGFloat
        let showCommentText: Bool
        let showModelBadge: Bool

        /// 阴影的颜色、模糊和偏移；offset 已换成 y 向上的 AppKit 方向
        struct Shadow {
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
            func extent(of rect: NSRect) -> NSRect {
                let grow = -2 * radius - spread - 1
                return rect.insetBy(dx: grow, dy: grow).offsetBy(dx: offset.width, dy: offset.height)
            }

            /// 阴影的形状：size 大小的圆角矩形向四周扩展 spread
            func apply(to layer: CALayer?, size: CGSize, cornerRadius: CGFloat) {
                guard let layer else { return }
                let rect = CGRect(origin: .zero, size: size).insetBy(dx: -spread, dy: -spread)
                let r = min(cornerRadius + spread, rect.width / 2, rect.height / 2)
                let path = CGPath(roundedRect: rect, cornerWidth: max(0, r), cornerHeight: max(0, r), transform: nil)
                layer.shadowColor = color.withAlphaComponent(1).cgColor
                layer.shadowOpacity = Float(color.alphaComponent)
                layer.shadowRadius = radius
                layer.shadowOffset = offset
                layer.shadowPath = path
                layer.masksToBounds = false
            }
        }

        init(_ s: AppearanceSettings) {
            panelBackground = AppearanceSettings.nsColor(hex: s.panelBackgroundHex, fallback: .white)
            highlightBackground = AppearanceSettings.nsColor(
                hex: s.highlightBackgroundHex,
                fallback: NSColor(srgbRed: 0, green: 0xB1 / 255.0, blue: 0x75 / 255.0, alpha: 1)
            )
            textColor = AppearanceSettings.nsColor(hex: s.textColorHex, fallback: NSColor(white: 0.26, alpha: 1))
            labelColor = AppearanceSettings.nsColor(hex: s.labelColorHex, fallback: NSColor(white: 0.48, alpha: 1))
            commentColor = AppearanceSettings.nsColor(hex: s.commentColorHex, fallback: NSColor(white: 0.6, alpha: 1))
            highlightTextColor = AppearanceSettings.nsColor(hex: s.highlightTextColorHex, fallback: .white)
            highlightLabelColor = highlightTextColor.withAlphaComponent(0.85)
            highlightCommentColor = highlightTextColor.withAlphaComponent(0.85)
            textFont = s.resolvedTextFont()
            highlightTextFont = s.resolvedTextFont(weight: s.highlightWeight)
            labelFont = s.resolvedLabelFont()
            commentFont = s.resolvedLabelFont()
            cornerRadius = CGFloat(s.cornerRadius)
            itemHeight = CGFloat(s.itemHeight)
            itemPaddingX = CGFloat(s.itemPaddingX)
            itemSpacing = CGFloat(s.itemSpacing)
            padX = CGFloat(s.panelPaddingX)
            padY = CGFloat(s.panelPaddingY)
            showPagination = s.showPagination
            shadowMode = PanelShadowMode(rawValue: s.shadowMode) ?? .system
            panelShadow = Shadow(hex: s.shadowColorHex, radius: s.shadowRadius, spread: s.shadowSpread,
                                 x: s.shadowOffsetX, y: s.shadowOffsetY)
            highlightShadow = s.highlightShadow
                ? Shadow(hex: s.highlightShadowColorHex, radius: s.highlightShadowRadius, spread: s.highlightShadowSpread,
                         x: s.highlightShadowOffsetX, y: s.highlightShadowOffsetY)
                : nil
            badgeOffset = CGPoint(x: s.badgeOffsetX, y: s.badgeOffsetY)
            badgeScale = CGFloat(s.badgeScale)
            showCommentText = s.showCommentText
            showModelBadge = s.showModelBadge
        }
    }

    private var appearanceSettings: AppearanceSettings
    private var theme: ResolvedTheme
    private var themeVersion: UInt64 = 0
    private var renderedThemeVersion: UInt64 = 0

    private let container = NSView()        // 窗口内容：候选框加挂件，挂件伸出候选框的部分透明
    private let panelShadow = PassthroughView()      // 自定义阴影：垫在候选框下面，只画阴影
    private let highlightShadowView = PassthroughView()  // 选中候选的阴影，在候选列表下面
    private let background = NSView()        // 候选框本体
    // 底色画在子视图上、由 background 统一裁一次圆角。底色直接画在 background 上时，与背景图各自的半透明圆角边缘叠加，角上会透出一圈底色
    private let baseFill = NSView()
    private let backgroundArt = NSView()     // 候选框底色之上、候选之下的背景图
    private let borderView = PassthroughView()  // 边框，盖在最上层，不接收点击
    private let borderShape = CAShapeLayer()
    private var showingNotice = false
    private let widgetView = NSView()
    private var backgroundImage: CGImage?
    private var widget: SkinAnimation?
    private var framePieces: SkinFrame.Pieces = [:]
    private let frameView = SkinFrameView()  // 图片边框，盖在候选框上，不裁圆角
    private let list = NSScrollView()
    private let clicks = PanelClickWindow()  // 只有候选框本体接收点击，挂件与透明处不挡下面的应用
    private let document = CandidateRows()
    private let previous = PanelButton(title: "‹", target: nil, action: nil)
    private let next = PanelButton(title: "›", target: nil, action: nil)
    private let notice = NSTextField(labelWithString: "")
    private var buttons: [PanelButton] = []
    private var activeButtonCount = 0
    private var itemWidths: [CGFloat] = []
    private var page: CandidatePage?
    private var noticeText: String?
    private var placement: (anchor: NSRect, hostLevel: Int)?
    private var onAction: ((Action) -> Void)?
    private var totalItemsWidth: CGFloat = 0

    override var canBecomeKey: Bool { false }
    override var canBecomeMain: Bool { false }

    init() {
        let initial = AppearanceSettings.load()
        self.appearanceSettings = initial
        self.theme = ResolvedTheme(initial)
        super.init(contentRect: NSRect(x: 0, y: 0, width: 1, height: 1),
                   styleMask: [.borderless, .nonactivatingPanel], backing: .buffered, defer: true)
        isOpaque = false
        backgroundColor = .clear
        hasShadow = true
        hidesOnDeactivate = false
        isMovable = false
        isReleasedWhenClosed = false
        ignoresMouseEvents = true
        clicks.area.panel = background
        clicks.area.list = list
        collectionBehavior = [.canJoinAllSpaces, .fullScreenAuxiliary, .ignoresCycle, .transient]

        container.wantsLayer = true
        contentView = container
        panelShadow.wantsLayer = true
        panelShadow.isHidden = true
        container.addSubview(panelShadow)
        background.wantsLayer = true
        container.addSubview(background)
        container.addSubview(frameView)
        baseFill.wantsLayer = true
        baseFill.autoresizingMask = [.width, .height]
        background.addSubview(baseFill)
        backgroundArt.wantsLayer = true
        backgroundArt.autoresizingMask = [.width, .height]
        background.addSubview(backgroundArt)
        highlightShadowView.wantsLayer = true
        highlightShadowView.isHidden = true
        background.addSubview(highlightShadowView)
        widgetView.wantsLayer = true
        widgetView.isHidden = true
        container.addSubview(widgetView)

        list.drawsBackground = false
        list.borderType = .noBorder
        list.hasVerticalScroller = false
        list.hasHorizontalScroller = false
        list.documentView = document
        background.addSubview(list)
        list.contentView.postsBoundsChangedNotifications = true
        NotificationCenter.default.addObserver(self, selector: #selector(listScrolled),
                                               name: NSView.boundsDidChangeNotification, object: list.contentView)
        configure(previous, title: "上一页", action: #selector(previousPage))
        configure(next, title: "下一页", action: #selector(nextPage))
        notice.lineBreakMode = .byTruncatingTail
        background.addSubview(notice)
        borderView.wantsLayer = true
        borderView.autoresizingMask = [.width, .height]
        borderShape.fillRule = .evenOdd
        borderView.layer?.addSublayer(borderShape)
        background.addSubview(borderView)
        loadSkin(initial, from: AppearanceSettings.defaultUserDataDir)
        applyThemeChrome()
    }

    func reloadAppearance(from userDataDir: URL = AppearanceSettings.defaultUserDataDir) {
        let nextAppearance = AppearanceSettings.load(from: userDataDir)
        guard nextAppearance != appearanceSettings else { return }
        let skinChanged = Self.skinFields(nextAppearance) != Self.skinFields(appearanceSettings)
        appearanceSettings = nextAppearance
        if skinChanged { loadSkin(nextAppearance, from: userDataDir) }
        theme = ResolvedTheme(nextAppearance)
        themeVersion &+= 1
        applyThemeChrome()
        // 装饰可能伸出原窗口，已显示的候选框也要重新计算透明区域。
        if isVisible, let placement, let onAction {
            show(page: page, message: noticeText, anchor: placement.anchor,
                 hostLevel: placement.hostLevel, onAction: onAction)
        }
    }

    /// 换图时才重新读文件：背景只取第一帧，挂件读全部帧
    private static func skinFields(_ s: AppearanceSettings) -> [String] {
        guard s.decorationsEnabled else { return [] }
        return [s.backgroundImage, s.widgetImage, String(s.widgetPixelated), String(s.widgetFlipped), s.frameMode, s.frameImage,
         "\(s.frameSliceTop),\(s.frameSliceRight),\(s.frameSliceBottom),\(s.frameSliceLeft)",
         s.framePieces.sorted { $0.key < $1.key }.map { "\($0.key)=\($0.value)" }.joined(separator: ";")]
    }

    private func loadSkin(_ s: AppearanceSettings, from userDataDir: URL) {
        (backgroundImage, widget, framePieces) = SkinImages.decorations(s, in: userDataDir)
        if let layer = widgetView.layer { SkinImages.apply(widget, to: layer, pixelated: s.widgetPixelated, flipped: s.widgetFlipped) }
    }

    private func layoutBackgroundArt() {
        guard let layer = backgroundArt.layer else { return }
        SkinBackground.layout(backgroundImage, in: layer, size: backgroundArt.frame.size,
                              style: SkinBackground.Style(appearanceSettings),
                              scale: screen?.backingScaleFactor ?? NSScreen.main?.backingScaleFactor ?? 2)
    }

    private func updateBorder(_ size: NSSize, isStandaloneNotice: Bool) {
        showingNotice = isStandaloneNotice
        CATransaction.begin()
        CATransaction.setDisableActions(true)
        borderShape.frame = CGRect(origin: .zero, size: size)
        borderShape.fillColor = AppearanceSettings.nsColor(hex: appearanceSettings.borderColorHex, fallback: .lightGray).cgColor
        // 单独的提示（中/英等）沿用自己的细描边
        borderShape.path = isStandaloneNotice ? nil
            : PanelBorder.path(size: size, radius: theme.cornerRadius, insets: appearanceSettings, flipped: false)
        CATransaction.commit()
    }

    private func applyThemeChrome() {
        hasShadow = theme.shadowMode == .system
        baseFill.layer?.backgroundColor = theme.panelBackground.cgColor
        frameView.pieces = framePieces
        frameView.style = SkinFrame.Style(appearanceSettings)
        updateBorder(background.frame.size, isStandaloneNotice: showingNotice)
        layoutBackgroundArt()
        backgroundArt.isHidden = backgroundImage == nil
        background.layer?.cornerRadius = theme.cornerRadius
        background.layer?.masksToBounds = true
        previous.contentTintColor = theme.labelColor
        next.contentTintColor = theme.labelColor
        notice.font = theme.commentFont
        notice.textColor = theme.commentColor
        for button in buttons {
            button.layer?.cornerRadius = theme.cornerRadius
        }
    }

    private nonisolated static let signposter = OSSignposter(
        subsystem: "izumiii.suzu.inputmethod.Suzu",
        category: "performance"
    )

    func show(page newPage: CandidatePage?, message: String?, anchor: NSRect, hostLevel: Int,
              onAction: @escaping (Action) -> Void) {
        let renderInterval = Self.signposter.beginInterval("panel_render")
        defer { Self.signposter.endInterval("panel_render", renderInterval) }
        let screens = NSScreen.screens
        guard let index = PanelPlacement.screenIndex(for: anchor, frames: screens.map(\.frame)) else {
            hide()
            return
        }
        let screen = screens[index]
        placement = (anchor, hostLevel)
        self.onAction = onAction
        let themeChanged = renderedThemeVersion != themeVersion
        let needsLayout = themeChanged || page != newPage || noticeText != message
        if themeChanged || page?.rows != newPage?.rows || page?.number != newPage?.number {
            rebuildRows(newPage?.rows ?? [])
        }
        if needsLayout {
            renderedThemeVersion = themeVersion
            page = newPage
            noticeText = message
            refreshHighlight(newPage?.highlighted)
        }
        let hasRows = activeButtonCount > 0
        let isStandaloneNotice = !hasRows && message != nil
        let isSingleChar = isStandaloneNotice && (message?.count == 1)
        let pagination = theme.showPagination && (newPage.map { $0.number > 0 || !$0.last } ?? false)
        let pagerWidth: CGFloat = pagination ? 46 : 0
        let noticeFont: NSFont = isSingleChar
            ? NSFont.systemFont(ofSize: 15, weight: .semibold)
            : (isStandaloneNotice ? NSFont.systemFont(ofSize: 13, weight: .medium) : theme.commentFont)
        let noticeHeight: CGFloat = message != nil ? (isSingleChar ? 22 : 18) : 0
        let rawMessageWidth = message.map { measuredWidth(NSAttributedString(string: $0, attributes: [.font: noticeFont])) } ?? 0
        let messageWidth = message != nil ? rawMessageWidth + 8 : 0
        let contentWidth = max(totalItemsWidth + pagerWidth, messageWidth)
        let contentHeight = (hasRows ? theme.itemHeight : 0) + (hasRows && noticeHeight > 0 ? 2 : 0) + noticeHeight
        let size: NSSize
        if isSingleChar {
            size = NSSize(width: 32, height: 32)
        } else if isStandaloneNotice {
            size = NSSize(width: max(32, rawMessageWidth + 22), height: 32)
        } else {
            size = NSSize(width: max(60, contentWidth + 2 * theme.padX),
                          height: max(theme.itemHeight + 2 * theme.padY, contentHeight + 2 * theme.padY))
        }
        background.layer?.cornerRadius = isStandaloneNotice ? 7 : theme.cornerRadius
        background.layer?.borderWidth = isStandaloneNotice ? 1 : 0
        background.layer?.borderColor = isStandaloneNotice ? theme.textColor.withAlphaComponent(0.18).cgColor : nil
        let box = PanelPlacement.frame(size: size, anchor: anchor, visible: screen.visibleFrame,
                                       scale: screen.backingScaleFactor)
        // 挂件只跟着候选出现，单独的提示（中/英等）不带挂件
        let widgetRect: NSRect? = (hasRows ? widget : nil).map { anim in
            let s = appearanceSettings
            let rect = SkinImages.widgetFrame(box: box, size: SkinImages.widgetSize(anim, height: s.widgetSize),
                                              anchor: s.widgetAnchor, x: s.widgetX, y: s.widgetY)
            let scale = screen.backingScaleFactor
            return NSRect(x: (rect.minX * scale).rounded() / scale, y: (rect.minY * scale).rounded() / scale,
                          width: rect.width, height: rect.height)
        }
        let localBox = CGRect(origin: .zero, size: box.size)
        let canvas = isStandaloneNotice ? localBox : (frameView.style?.canvas(framePieces, box: localBox).integral ?? localBox)
        let decorated = canvas.offsetBy(dx: box.minX, dy: box.minY)
        let customShadow = theme.shadowMode == .custom && theme.panelShadow.color.alphaComponent > 0
        var frame = widgetRect.map { decorated.union($0) } ?? decorated
        // 自定义阴影画在窗口里，窗口要放大到能装下阴影
        if customShadow { frame = frame.union(theme.panelShadow.extent(of: box)).integral }
        let nextLevel = NSWindow.Level(rawValue: max(NSWindow.Level.popUpMenu.rawValue, hostLevel + 1))
        if level != nextLevel { level = nextLevel }
        let boxInWindow = box.offsetBy(dx: -frame.minX, dy: -frame.minY)
        let resized = background.frame.size != box.size
        if self.frame != frame { setFrame(frame, display: false) }
        if background.frame != boxInWindow { background.frame = boxInWindow }
        panelShadow.isHidden = !customShadow
        if customShadow {
            CATransaction.begin()
            CATransaction.setDisableActions(true)
            panelShadow.frame = boxInWindow
            let radius = isStandaloneNotice ? 7 : theme.cornerRadius
            theme.panelShadow.apply(to: panelShadow.layer, size: box.size, cornerRadius: radius)
            CATransaction.commit()
        }
        let artRect = decorated.offsetBy(dx: -frame.minX, dy: -frame.minY)
        frameView.panelRect = localBox.offsetBy(dx: -canvas.minX, dy: -canvas.minY)
        if frameView.frame != artRect { frameView.frame = artRect }
        frameView.isHidden = framePieces.isEmpty || isStandaloneNotice
        widgetView.isHidden = widgetRect == nil
        if let widgetRect {
            let rect = widgetRect.offsetBy(dx: -frame.minX, dy: -frame.minY)
            if widgetView.frame != rect { widgetView.frame = rect }
        }
        if needsLayout || resized {
            layoutContents(box.size, hasRows: hasRows, isStandaloneNotice: isStandaloneNotice,
                           noticeFont: noticeFont, noticeHeight: noticeHeight,
                           pagination: pagination, pagerWidth: pagerWidth)
        }
        if needsLayout, let newPage, newPage.highlighted >= 0, newPage.highlighted < activeButtonCount {
            document.scrollToVisible(buttons[newPage.highlighted].frame)
            updateHighlightShadow()
        }
        if !isVisible { orderFrontRegardless() }
        if newPage == nil { clicks.orderOut(nil) } else { clicks.cover(box, level: nextLevel) }
        if widgetRect != nil || !framePieces.isEmpty { invalidateShadow() }
    }

    func hide() {
        orderOut(nil)
        clicks.orderOut(nil)
        placement = nil
        onAction = nil
        // A panel outlives the host session. Drop its candidate strings too.
        if page != nil { rebuildRows([]) }
        page = nil
        noticeText = nil
        notice.stringValue = ""
    }

    private func rebuildRows(_ rows: [CandidatePage.Row]) {
        itemWidths.removeAll(keepingCapacity: true)
        totalItemsWidth = 0
        // 复用 PanelButton 池：避免每次按键/隐藏销毁重建 NSButton 在 AppKit 内部累积 KVO 依赖泄漏。
        while buttons.count < rows.count {
            let button = PanelButton(title: "", target: self, action: #selector(choose(_:)))
            button.isBordered = false
            button.focusRingType = .none
            button.alignment = .center
            button.cell?.lineBreakMode = .byTruncatingTail
            button.wantsLayer = true
            button.layer?.cornerRadius = theme.cornerRadius
            button.tag = buttons.count
            document.addSubview(button)
            buttons.append(button)
        }
        activeButtonCount = rows.count
        for index in 0..<buttons.count {
            let button = buttons[index]
            if index < rows.count {
                button.isHidden = false
                button.layer?.cornerRadius = theme.cornerRadius
                let title = rowTitle(rows[index], index: index, selected: false)
                let w = ceil(measuredWidth(title)) + theme.itemPaddingX
                itemWidths.append(w)
                totalItemsWidth += w
            } else {
                button.isHidden = true
                button.attributedTitle = NSAttributedString()
                button.layer?.backgroundColor = nil
                button.setAccessibilitySelected(false)
            }
        }
        if rows.count > 1 {
            totalItemsWidth += CGFloat(rows.count - 1) * theme.itemSpacing
        }
    }

    private func refreshHighlight(_ index: Int?) {
        guard let page else { return }
        for i in 0..<activeButtonCount {
            let button = buttons[i]
            let selected = index == i
            button.attributedTitle = rowTitle(page.rows[i], index: i, selected: selected)
            button.layer?.backgroundColor = selected ? theme.highlightBackground.cgColor : nil
            button.setAccessibilitySelected(selected)
        }
    }

    private func layoutContents(_ size: NSSize, hasRows: Bool, isStandaloneNotice: Bool,
                                noticeFont: NSFont, noticeHeight: CGFloat,
                                pagination: Bool, pagerWidth: CGFloat) {
        baseFill.frame = NSRect(origin: .zero, size: size)
        backgroundArt.frame = NSRect(origin: .zero, size: size)
        layoutBackgroundArt()
        borderView.frame = NSRect(origin: .zero, size: size)
        updateBorder(size, isStandaloneNotice: isStandaloneNotice)
        let topOffset = noticeHeight > 0 ? (theme.padY + noticeHeight + (hasRows ? 2 : 0)) : theme.padY
        let listWidth = max(0, size.width - 2 * theme.padX - pagerWidth)
        list.frame = NSRect(x: theme.padX, y: topOffset, width: listWidth, height: hasRows ? theme.itemHeight : 0)
        document.frame = NSRect(x: 0, y: 0, width: max(listWidth, totalItemsWidth), height: hasRows ? theme.itemHeight : 0)
        var x: CGFloat = 0
        for index in 0..<activeButtonCount {
            let w = itemWidths[index]
            buttons[index].frame = NSRect(x: x, y: 0, width: w, height: theme.itemHeight)
            x += w + theme.itemSpacing
        }
        let pagerY = topOffset + (theme.itemHeight - 22) / 2
        previous.frame = NSRect(x: size.width - theme.padX - 44, y: pagerY, width: 20, height: 22)
        next.frame = NSRect(x: size.width - theme.padX - 22, y: pagerY, width: 20, height: 22)
        previous.isHidden = !pagination
        next.isHidden = !pagination
        previous.isEnabled = (page?.number ?? 0) > 0
        next.isEnabled = page?.last == false
        if isStandaloneNotice {
            notice.font = noticeFont
            notice.textColor = theme.textColor
            notice.alignment = .center
            let y = floor((size.height - noticeHeight) / 2) - 1
            notice.frame = NSRect(x: 0, y: y, width: size.width, height: noticeHeight)
        } else {
            notice.font = noticeFont
            notice.textColor = theme.commentColor
            notice.alignment = .left
            notice.frame = NSRect(x: theme.padX + 4, y: theme.padY, width: max(0, size.width - 2 * theme.padX - 8), height: noticeHeight)
        }
        notice.stringValue = noticeText ?? ""
        notice.isHidden = noticeText == nil
        updateHighlightShadow()
    }

    /// 选中候选的阴影跟着选中的候选走；阴影视图在列表下面，不会被列表裁掉
    private func updateHighlightShadow() {
        guard let shadow = theme.highlightShadow, let index = page?.highlighted,
              index >= 0, index < activeButtonCount, !list.frame.isEmpty else {
            highlightShadowView.isHidden = true
            return
        }
        let button = buttons[index]
        let rect = button.convert(button.bounds, to: background).intersection(list.frame)
        guard !rect.isEmpty else { highlightShadowView.isHidden = true; return }
        CATransaction.begin()
        CATransaction.setDisableActions(true)
        highlightShadowView.frame = rect
        shadow.apply(to: highlightShadowView.layer, size: rect.size, cornerRadius: theme.cornerRadius)
        CATransaction.commit()
        highlightShadowView.isHidden = false
    }

    @objc private func listScrolled() { updateHighlightShadow() }

    private func rowTitle(_ row: CandidatePage.Row, index: Int, selected: Bool) -> NSAttributedString {
        let title = NSMutableAttributedString(string: "\(row.label ?? String(index + 1)) ", attributes: [
            .font: theme.labelFont,
            .foregroundColor: selected ? theme.highlightLabelColor : theme.labelColor,
            .baselineOffset: 1.0,
        ])
        title.append(NSAttributedString(string: row.text, attributes: [
            .font: selected ? theme.highlightTextFont : theme.textFont,
            .foregroundColor: selected ? theme.highlightTextColor : theme.textColor,
        ]))
        if let comment = row.comment.flatMap({ BadgeGlyph.visibleComment($0, text: theme.showCommentText,
                                                                         badge: theme.showModelBadge) }) {
            // ❖ 与 ◇ 同时出现时画成一个组合标记（BadgeGlyph）
            title.append(BadgeGlyph.attributed(" " + comment, font: theme.commentFont,
                                               color: selected ? theme.highlightCommentColor : theme.commentColor,
                                               offset: theme.badgeOffset, scale: theme.badgeScale))
        }
        return title
    }

    private func measuredWidth(_ text: NSAttributedString) -> CGFloat {
        ceil(CGFloat(CTLineGetTypographicBounds(CTLineCreateWithAttributedString(text), nil, nil, nil)))
    }

    private func configure(_ button: NSButton, title: String, action: Selector) {
        button.isBordered = false
        button.target = self
        button.action = action
        button.font = NSFont.systemFont(ofSize: 14, weight: .medium)
        button.contentTintColor = theme.labelColor
        button.setAccessibilityLabel(title)
        background.addSubview(button)
    }

    @objc private func choose(_ sender: NSButton) {
        guard sender.tag >= 0, sender.tag < activeButtonCount, buttons[sender.tag] === sender else { return }
        onAction?(.select(sender.tag))
    }
    @objc private func previousPage() { onAction?(.previous) }
    @objc private func nextPage() { onAction?(.next) }
}

private final class CandidateRows: NSView {
    override var isFlipped: Bool { true }
}

private final class PanelButton: NSButton {
    override var needsPanelToBecomeKey: Bool { false }
    override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }
}

/// 不接收鼠标事件的视图：盖在候选上面画边框，点击穿到下面的候选
private final class PassthroughView: NSView {
    override func hitTest(_ point: NSPoint) -> NSView? { nil }
}
