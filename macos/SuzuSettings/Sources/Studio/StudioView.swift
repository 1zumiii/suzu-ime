import SwiftUI

/// 中央实时渲染视口：覆盖层开关（辅助线 / 灯光标）、缩放与底色、场景实体画布快捷动作、底部引擎读数
struct StudioStage: View {
    @ObservedObject var store: SettingsStore
    let studio: SceneStudio
    let canvas: CanvasState
    @AppStorage("studio.backdrop") private var backdrop = PreviewBackdrop.dark
    @AppStorage("studio.showGuides") private var showGuides = true
    @AppStorage("studio.pinLights") private var pinLights = false
    @Environment(\.colorScheme) private var colorScheme

    private var dark: Bool {
        switch backdrop {
        case .system: colorScheme == .dark
        case .light: false
        case .dark: true
        }
    }

    private var selectedLabel: String {
        studio.structure.first { $0.target == studio.selected }?.name ?? String(localized: "未选中")
    }

    var body: some View {
        ZStack {
            (dark ? Color(red: 0.068, green: 0.068, blue: 0.088) : SyzygyTheme.lightPreviewWell)
            StudioCanvas(
                store: store,
                studio: studio,
                state: canvas,
                dark: dark,
                showGuides: showGuides,
                pinLights: pinLights,
                appearance: store.appearance,
                draft: studio.draft,
                selected: studio.selected,
                highlighted: studio.previewHighlighted,
                states: [studio.itemActive, studio.pagerDisabled],
                hold: studio.stateHold
            )
            .opacity(canvas.loading ? 0 : 1)
        }
        .overlay(alignment: .topLeading) {
            HStack(spacing: 6) {
                OverlayTogglePill(
                    dark: dark,
                    active: showGuides,
                    title: String(localized: "辅助线"),
                    symbol: "viewfinder"
                ) { showGuides.toggle() }
                if studio.sceneActive {
                    OverlayTogglePill(
                        dark: dark,
                        active: pinLights,
                        title: String(localized: "灯光标记"),
                        symbol: "sun.max"
                    ) { pinLights.toggle() }
                }
            }
            .padding(10)
        }
        .overlay(alignment: .top) {
            if let part = studio.part, studio.editable {
                partQuickBar(part)
                    .padding(.top, 10)
            }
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
                    Text(verbatim: canvas.label).monospacedDigit()
                }
                .fixedSize()
                .help("画布缩放")

                Divider().frame(height: 13).opacity(0.35)

                Button { canvas.fit() } label: {
                    Text("适应").font(.system(size: 11.5))
                }
                .help("适应窗口（⌘0）")

                Divider().frame(height: 13).opacity(0.35)

                Menu {
                    Picker("画布背景", selection: $backdrop) {
                        ForEach(PreviewBackdrop.allCases) { Text($0.title).tag($0) }
                    }
                    .pickerStyle(.inline)
                } label: {
                    Label("画布背景", systemImage: "circle.lefthalf.filled")
                        .labelStyle(.iconOnly)
                }
                .fixedSize()
                .help("画布背景（仅影响预览）")
            }
            .padding(10)
        }
        .overlay(alignment: .bottomLeading) {
            telemetryBadge
                .padding(.horizontal, 10)
                .padding(.vertical, 8)
                .allowsHitTesting(false)
        }
        .overlay(alignment: .bottomTrailing) {
            Text("单击选中 · 再次单击选下层 · 滚轮缩放 · 拖动空白处平移")
                .font(.system(size: 10.5))
                .foregroundStyle(dark ? Color.white.opacity(0.30) : Color.black.opacity(0.38))
                .padding(.horizontal, 12)
                .padding(.vertical, 9)
                .allowsHitTesting(false)
        }
    }

    /// 选中场景实体时在视口顶中浮出的高频画布操作条（不含重复属性字段）
    private func partQuickBar(_ part: ScenePartID) -> some View {
        let shown = studio.isShown(part)
        return HStack(spacing: 2) {
            quickButton("复制") { studio.duplicatePart() }
            if part.kind != .light {
                quickButton("上移") { studio.moveLayer(part, .forward) }
                    .disabled(!studio.canMoveLayer(part, .forward))
                quickButton("下移") { studio.moveLayer(part, .backward) }
                    .disabled(!studio.canMoveLayer(part, .backward))
            }
            quickButton(shown ? "隐藏" : "显示") { studio.setShown(part, !shown) }
            Divider().frame(height: 12).opacity(0.35).padding(.horizontal, 2)
            Button { studio.deletePart() } label: {
                Text("删除")
                    .font(.system(size: 11.5))
                    .foregroundStyle(Color.red.opacity(0.9))
                    .padding(.horizontal, 7)
                    .frame(height: 22)
            }
            .buttonStyle(.plain)
        }
        .padding(.horizontal, 4)
        .frame(height: 28)
        .background(dark ? Color.black.opacity(0.58) : Color.white.opacity(0.86), in: RoundedRectangle(cornerRadius: 8))
        .background(.ultraThinMaterial, in: RoundedRectangle(cornerRadius: 8))
        .overlay(RoundedRectangle(cornerRadius: 8).strokeBorder(dark ? Color.white.opacity(0.14) : Color.black.opacity(0.12), lineWidth: 0.75))
        .environment(\.colorScheme, dark ? .dark : .light)
    }

    private func quickButton(_ title: LocalizedStringKey, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Text(title)
                .font(.system(size: 11.5))
                .padding(.horizontal, 7)
                .frame(height: 22)
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
    }

    private var telemetryBadge: some View {
        let count = studio.scene?.parts.count ?? 0
        return HStack(spacing: 6) {
            Text(studio.sceneActive ? "场景模式" : "普通模式")
                .fontWeight(.medium)
                .foregroundStyle(dark ? Color.white.opacity(0.72) : Color.black.opacity(0.68))
            if count > 0 {
                Text("·").opacity(0.4)
                Text("\(count) 个部件").monospacedDigit()
            }
            Text("·").opacity(0.4)
            Text(studio.selected == .nothing ? "未选中" : "已选中：\(selectedLabel)")
                .lineLimit(1)
        }
        .font(.system(size: 10.5))
        .foregroundStyle(dark ? Color.white.opacity(0.46) : Color.black.opacity(0.5))
        .padding(.horizontal, 8)
        .padding(.vertical, 4)
        .background(dark ? Color.black.opacity(0.36) : Color.white.opacity(0.65), in: RoundedRectangle(cornerRadius: 6))
        .overlay(RoundedRectangle(cornerRadius: 6).strokeBorder(dark ? Color.white.opacity(0.08) : Color.black.opacity(0.08), lineWidth: 0.5))
    }
}

