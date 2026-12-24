import AppKit
import SwiftUI

// MARK: - 外观设置（实时热生效）

enum PreviewBackdrop: String, CaseIterable, Identifiable {
    case system, light, dark
    var id: String { rawValue }

    var title: String {
        switch self {
        case .system: return String(localized: "跟随系统")
        case .light: return String(localized: "浅色")
        case .dark: return String(localized: "深色")
        }
    }
}

/// 方寸绘境：左上画布，左下图层、资源库和动画，右边是选中元素的设置。窗口窄时设置移到最下面
struct AppearanceView: View {
    @ObservedObject var store: SettingsStore
    let gallery: ThemeLibraryStore
    @State private var canvas = CanvasState()
    @AppStorage("studio.inspectorWidth") private var inspectorWidth = Self.defaultInspector
    @AppStorage("studio.canvasShare") private var canvasShare = Self.defaultShare
    @State private var dragStart: Double?

    private static let defaultInspector = 320.0, inspectorRange = 290.0...560.0
    private static let defaultShare = 0.54, minCanvas = 170.0, minPanel = 130.0, minStage = 340.0

    var body: some View {
        let studio = store.studio
        GeometryReader { geo in
            let side = geo.size.width >= Self.inspectorRange.lowerBound + Self.minStage
            let width = inspectorWidth.clamped(to: Self.inspectorRange.lowerBound...max(Self.inspectorRange.lowerBound,
                                                min(Self.inspectorRange.upperBound, geo.size.width - Self.minStage)))
            // 窄窗口里属性栏占下面四成
            let left = side ? geo.size.height : geo.size.height * 0.6
            let room = left - 1
            let stage = (room * canvasShare).clamped(to: Self.minCanvas...max(Self.minCanvas, room - Self.minPanel))
            let inspector = StudioInspector(store: store, studio: studio)
            let layout = side ? AnyLayout(HStackLayout(spacing: 0)) : AnyLayout(VStackLayout(spacing: 0))
            layout {
                VStack(spacing: 0) {
                    StudioStage(store: store, studio: studio, canvas: canvas)
                        .frame(height: stage)
                    SplitHandle(vertical: false, label: "调整画布高度") { delta, ended in
                        let start = dragStart ?? stage
                        dragStart = ended ? nil : start
                        canvasShare = ((start + delta) / room).clamped(to: 0.1...0.9)
                    } reset: { canvasShare = Self.defaultShare }
                    StudioPanel(store: store, studio: studio, gallery: gallery)
                        .frame(maxHeight: .infinity)
                }
                .frame(height: left)
                if side {
                    SplitHandle(vertical: true, label: "调整属性栏宽度") { delta, ended in
                        let start = dragStart ?? width
                        dragStart = ended ? nil : start
                        inspectorWidth = (start - delta).clamped(to: Self.inspectorRange)
                    } reset: { inspectorWidth = Self.defaultInspector }
                    inspector.frame(width: width)
                } else {
                    Divider()
                    inspector
                }
            }
        }
        .disabled(store.themeBusy)
    }
}

/// 两块之间的分隔线，可以拖动，双击恢复默认
private struct SplitHandle: View {
    let vertical: Bool
    let label: LocalizedStringKey
    let move: (_ delta: Double, _ ended: Bool) -> Void
    let reset: () -> Void

    var body: some View {
        Divider()
            .opacity(vertical ? 0.7 : 0.3)
            .overlay {
                SplitGrip(vertical: vertical, move: move, reset: reset)
                    .frame(width: vertical ? 9 : nil, height: vertical ? nil : 9)
                    .accessibilityLabel(Text(label))
            }
            .zIndex(1)
    }
}

/// 分隔线上接鼠标的部分。不用 SwiftUI 的 pointerStyle：换到别的页面后它可能还留着，一滚动又变回调整大小的光标
private struct SplitGrip: NSViewRepresentable {
    let vertical: Bool
    let move: (_ delta: Double, _ ended: Bool) -> Void
    let reset: () -> Void

    func makeNSView(context: Context) -> Grip { Grip() }

    func updateNSView(_ view: Grip, context: Context) {
        (view.vertical, view.move, view.reset) = (vertical, move, reset)
        view.enabled = context.environment.isEnabled
    }

    final class Grip: NSView {
        var vertical = false
        var enabled = true
        var move: (Double, Bool) -> Void = { _, _ in }
        var reset: () -> Void = {}
        private var start: NSPoint?
        private var dragged = false
        private var inside = false

        override func updateTrackingAreas() {
            super.updateTrackingAreas()
            trackingAreas.forEach(removeTrackingArea)
            addTrackingArea(NSTrackingArea(rect: .zero, options: [.mouseMoved, .mouseEnteredAndExited, .cursorUpdate, .activeInKeyWindow, .inVisibleRect], owner: self))
        }

