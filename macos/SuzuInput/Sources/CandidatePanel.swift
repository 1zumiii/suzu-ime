import AppKit
import CoreText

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

    @MainActor
    private enum Theme {
        // 参考用户自调的微信键盘横向配色（Rime BGR 0x75B100 -> RGB #00B175）
        static let panelBackground = NSColor(srgbRed: 1.0, green: 1.0, blue: 1.0, alpha: 1.0)
        static let highlightBackground = NSColor(srgbRed: 0x00 / 255.0, green: 0xB1 / 255.0, blue: 0x75 / 255.0, alpha: 1.0)
        static let textColor = NSColor(srgbRed: 0x42 / 255.0, green: 0x42 / 255.0, blue: 0x42 / 255.0, alpha: 1.0)
        static let labelColor = NSColor(srgbRed: 0x7A / 255.0, green: 0x7A / 255.0, blue: 0x7A / 255.0, alpha: 1.0)
        static let commentColor = NSColor(srgbRed: 0x99 / 255.0, green: 0x99 / 255.0, blue: 0x99 / 255.0, alpha: 1.0)
        static let highlightTextColor = NSColor.white
        static let highlightLabelColor = NSColor(white: 1.0, alpha: 0.85)
        static let highlightCommentColor = NSColor(white: 1.0, alpha: 0.85)
        static let textFont = NSFont(name: "PingFangSC-Regular", size: 17) ?? NSFont.systemFont(ofSize: 17)
        static let highlightTextFont = NSFont(name: "PingFangSC-Medium", size: 17) ?? NSFont.systemFont(ofSize: 17, weight: .medium)
        static let labelFont = NSFont.monospacedDigitSystemFont(ofSize: 12, weight: .regular)
        static let commentFont = NSFont(name: "PingFangSC-Regular", size: 12) ?? NSFont.systemFont(ofSize: 12)
    }

    private let background = NSView()
    private let list = NSScrollView()
    private let document = CandidateRows()
    private let previous = PanelButton(title: "‹", target: nil, action: nil)
    private let next = PanelButton(title: "›", target: nil, action: nil)
    private let notice = NSTextField(labelWithString: "")
    private var buttons: [PanelButton] = []
    private var itemWidths: [CGFloat] = []
    private var page: CandidatePage?
    private var noticeText: String?
    private var onAction: ((Action) -> Void)?
    private var totalItemsWidth: CGFloat = 0
    private let itemHeight: CGFloat = 30
    private let itemSpacing: CGFloat = 4
    private let padX: CGFloat = 5
    private let padY: CGFloat = 4

    override var canBecomeKey: Bool { false }
    override var canBecomeMain: Bool { false }

    init() {
        super.init(contentRect: NSRect(x: 0, y: 0, width: 1, height: 1),
                   styleMask: [.borderless, .nonactivatingPanel], backing: .buffered, defer: true)
        isOpaque = false
        backgroundColor = .clear
        hasShadow = true
        hidesOnDeactivate = false
        isMovable = false
        isReleasedWhenClosed = false
        collectionBehavior = [.canJoinAllSpaces, .fullScreenAuxiliary, .ignoresCycle, .transient]

        background.wantsLayer = true
        background.layer?.backgroundColor = Theme.panelBackground.cgColor
        background.layer?.cornerRadius = 8
        background.layer?.masksToBounds = true
        contentView = background

        list.drawsBackground = false
        list.borderType = .noBorder
        list.hasVerticalScroller = false
        list.hasHorizontalScroller = false
        list.documentView = document
        background.addSubview(list)
        configure(previous, title: "上一页", action: #selector(previousPage))
        configure(next, title: "下一页", action: #selector(nextPage))
        notice.font = Theme.commentFont
        notice.textColor = Theme.commentColor
        notice.lineBreakMode = .byTruncatingTail
        background.addSubview(notice)
    }

    func show(page newPage: CandidatePage?, message: String?, anchor: NSRect, hostLevel: Int,
              onAction: @escaping (Action) -> Void) {
        let screens = NSScreen.screens
        guard let index = PanelPlacement.screenIndex(for: anchor, frames: screens.map(\.frame)) else {
            hide()
            return
        }
        let screen = screens[index]
        self.onAction = onAction
        let needsLayout = page != newPage || noticeText != message
        if page?.rows != newPage?.rows || page?.number != newPage?.number {
            rebuildRows(newPage?.rows ?? [])
        }
        if needsLayout {
            page = newPage
            noticeText = message
            refreshHighlight(newPage?.highlighted)
        }
        let hasRows = !buttons.isEmpty
        let pagination = newPage.map { $0.number > 0 || !$0.last } ?? false
        let pagerWidth: CGFloat = pagination ? 46 : 0
        let noticeHeight: CGFloat = message != nil ? 20 : 0
        let messageWidth = message.map { measuredWidth(NSAttributedString(string: $0, attributes: [
            .font: Theme.commentFont,
        ])) + 8 } ?? 0
        let contentWidth = max(totalItemsWidth + pagerWidth, messageWidth)
        let contentHeight = (hasRows ? itemHeight : 0) + (hasRows && noticeHeight > 0 ? 2 : 0) + noticeHeight
        let size = NSSize(width: max(80, contentWidth + 2 * padX),
                          height: max(itemHeight + 2 * padY, contentHeight + 2 * padY))
        let frame = PanelPlacement.frame(size: size, anchor: anchor, visible: screen.visibleFrame,
                                         scale: screen.backingScaleFactor)
        let nextLevel = NSWindow.Level(rawValue: max(NSWindow.Level.popUpMenu.rawValue, hostLevel + 1))
        if level != nextLevel { level = nextLevel }
        let resized = self.frame.size != frame.size
        if self.frame != frame { setFrame(frame, display: false) }
        if needsLayout || resized {
            layoutContents(frame.size, hasRows: hasRows, noticeHeight: noticeHeight, pagination: pagination, pagerWidth: pagerWidth)
        }
        if needsLayout, let newPage, buttons.indices.contains(newPage.highlighted) {
            document.scrollToVisible(buttons[newPage.highlighted].frame)
        }
        ignoresMouseEvents = newPage == nil
        if !isVisible { orderFrontRegardless() }
    }

    func hide() {
        orderOut(nil)
        onAction = nil
        // A panel outlives the host session. Drop its candidate strings too.
        if page != nil { rebuildRows([]) }
        page = nil
        noticeText = nil
        notice.stringValue = ""
    }

    private func rebuildRows(_ rows: [CandidatePage.Row]) {
        buttons.forEach { $0.removeFromSuperview() }
        itemWidths = []
        totalItemsWidth = 0
        buttons = rows.enumerated().map { index, row in
            let button = PanelButton(title: "", target: self, action: #selector(choose(_:)))
            button.isBordered = false
            button.focusRingType = .none
            button.alignment = .center
            button.cell?.lineBreakMode = .byTruncatingTail
            button.wantsLayer = true
            button.layer?.cornerRadius = 6
            button.tag = index
            let title = rowTitle(row, index: index, selected: false)
            let w = ceil(measuredWidth(title)) + 18
            itemWidths.append(w)
            totalItemsWidth += w
            document.addSubview(button)
            return button
        }
        if rows.count > 1 {
            totalItemsWidth += CGFloat(rows.count - 1) * itemSpacing
        }
    }

    private func refreshHighlight(_ index: Int?) {
        guard let page else { return }
        for (i, button) in buttons.enumerated() {
            let selected = index == i
            button.attributedTitle = rowTitle(page.rows[i], index: i, selected: selected)
            button.layer?.backgroundColor = selected ? Theme.highlightBackground.cgColor : nil
            button.setAccessibilitySelected(selected)
        }
    }

    private func layoutContents(_ size: NSSize, hasRows: Bool, noticeHeight: CGFloat, pagination: Bool, pagerWidth: CGFloat) {
        let topOffset = noticeHeight > 0 ? (padY + noticeHeight + (hasRows ? 2 : 0)) : padY
        let listWidth = max(0, size.width - 2 * padX - pagerWidth)
        list.frame = NSRect(x: padX, y: topOffset, width: listWidth, height: hasRows ? itemHeight : 0)
        document.frame = NSRect(x: 0, y: 0, width: max(listWidth, totalItemsWidth), height: hasRows ? itemHeight : 0)
        var x: CGFloat = 0
        for (index, button) in buttons.enumerated() {
            let w = itemWidths[index]
            button.frame = NSRect(x: x, y: 0, width: w, height: itemHeight)
            x += w + itemSpacing
        }
        let pagerY = topOffset + (itemHeight - 22) / 2
        previous.frame = NSRect(x: size.width - padX - 44, y: pagerY, width: 20, height: 22)
        next.frame = NSRect(x: size.width - padX - 22, y: pagerY, width: 20, height: 22)
        previous.isHidden = !pagination
        next.isHidden = !pagination
        previous.isEnabled = (page?.number ?? 0) > 0
        next.isEnabled = page?.last == false
        notice.frame = NSRect(x: padX + 4, y: padY, width: max(0, size.width - 2 * padX - 8), height: noticeHeight)
        notice.stringValue = noticeText ?? ""
        notice.isHidden = noticeText == nil
    }

    private func rowTitle(_ row: CandidatePage.Row, index: Int, selected: Bool) -> NSAttributedString {
        let title = NSMutableAttributedString(string: "\(row.label ?? String(index + 1)) ", attributes: [
            .font: Theme.labelFont,
            .foregroundColor: selected ? Theme.highlightLabelColor : Theme.labelColor,
            .baselineOffset: 1.0,
        ])
        title.append(NSAttributedString(string: row.text, attributes: [
            .font: selected ? Theme.highlightTextFont : Theme.textFont,
            .foregroundColor: selected ? Theme.highlightTextColor : Theme.textColor,
        ]))
        if let comment = row.comment, !comment.isEmpty {
            title.append(NSAttributedString(string: " \(comment)", attributes: [
                .font: Theme.commentFont,
                .foregroundColor: selected ? Theme.highlightCommentColor : Theme.commentColor,
            ]))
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
        button.contentTintColor = Theme.labelColor
        button.setAccessibilityLabel(title)
        background.addSubview(button)
    }

    @objc private func choose(_ sender: NSButton) {
        guard buttons.indices.contains(sender.tag), buttons[sender.tag] === sender else { return }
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