private struct OverlayTogglePill: View {
    let dark: Bool
    let active: Bool
    let title: String
    let symbol: String
    let action: () -> Void

    var body: some View {
        Button(action: action) {
            HStack(spacing: 4) {
                Image(systemName: symbol).font(.system(size: 10.5))
                Text(title).font(.system(size: 11.5, weight: active ? .medium : .regular))
            }
            .foregroundStyle(active ? AnyShapeStyle(SyzygyTheme.accent) : AnyShapeStyle(.secondary))
            .padding(.horizontal, 9)
            .frame(height: 28)
            .background(
                active
                    ? SyzygyTheme.accent.opacity(dark ? 0.22 : 0.14)
                    : (dark ? Color.black.opacity(0.44) : Color.white.opacity(0.78)),
                in: RoundedRectangle(cornerRadius: 7)
            )
            .background(.ultraThinMaterial, in: RoundedRectangle(cornerRadius: 7))
            .overlay(
                RoundedRectangle(cornerRadius: 7)
                    .strokeBorder(active ? SyzygyTheme.accent.opacity(0.5) : (dark ? Color.white.opacity(0.14) : Color.black.opacity(0.10)), lineWidth: 0.75)
            )
            .environment(\.colorScheme, dark ? .dark : .light)
        }
        .buttonStyle(.plain)
    }
}

/// 浮在画布上的一组小按钮，随画布底色切换深浅材质，免得浅色模式下在暗画布上浮出灰白胶囊
private struct HudPill<Content: View>: View {
    let dark: Bool
    @ViewBuilder var content: Content

    var body: some View {
        HStack(spacing: 7) { content }
            .buttonStyle(.borderless)
            .menuStyle(.borderlessButton)
            .controlSize(.small)
            .padding(.horizontal, 9)
            .frame(height: 28)
            .background(dark ? Color.black.opacity(0.44) : Color.white.opacity(0.78), in: RoundedRectangle(cornerRadius: 7))
            .background(.ultraThinMaterial, in: RoundedRectangle(cornerRadius: 7))
            .overlay(RoundedRectangle(cornerRadius: 7).strokeBorder(dark ? Color.white.opacity(0.14) : Color.black.opacity(0.10), lineWidth: 0.75))
            .environment(\.colorScheme, dark ? .dark : .light)
    }
}