        private func showCursor() {
            guard enabled else { return }
            inside = true
            (vertical ? NSCursor.columnResize : .rowResize).set()
        }

        private func restoreCursor() {
            guard inside else { return }
            inside = false
            NSCursor.arrow.set()
        }

        override func cursorUpdate(with e: NSEvent) { showCursor() }
        override func mouseEntered(with e: NSEvent) { showCursor() }
        override func mouseMoved(with e: NSEvent) { showCursor() }
        override func mouseExited(with e: NSEvent) { if start == nil { restoreCursor() } }

        override func viewWillMove(toWindow new: NSWindow?) {
            super.viewWillMove(toWindow: new)
            if new == nil { restoreCursor() }
        }

        override func acceptsFirstMouse(for e: NSEvent?) -> Bool { true }

        override func mouseDown(with e: NSEvent) {
            guard enabled else { return }
            if e.clickCount == 2 { return reset() }
            (start, dragged) = (e.locationInWindow, false)
        }

        override func mouseDragged(with e: NSEvent) {
            guard start != nil else { return }
            dragged = true
            move(delta(e), false)
            showCursor()
        }

        override func mouseUp(with e: NSEvent) {
            guard start != nil else { return }
            if dragged { move(delta(e), true) }
            start = nil
            if !bounds.contains(convert(e.locationInWindow, from: nil)) { restoreCursor() }
        }

        /// 往右、往下为正
        private func delta(_ e: NSEvent) -> Double {
            guard let start else { return 0 }
            return vertical ? e.locationInWindow.x - start.x : start.y - e.locationInWindow.y
        }
    }
}

/// 只把影响表单结构和选项的值传给表单。连续变化的数值、颜色由行视图读取。
struct AppearanceOptions: Equatable {
    let fontFamily: String
    let decorationsEnabled: Bool
    let backgroundImage: String
    let backgroundSource: String
    let backgroundFit: String
    let widgetSource: String
    let widgetImage: String
    let boldHighlight: Bool
    let borderPerSide: Bool
    let borderSegmented: Bool
    let highlightBorderSegmented: Bool
    let showPagination: Bool
    let showCommentText: Bool
    let showModelBadge: Bool
    let backgroundRestorePixels: Bool
    let backgroundPixelated: Bool
    let backgroundRepeat: Bool
    let backgroundScroll: Bool
    let widgetPixelated: Bool
    let widgetFlipped: Bool
    let widgetRemoveBackground: Bool
    let widgetRestorePixels: Bool
    let backgroundAlign: Double
    let widgetAnchor: Double
    let frameMode: String
    let frameImage: String
    let frameSource: String
    let framePieces: [String: String]
    let partOptions: [String: FramePart]
    let framePixelated: Bool
    let frameRemoveBackground: Bool
    let frameRestorePixels: Bool
    let frameEdge: String
    let shadowMode: String
    let highlightShadow: Bool

    init(_ a: AppearanceSettings) {
        fontFamily = a.fontFamily
        decorationsEnabled = a.decorationsEnabled
        backgroundImage = a.backgroundImage
        backgroundSource = a.backgroundSource
        backgroundFit = a.backgroundFit
        widgetSource = a.widgetSource
        widgetImage = a.widgetImage
        boldHighlight = a.boldHighlight
        borderPerSide = a.borderPerSide
        borderSegmented = a.borderSegmented == true
        highlightBorderSegmented = a.highlightBorderSegmented == true
        showPagination = a.showPagination
        showCommentText = a.showCommentText
        showModelBadge = a.showModelBadge
        backgroundRestorePixels = a.backgroundRestorePixels
        backgroundPixelated = a.backgroundPixelated
        backgroundRepeat = a.backgroundRepeat
        backgroundScroll = a.backgroundScroll
        widgetPixelated = a.widgetPixelated
        widgetFlipped = a.widgetFlipped
        widgetRemoveBackground = a.widgetRemoveBackground
        widgetRestorePixels = a.widgetRestorePixels
        backgroundAlign = a.backgroundAlign
        widgetAnchor = a.widgetAnchor
        frameMode = a.frameMode
        frameImage = a.frameImage
        frameSource = a.frameSource
        framePieces = a.framePieces
        // 连续变化的偏移和缩放只由滑块、预览订阅。
        partOptions = a.frameParts.mapValues {
            FramePart(edge: $0.edge, pixelated: $0.pixelated, removeBackground: $0.removeBackground,
                      restorePixels: $0.restorePixels)
        }
        framePixelated = a.framePixelated
        frameRemoveBackground = a.frameRemoveBackground
        frameRestorePixels = a.frameRestorePixels
        frameEdge = a.frameEdge
        shadowMode = a.shadowMode
        highlightShadow = a.highlightShadow
    }
}
