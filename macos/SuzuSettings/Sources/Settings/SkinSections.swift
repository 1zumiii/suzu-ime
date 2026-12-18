import AppKit
import SwiftUI

/// 外观页的“背景图片”和“小挂件”两节
extension AppearanceForm {
    @ViewBuilder
    var skinSections: some View {
        FoldSection("背景图片", id: "appearance.background", summary: Self.setSummary(options.backgroundImage),
                    expanded: true, locked: locked) {
            imageRow(title: String(localized: "图片"), name: options.backgroundImage,
                     choose: { store.chooseSkinImage(store.importBackground) }, remove: store.clearBackground)
            if !options.backgroundImage.isEmpty {
                if !options.backgroundSource.isEmpty {
                    Toggle("还原像素画", isOn: Binding(
                        get: { options.backgroundRestorePixels },
                        set: { v in store.appearance.backgroundRestorePixels = v; store.reprocessBackground() }
                    ))
                }
                if let bg = store.skinBackground {
                    LabeledContent("图片信息") {
                        HStack(spacing: 8) {
                            if store.skinBusy { ProgressView().controlSize(.small) }
                            Text(options.backgroundPixelated
                                 ? String(localized: "像素画 \(bg.width)×\(bg.height)")
                                 : String(localized: "图片 \(bg.width)×\(bg.height)"))
                                .foregroundStyle(.secondary)
                        }
                    }
                }
                Picker("填充方式", selection: Binding(
                    get: { SkinFit(rawValue: options.backgroundFit) ?? .height },
                    set: { v in store.updateAppearance { $0.backgroundFit = v.rawValue } }
                )) {
                    Text("适应高度").tag(SkinFit.height)
                    Text("铺满").tag(SkinFit.fill)
                    Text("完整显示").tag(SkinFit.fit)
                    Text("平铺").tag(SkinFit.tile)
                }
                if SkinFit(rawValue: options.backgroundFit) == .height {
                    if !options.backgroundScroll {
                        Picker("对齐", selection: Binding(
                            get: { options.backgroundAlign },
                            set: { v in store.updateAppearance { $0.backgroundAlign = v } }
                        )) {
                            Text("左对齐").tag(0.0)
                            Text("居中").tag(0.5)
                            Text("右对齐").tag(1.0)
                        }
                        .pickerStyle(.segmented)
                        Picker("图片宽度不足时", selection: Binding(
                            get: { options.backgroundRepeat },
                            set: { v in store.updateAppearance { $0.backgroundRepeat = v } }
                        )) {
                            Text("显示底色").tag(false)
                            Text("重复平铺").tag(true)
                        }
                    }
                }
                // 滚动只在按高度裁切下有意义：其他填充方式下打开时自动切过去
                Toggle("自动滚动", isOn: Binding(
                    get: { options.backgroundScroll && options.backgroundFit == SkinFit.height.rawValue },
                    set: { v in store.updateAppearance {
                        $0.backgroundScroll = v
                        if v { $0.backgroundFit = SkinFit.height.rawValue }
                    } }
                ))
                if options.backgroundScroll && options.backgroundFit == SkinFit.height.rawValue {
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
        } footer: {
            Text("横向长图可选“适应高度”。开启自动滚动后，图片会向左循环滚动。文字看不清时，可加深或调淡蒙版。")
        }

        FoldSection("小挂件", id: "appearance.widget", summary: Self.setSummary(options.widgetSource), locked: locked) {
            imageRow(title: String(localized: "图片"), name: options.widgetSource,
                     choose: { store.chooseSkinImage(store.importWidget) }, remove: store.clearWidget)
            if !options.widgetSource.isEmpty {
                Toggle("去除纯色背景", isOn: Binding(
                    get: { options.widgetRemoveBackground },
                    set: { v in store.appearance.widgetRemoveBackground = v; store.reprocessWidget() }
                ))
                Toggle("还原像素画", isOn: Binding(
                    get: { options.widgetRestorePixels },
                    set: { v in store.appearance.widgetRestorePixels = v; store.reprocessWidget() }
                ))
                if let widget = store.skinWidget {
                    LabeledContent("图片信息") {
                        HStack(spacing: 8) {
                            if store.skinBusy { ProgressView().controlSize(.small) }
                            Text(widgetSummary(widget)).foregroundStyle(.secondary)
                            if options.widgetPixelated && store.widgetHasSVG(options.widgetImage) {
                                Button("导出 SVG…", action: store.exportWidgetSVG)
                                    .controlSize(.small)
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
                Picker("对齐方式", selection: Binding(
                    get: { options.widgetAnchor },
                    set: { v in store.updateAppearance { $0.widgetAnchor = v; $0.widgetX = v == 0 ? 8 : (v == 1 ? -8 : 0) } }
                )) {
                    Text("左侧").tag(0.0)
                    Text("居中").tag(0.5)
                    Text("右侧").tag(1.0)
                }
                .pickerStyle(.segmented)
                Toggle("水平翻转", isOn: Binding(
                    get: { options.widgetFlipped },
                    set: { v in store.updateAppearance { $0.widgetFlipped = v } }
                ))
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
        } footer: {
            Text("拖动预览中的挂件即可调整位置。挂件只在候选词出现时显示。支持 PNG、GIF 和 APNG，动图会循环播放。")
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
            .controlSize(.small)
        }
    }

    static func setSummary(_ name: String) -> String {
        name.isEmpty ? String(localized: "未设置") : String(localized: "已设置")
    }

    private func widgetSummary(_ w: SkinAnimation) -> String {
        let size = "\(Int(w.pixelSize.width))×\(Int(w.pixelSize.height))"
        let kind = options.widgetPixelated ? String(localized: "像素画") : String(localized: "图片")
        return w.isAnimated ? String(localized: "\(kind) \(size)，\(w.frames.count) 帧") : "\(kind) \(size)"
    }
}

/// 设置页预览里的挂件：与候选框用同一套图层动画
struct SkinWidgetPreview: NSViewRepresentable {
    let anim: SkinAnimation
    let pixelated: Bool
    var flipped = false

    func makeNSView(context: Context) -> NSView {
        let view = NSView()
        view.wantsLayer = true
        return view
    }

    func updateNSView(_ view: NSView, context: Context) {
        guard let layer = view.layer else { return }
        let key = ObjectIdentifier(anim.frames[0])
        if context.coordinator.key != key || context.coordinator.pixelated != pixelated || context.coordinator.flipped != flipped {
            context.coordinator.key = key
            context.coordinator.pixelated = pixelated
            context.coordinator.flipped = flipped
            SkinImages.apply(anim, to: layer, pixelated: pixelated, flipped: flipped)
        }
    }

    func makeCoordinator() -> Coordinator { Coordinator() }

    final class Coordinator {
        var key: ObjectIdentifier?
        var pixelated = false
        var flipped = false
    }
}
