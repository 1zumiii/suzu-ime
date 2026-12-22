import SwiftUI

/// 画布和浮在上面的工具：撤销重做、缩放、底色、选中元素的快捷工具条
struct StudioStage: View {
    @ObservedObject var store: SettingsStore
    let studio: SceneStudio
    let canvas: CanvasState
    @AppStorage("studio.backdrop") private var backdrop = PreviewBackdrop.dark
    @Environment(\.colorScheme) private var colorScheme

    private var dark: Bool {
        switch backdrop {
        case .system: colorScheme == .dark
        case .light: false
        case .dark: true
        }
    }

    var body: some View {
        let shape = RoundedRectangle(cornerRadius: 12, style: .continuous)
        ZStack {
            (dark ? Color(white: 0.14) : SyzygyTheme.lightPreviewWell)
            StudioCanvas(store: store, studio: studio, state: canvas, dark: dark, appearance: store.appearance,
                         draft: studio.draft, selected: studio.selected)
                .opacity(canvas.loading ? 0 : 1)
            QuickBar(store: store, studio: studio, canvas: canvas, dark: dark)
        }
        .overlay(alignment: .topLeading) {
            HudPill(dark: dark) {
                Button { studio.undo() } label: { Label("撤销", systemImage: "arrow.uturn.backward") }
                    .disabled(!studio.canUndo)
                    .help("撤销（⌘Z）")
                Button { studio.redo() } label: { Label("重做", systemImage: "arrow.uturn.forward") }
                    .disabled(!studio.canRedo)
                    .help("重做（⇧⌘Z）")
            }
            .padding(10)
        }
        .overlay(alignment: .topTrailing) {
            HudPill(dark: dark) {
                Menu {
                    Button("适合窗口") { canvas.fit() }
                    Divider()
                    ForEach([0.5, 1, 1.5, 2, 3, 4], id: \.self) { z in
                        Button("\(Int(z * 100))%") { canvas.setZoom(z) }
                    }
                } label: {
                    Text("\(Int((canvas.zoom * 100).rounded()))%").monospacedDigit()
                }
                .fixedSize()
                .help("画布缩放")
                Button { canvas.fit() } label: { Label("适合窗口", systemImage: "arrow.up.left.and.down.right.magnifyingglass") }
                    .help("适合窗口（⌘0）")
                Menu {
                    Picker("画布底色", selection: $backdrop) {
                        ForEach(PreviewBackdrop.allCases) { Text($0.title).tag($0) }
                    }
                    .pickerStyle(.inline)
                } label: {
                    Label("画布底色", systemImage: "circle.lefthalf.filled")
                }
                .fixedSize()
                .help("画布底色，只影响预览")
            }
            .padding(10)
        }
        .overlay(alignment: .bottomLeading) {
            Text("点选编辑 · 连点选下一层 · 滚轮缩放 · 拖空白处平移")
                .font(.caption)
                .foregroundStyle(dark ? Color.white.opacity(0.5) : Color.black.opacity(0.45))
                .padding(.horizontal, 12)
                .padding(.vertical, 10)
                .allowsHitTesting(false)
        }
        .clipShape(shape)
        .overlay(shape.strokeBorder(dark ? Color.white.opacity(0.08) : Color.black.opacity(0.08), lineWidth: 0.5))
        .padding(.horizontal, 12)
        .padding(.top, 10)
        .padding(.bottom, 8)
    }
}

/// 浮在画布上的一组小按钮，随画布底色切换深浅材质，免得浅色模式下在暗画布上浮出灰白胶囊
private struct HudPill<Content: View>: View {
    let dark: Bool
    @ViewBuilder var content: Content

