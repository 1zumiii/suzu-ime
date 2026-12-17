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
                if !store.appearance.backgroundSource.isEmpty {
                    Toggle("还原像素画", isOn: Binding(
                        get: { store.appearance.backgroundRestorePixels },
                        set: { v in store.appearance.backgroundRestorePixels = v; store.reprocessBackground() }
                    ))
                }
                if let bg = store.skinBackground {
                    LabeledContent("处理结果") {
                        HStack(spacing: 8) {
                            if store.skinBusy { ProgressView().controlSize(.small) }
                            Text(store.appearance.backgroundPixelated
                                 ? String(localized: "像素画 \(bg.width)×\(bg.height)")
                                 : String(localized: "图片 \(bg.width)×\(bg.height)"))
                                .foregroundStyle(.secondary)
                        }
                    }
                }
                Picker("填充方式", selection: Binding(
                    get: { SkinFit(rawValue: store.appearance.backgroundFit) ?? .height },
                    set: { v in store.updateAppearance { $0.backgroundFit = v.rawValue } }
                )) {
                    Text("按高度裁切").tag(SkinFit.height)
                    Text("铺满").tag(SkinFit.fill)
                    Text("完整显示").tag(SkinFit.fit)
                    Text("平铺").tag(SkinFit.tile)
                }
                if SkinFit(rawValue: store.appearance.backgroundFit) == .height {
                    if !store.appearance.backgroundScroll {
                        Picker("对齐", selection: Binding(
                            get: { store.appearance.backgroundAlign },
                            set: { v in store.updateAppearance { $0.backgroundAlign = v } }
                        )) {
                            Text("左对齐").tag(0.0)
                            Text("居中").tag(0.5)
                            Text("右对齐").tag(1.0)
                        }
                        .pickerStyle(.segmented)
                        Picker("超出图片宽度时", selection: Binding(
                            get: { store.appearance.backgroundRepeat },
                            set: { v in store.updateAppearance { $0.backgroundRepeat = v } }
                        )) {
                            Text("显示底色").tag(false)
                            Text("重复拼接").tag(true)
                        }
                    }
                }
                // 滚动只在按高度裁切下有意义：其他填充方式下打开时自动切过去
                Toggle("缓慢滚动", isOn: Binding(
                    get: { store.appearance.backgroundScroll && store.appearance.backgroundFit == SkinFit.height.rawValue },
                    set: { v in store.updateAppearance {
                        $0.backgroundScroll = v
                        if v { $0.backgroundFit = SkinFit.height.rawValue }
                    } }
                ))
                if store.appearance.backgroundScroll && store.appearance.backgroundFit == SkinFit.height.rawValue {
                    sliderRow(
                        title: String(localized: "滚动速度"),
                        value: Binding(get: { store.appearance.backgroundScrollSpeed },
                                       set: { v in store.updateAppearance { $0.backgroundScrollSpeed = v } }),
                        range: AppearanceSettings.backgroundScrollSpeedRange, step: 1, unit: "pt/s"
                    )
                }
                colorRow(String(localized: "蒙版颜色"), hex: \.backgroundMaskHex)
                sliderRow(
                    title: String(localized: "蒙版不透明度"),
                    value: Binding(
                        get: { (store.appearance.backgroundMaskOpacity * 100).rounded() },
                        set: { v in store.updateAppearance { $0.backgroundMaskOpacity = v / 100 } }
                    ),
                    range: 0...95, step: 5, unit: "%"
                )
            }
        } header: {
            Text("背景图片")
        } footer: {
            Text("按高度裁切时图片保持原比例，候选框越宽露出越多，适合横向长图，也可以打开缓慢滚动。图片上方可以盖一层蒙版：深色蒙版配浅色文字，浅色蒙版配深色文字，能让候选更清楚。")
        }

        Section {
            imageRow(title: String(localized: "图片"), name: store.appearance.widgetSource,
                     choose: { store.chooseSkinImage(store.importWidget) }, remove: store.clearWidget)
            if !store.appearance.widgetSource.isEmpty {
                Toggle("去除纯色背景", isOn: Binding(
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
                // 100% 对应 40 pt 高
                sliderRow(
                    title: String(localized: "缩放"),
                    value: Binding(get: { (store.appearance.widgetSize / 40 * 100).rounded() },
                                   set: { v in store.updateAppearance { $0.widgetSize = v / 100 * 40 } }),
                    range: 40...400, step: 5, unit: "%"
                )
                Picker("锚点", selection: Binding(
                    get: { store.appearance.widgetAnchor },
                    set: { v in store.updateAppearance { $0.widgetAnchor = v; $0.widgetX = v == 0 ? 8 : (v == 1 ? -8 : 0) } }
                )) {
                    Text("左侧").tag(0.0)
                    Text("居中").tag(0.5)
                    Text("右侧").tag(1.0)
                }
                .pickerStyle(.segmented)
                sliderRow(
                    title: String(localized: "水平偏移"),
                    value: Binding(get: { store.appearance.widgetX },
                                   set: { v in store.updateAppearance { $0.widgetX = v } }),
                    range: AppearanceSettings.widgetXRange, step: 1, unit: "pt"
                )
                sliderRow(
                    title: String(localized: "垂直偏移"),
                    value: Binding(get: { store.appearance.widgetY },
                                   set: { v in store.updateAppearance { $0.widgetY = v } }),
                    range: AppearanceSettings.widgetYRange, step: 1, unit: "pt"
                )
            }
        } header: {
            Text("小挂件")
        } footer: {
            Text("支持 PNG、GIF 和 APNG，动图循环播放，仅在有候选时显示。在预览中拖动挂件可调整位置，松手后自动选择最近的锚点，候选框宽度变化时挂件随锚点移动。")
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
