import SwiftUI

/// 画布和浮在上面的工具：撤销重做、缩放、底色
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
                         draft: studio.draft, selected: studio.selected, highlighted: studio.previewHighlighted,
                         states: [studio.itemActive, studio.pagerDisabled], hold: studio.stateHold)
                .opacity(canvas.loading ? 0 : 1)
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
                    Button("适应窗口") { canvas.fit() }
                    Divider()
                    ForEach([0.5, 1, 1.5, 2, 3, 4], id: \.self) { z in
                        Button("\(Int(z * 100))%") { canvas.setZoom(z) }
                    }
                } label: {
                    Text("\(Int((canvas.zoom * 100).rounded()))%").monospacedDigit()
                }
                .fixedSize()
                .help("画布缩放")
                Button { canvas.fit() } label: { Label("适应窗口", systemImage: "arrow.up.left.and.down.right.magnifyingglass") }
                    .help("适应窗口（⌘0）")
                Menu {
                    Picker("画布背景", selection: $backdrop) {
                        ForEach(PreviewBackdrop.allCases) { Text($0.title).tag($0) }
                    }
                    .pickerStyle(.inline)
                } label: {
                    Label("画布背景", systemImage: "circle.lefthalf.filled")
                }
                .fixedSize()
                .help("画布背景（仅影响预览）")
            }
            .padding(10)
        }
        .overlay(alignment: .bottomLeading) {
            Text("单击选中 · 再次单击选中下层 · 滚轮缩放 · 拖动空白处平移")
                .font(.system(size: 10.5))
                .foregroundStyle(dark ? Color.white.opacity(0.32) : Color.black.opacity(0.35))
                .padding(.horizontal, 12)
                .padding(.vertical, 8)
                .allowsHitTesting(false)
        }
        .overlay(alignment: .bottomTrailing) {
            if studio.scene != nil {
                Button { studio.previewNextCandidate() } label: {
                    Label("预览切换动画", systemImage: "play.fill")
                }
                .buttonStyle(.borderless)
                .controlSize(.small)
                .padding(.horizontal, 10)
                .frame(height: 26)
                .background(dark ? Color.black.opacity(0.42) : Color.white.opacity(0.75), in: Capsule())
                .background(.ultraThinMaterial, in: Capsule())
                .overlay(Capsule().strokeBorder(dark ? Color.white.opacity(0.14) : Color.black.opacity(0.10), lineWidth: 0.5))
                .environment(\.colorScheme, dark ? .dark : .light)
                .padding(10)
            }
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