    var body: some View {
        HStack(spacing: 8) { content }
            .labelStyle(.iconOnly)
            .buttonStyle(.borderless)
            .menuStyle(.borderlessButton)
            .controlSize(.small)
            .padding(.horizontal, 9)
            .frame(height: 28)
            .background(dark ? Color.black.opacity(0.42) : Color.white.opacity(0.75), in: Capsule())
            .background(.ultraThinMaterial, in: Capsule())
            .overlay(Capsule().strokeBorder(dark ? Color.white.opacity(0.14) : Color.black.opacity(0.10), lineWidth: 0.5))
            .environment(\.colorScheme, dark ? .dark : .light)
    }
}

/// 跟着选中元素的工具条：换颜色、换材质、隐藏、复制、删除
private struct QuickBar: View {
    @ObservedObject var store: SettingsStore
    let studio: SceneStudio
    let canvas: CanvasState
    let dark: Bool
    @State private var size = CGSize(width: 120, height: 28)

    private var colorKey: WritableKeyPath<AppearanceSettings, String>? {
        switch studio.selected {
        case .panel: \.panelBackgroundHex
        case .highlight: \.highlightBackgroundHex
        case .text: \.textColorHex
        case .highlightText: \.highlightTextColorHex
        case .label: \.labelColorHex
        case .comment: \.commentColorHex
        case .pager: \.pagerColorHex
        default: nil
        }
    }

    var body: some View {
        if let r = canvas.selection {
            GeometryReader { geo in
                bar
                    .fixedSize()
                    .onGeometryChange(for: CGSize.self) { $0.size } action: { size = $0 }
                    .position(place(r, in: geo.size))
            }
        }
    }

    /// 放在元素上方；顶上放不下时放到下方，都不挡住元素
    private func place(_ r: CGRect, in stage: CGSize) -> CGPoint {
        let w = size.width / 2, h = size.height / 2, gap = 12.0, top = 46.0
        let above = r.minY - gap - h, below = r.maxY + gap + h
        let y = above - h >= top ? above : below + h <= stage.height - 8 ? below : top + h
        return CGPoint(x: r.midX.clamped(to: w + 8...max(w + 8, stage.width - w - 8)), y: y)
    }

    @ViewBuilder
    private var bar: some View {
        let part = studio.part, shown = part.map(studio.isShown) ?? shownByAppearance
        let single = part == nil && shown == nil && !studio.materialShown     // 只有色块时外框正好是圆
        if colorKey != nil || part != nil || shown != nil {
            HudPill(dark: dark) {
                if let colorKey {
                    HexColorPicker(title: String(localized: "颜色"), hex: studio.color(colorKey), opacity: true, size: 16) { studio.setColor(colorKey, $0) }
                        .padding(.leading, -3)
                        .padding(.trailing, single ? -3 : 0)
                        .help("颜色")
                } else if let part, part.kind != .model {
                    HexColorPicker(title: String(localized: "颜色"), hex: studio.partColor(part), opacity: false, size: 16) { studio.setPartColor($0) }
                        .padding(.leading, -3)
                        .disabled(!studio.editable)
                        .help("颜色")
                }
                if studio.materialShown {
                    Menu {
                        MaterialPicker(studio: studio).pickerStyle(.inline)
                    } label: {
                        Label("材质", systemImage: "cube.transparent")
                    }
                    .fixedSize()
                    .disabled(!studio.materialEditable)
                    .help("材质")
                }
                if let shown {
                    Button { studio.setShown(studio.selected, !shown) } label: {
                        Label(shown ? "隐藏" : "显示", systemImage: shown ? "eye" : "eye.slash")
                    }
                    .help(shown ? "隐藏" : "显示")
                }
                if part != nil {
                    Button { studio.duplicatePart() } label: { Label("复制", systemImage: "plus.square.on.square") }
                        .help("复制（⌘D）")
                    Button { studio.deletePart() } label: { Label("删除", systemImage: "trash") }
                        .help("删除（⌫）")
                }
            }
            .disabled(part != nil && !studio.editable)
        }
    }

    private var shownByAppearance: Bool? {
        switch studio.selected {
        case .comment: store.appearance.showCommentText || store.appearance.showModelBadge
        case .pager: store.appearance.showPagination
        default: nil
        }
    }
}
