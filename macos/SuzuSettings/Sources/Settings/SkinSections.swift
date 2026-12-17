import AppKit
import SwiftUI

/// 外观页的“背景图片”和“小挂件”两节
extension AppearanceView {
    @ViewBuilder
    var skinSections: some View {
        Section {
            imageRow(title: String(localized: "图片"), name: store.appearance.backgroundImage,
                     choose: { store.chooseSkinImage(store.importBackground) }, remove: store.clearBackground)
            if !store.appearance.backgroundImage.isEmpty {
                Picker("填充方式", selection: Binding(
                    get: { SkinFit(rawValue: store.appearance.backgroundFit) ?? .fill },
                    set: { v in store.updateAppearance { $0.backgroundFit = v.rawValue } }
                )) {
                    Text("铺满").tag(SkinFit.fill)
                    Text("完整显示").tag(SkinFit.fit)
                    Text("平铺").tag(SkinFit.tile)
                }
                sliderRow(
                    title: String(localized: "图片不透明度"),
                    value: Binding(
                        get: { (store.appearance.backgroundOpacity * 100).rounded() },
                        set: { v in store.updateAppearance { $0.backgroundOpacity = v / 100 } }
                    ),
                    range: 5...100, step: 5, unit: "%"
                )
            }
        } header: {
            Text("背景图片")
        } footer: {
            Text("图片画在候选框底色上面。调低不透明度可以让候选文字更清楚。")
        }

        Section {
            imageRow(title: String(localized: "图片"), name: store.appearance.widgetSource,
                     choose: { store.chooseSkinImage(store.importWidget) }, remove: store.clearWidget)
            if !store.appearance.widgetSource.isEmpty {
                Toggle("去掉纯色背景", isOn: Binding(
                    get: { store.appearance.widgetRemoveBackground },
                    set: { v in store.appearance.widgetRemoveBackground = v; store.reprocessWidget() }
                ))
                Toggle("还原像素画", isOn: Binding(
                    get: { store.appearance.widgetRestorePixels },
                    set: { v in store.appearance.widgetRestorePixels = v; store.reprocessWidget() }
                ))
                if let widget = store.skinWidget {
                    LabeledContent("处理结果") {
                        HStack(spacing: 8) {
                            if store.skinBusy { ProgressView().controlSize(.small) }
                            Text(widgetSummary(widget)).foregroundStyle(.secondary)
                            if store.appearance.widgetPixelated && store.widgetHasSVG {
                                Button("导出 SVG…", action: store.exportWidgetSVG)
                            }
                        }
                    }
                }
                Picker("位置", selection: Binding(
                    get: { SkinWidgetPosition(rawValue: store.appearance.widgetPosition) ?? .topRight },
                    set: { v in store.updateAppearance { $0.widgetPosition = v.rawValue } }
                )) {
                    Text("左上").tag(SkinWidgetPosition.topLeft)
                    Text("右上").tag(SkinWidgetPosition.topRight)
                    Text("左侧").tag(SkinWidgetPosition.left)
                    Text("右侧").tag(SkinWidgetPosition.right)
                }
                sliderRow(
                    title: String(localized: "挂件高度"),
                    value: Binding(get: { store.appearance.widgetSize },
                                   set: { v in store.updateAppearance { $0.widgetSize = v } }),
                    range: 16...160, step: 1, unit: "pt"
                )
                sliderRow(
                    title: String(localized: "水平偏移"),
                    value: Binding(get: { store.appearance.widgetOffsetX },
                                   set: { v in store.updateAppearance { $0.widgetOffsetX = v } }),
                    range: -AppearanceSettings.widgetOffsetXRange...AppearanceSettings.widgetOffsetXRange, step: 1, unit: "pt"
                )
                sliderRow(
                    title: String(localized: "垂直偏移"),
                    value: Binding(get: { store.appearance.widgetOffsetY },
                                   set: { v in store.updateAppearance { $0.widgetOffsetY = v } }),
                    range: -AppearanceSettings.widgetOffsetYRange...AppearanceSettings.widgetOffsetYRange, step: 1, unit: "pt"
                )
            }
        } header: {
            Text("小挂件")
        } footer: {
            Text("支持 PNG、GIF、APNG 等格式，动图会循环播放。可以在上方预览里直接拖动挂件。挂件只在有候选时显示。")
        }
    }

    private func imageRow(title: String, name: String, choose: @escaping () -> Void, remove: @escaping () -> Void) -> some View {
        LabeledContent(title) {
            HStack(spacing: 8) {
                Text(name.isEmpty ? String(localized: "未设置") : String(localized: "已设置"))
                    .foregroundStyle(.secondary)
                Button(name.isEmpty ? String(localized: "选择图片…") : String(localized: "更换…"), action: choose)
                if !name.isEmpty { Button("移除", action: remove) }
            }
        }
    }

    private func widgetSummary(_ w: SkinAnimation) -> String {
        let size = "\(Int(w.pixelSize.width))×\(Int(w.pixelSize.height))"
        let kind = store.appearance.widgetPixelated ? String(localized: "像素画") : String(localized: "图片")
        return w.isAnimated ? String(localized: "\(kind) \(size)，\(w.frames.count) 帧") : "\(kind) \(size)"
    }
}

/// 设置页预览里的挂件：与候选框用同一套图层动画
struct SkinWidgetPreview: NSViewRepresentable {
    let anim: SkinAnimation
    let pixelated: Bool

    func makeNSView(context: Context) -> NSView {
        let view = NSView()
        view.wantsLayer = true
        return view
    }

    func updateNSView(_ view: NSView, context: Context) {
        guard let layer = view.layer else { return }
        let key = ObjectIdentifier(anim.frames[0])
        if context.coordinator.key != key || context.coordinator.pixelated != pixelated {
            context.coordinator.key = key
            context.coordinator.pixelated = pixelated
            SkinImages.apply(anim, to: layer, pixelated: pixelated)
        }
    }

    func makeCoordinator() -> Coordinator { Coordinator() }

    final class Coordinator {
        var key: ObjectIdentifier?
        var pixelated = false
    }
}
