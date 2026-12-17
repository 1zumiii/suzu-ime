import SwiftUI

/// 外观页“个性装饰”里的“图片边框”一节
extension AppearanceForm {
    @ViewBuilder
    var frameSection: some View {
        Section {
            Picker("导入方式", selection: Binding(
                get: { SkinFrameMode(rawValue: options.frameMode) ?? .whole },
                set: { v in store.updateAppearance { $0.frameMode = v.rawValue }; store.reloadFramePreview() }
            )) {
                Text("整张图").tag(SkinFrameMode.whole)
                Text("分块").tag(SkinFrameMode.pieces)
            }
            .pickerStyle(.segmented)
            if SkinFrameMode(rawValue: options.frameMode) == .pieces {
                ForEach(FramePiece.allCases, id: \.self) { piece in
                    frameImageRow(title: Self.pieceTitle(piece), name: options.framePieces[piece.rawValue] ?? "",
                                  choose: { store.chooseSkinImage { store.importFramePiece(piece, from: $0) } },
                                  remove: { store.clearFramePiece(piece) })
                }
            } else {
                frameImageRow(title: String(localized: "图片"), name: options.frameImage,
                              choose: { store.chooseSkinImage(store.importFrame) }, remove: store.clearFrame)
            }
            if !options.frameSource.isEmpty || !options.framePieces.isEmpty {
                Toggle("去除纯色背景", isOn: Binding(
                    get: { options.frameRemoveBackground },
                    set: { v in store.appearance.frameRemoveBackground = v; reprocessFrame() }
                ))
                Toggle("还原像素画", isOn: Binding(
                    get: { options.frameRestorePixels },
                    set: { v in store.appearance.frameRestorePixels = v; reprocessFrame() }
                ))
            }
            if !store.skinFrame.isEmpty {
                if SkinFrameMode(rawValue: options.frameMode) != .pieces {
                    LabeledContent("切线") {
                        HStack(spacing: 8) {
                            if store.skinBusy { ProgressView().controlSize(.small) }
                            Text(options.framePixelated ? String(localized: "像素画") : String(localized: "图片"))
                                .foregroundStyle(.secondary)
                            Button("自动", action: store.autoFrameSlices)
                        }
                    }
                    sliceRow(String(localized: "上切线"), \.frameSliceTop)
                    sliceRow(String(localized: "右切线"), \.frameSliceRight)
                    sliceRow(String(localized: "下切线"), \.frameSliceBottom)
                    sliceRow(String(localized: "左切线"), \.frameSliceLeft)
                }
                Picker("边的铺法", selection: Binding(
                    get: { SkinFrameEdge(rawValue: options.frameEdge) ?? .tile },
                    set: { v in store.updateAppearance { $0.frameEdge = v.rawValue } }
                )) {
                    Text("平铺").tag(SkinFrameEdge.tile)
                    Text("拉伸").tag(SkinFrameEdge.stretch)
                }
                .pickerStyle(.segmented)
                // 像素画按整数倍放大，每个像素画成 1～8 pt；普通图片按比例
                if options.framePixelated {
                    sliderRow(
                        title: String(localized: "缩放"),
                        value: Binding(get: { store.appearance.frameScale.rounded() },
                                       set: { v in store.updateAppearance { $0.frameScale = max(1, v.rounded()) } }),
                        range: 1...8, step: 1, unit: "×"
                    )
                } else {
                    sliderRow(
                        title: String(localized: "缩放"),
                        value: Binding(get: { (store.appearance.frameScale * 200).rounded() },
                                       set: { v in store.updateAppearance { $0.frameScale = v / 200 } }),
                        range: 50...400, step: 5, unit: "%"
                    )
                }
                Toggle("候选避开边框", isOn: Binding(
                    get: { options.framePadding },
                    set: { v in store.updateAppearance { $0.framePadding = v } }
                ))
            }
        } header: {
            Text("图片边框")
        } footer: {
            Text("整张图按九宫格切开：四角保持原样，四条边沿候选框伸缩，切线可自动识别或手动调。分块时四角和四边分别导入，角贴在候选框四角，边夹在两角之间、外沿对齐，角比边厚时向内突出。平铺的像素画边从两端向中间铺，两头都是完整的图案。")
        }
    }

    private func reprocessFrame() {
        if SkinFrameMode(rawValue: store.appearance.frameMode) == .pieces { store.reprocessFramePieces() } else { store.reprocessFrame() }
    }

    private func sliceRow(_ title: String, _ kp: WritableKeyPath<AppearanceSettings, Double>) -> some View {
        sliderRow(title: title,
                  value: Binding(get: { store.appearance[keyPath: kp] }, set: { v in store.setFrameSlice(kp, v) }),
                  range: 0...128, step: 1, unit: "px")
    }

    private func frameImageRow(title: String, name: String, choose: @escaping () -> Void, remove: @escaping () -> Void) -> some View {
        LabeledContent(title) {
            HStack(spacing: 8) {
                Text(name.isEmpty ? String(localized: "未设置") : String(localized: "已设置"))
                    .foregroundStyle(.secondary)
                Button(name.isEmpty ? String(localized: "选择图片…") : String(localized: "更换…"), action: choose)
                if !name.isEmpty { Button("移除", action: remove) }
            }
        }
    }

    static func pieceTitle(_ p: FramePiece) -> String {
        switch p {
        case .topLeft: return String(localized: "左上角")
        case .top: return String(localized: "上边")
        case .topRight: return String(localized: "右上角")
        case .left: return String(localized: "左边")
        case .right: return String(localized: "右边")
        case .bottomLeft: return String(localized: "左下角")
        case .bottom: return String(localized: "下边")
        case .bottomRight: return String(localized: "右下角")
        }
    }
}
