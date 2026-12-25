import SwiftUI

/// 属性栏里的“边缘装饰”
extension AppearanceForm {
    @ViewBuilder
    var frameSection: some View {
        Section {
            VStack(spacing: 12) {
                HStack {
                    Text("类型")
                    Spacer()
                    Picker("类型", selection: Binding(
                        get: { SkinFrameMode(rawValue: options.frameMode) ?? .whole },
                        set: { v in store.updateAppearance { $0.frameMode = v.rawValue }; store.reloadFramePreview() }
                    )) {
                        Text("九宫格").tag(SkinFrameMode.whole)
                        Text("分块拼接").tag(SkinFrameMode.pieces)
                    }
                    .labelsHidden()
                    .pickerStyle(.segmented)
                    .fixedSize()
                    .tint(SyzygyTheme.accent)
                }
                if options.frameMode == SkinFrameMode.pieces.rawValue {
                    pieceEditor
                }
            }
            .padding(.vertical, 5)
            if options.frameMode == SkinFrameMode.whole.rawValue {
                frameImageRow(title: String(localized: "图片"), name: options.frameImage,
                              choose: { store.chooseSkinImage(store.importFrame) }, remove: store.clearFrame)
                if !options.frameSource.isEmpty {
                    Toggle("去除纯色背景", isOn: Binding(
                        get: { options.frameRemoveBackground },
                        set: { v in store.appearance.frameRemoveBackground = v; store.reprocessFrame() }
                    ))
                    Toggle("还原像素画", isOn: Binding(
                        get: { options.frameRestorePixels },
                        set: { v in store.appearance.frameRestorePixels = v; store.reprocessFrame() }
                    ))
                }
                if !store.skinFrame.isEmpty {
                    LabeledContent("切片位置") {
                        HStack(spacing: 8) {
                            if store.skinBusy { ProgressView().controlSize(.small) }
                            Text(options.framePixelated ? String(localized: "像素画") : String(localized: "图片"))
                                .foregroundStyle(.secondary)
                            Button("自动识别", action: store.autoFrameSlices)
                                .controlSize(.small)
                        }
                    }
                    sliceSides
                    Picker("边缘填充", selection: Binding(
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
                }
            }
        } footer: {
            if options.frameMode != SkinFrameMode.pieces.rawValue {
                Text("导入一张边框图，自动识别四角和四边。")
            }
        }
        .disabled(locked || store.skinBusy)
    }

    @ViewBuilder
    private var pieceEditor: some View {
        ViewThatFits(in: .horizontal) {
            HStack(spacing: 16) {
                pieceGrid
                pieceInspector.frame(minWidth: 242, idealWidth: 242, maxWidth: .infinity)
            }
            VStack(spacing: 14) {
                pieceGrid
                pieceInspector
            }
        }
        .padding(.horizontal, 12)
        .padding(.vertical, 14)
        .background(.primary.opacity(0.025), in: RoundedRectangle(cornerRadius: 12))
        .overlay {
            RoundedRectangle(cornerRadius: 12).strokeBorder(.primary.opacity(0.08))
                .allowsHitTesting(false)
        }
        .onAppear {
            if selectedPiece == nil {
                selectedPiece = FramePiece.allCases.first { options.framePieces[$0.rawValue] != nil }
            }
        }
    }

    private var pieceGrid: some View {
        func cell(_ piece: FramePiece) -> some View {
            FrameCell(piece: piece, image: store.skinFrame[piece], selected: selectedPiece == piece) {
                NumericField.commitPending()
                selectedPiece = piece
            }
        }
        return VStack(spacing: 12) {
            Grid(horizontalSpacing: 4, verticalSpacing: 4) {
                GridRow { cell(.topLeft); cell(.top); cell(.topRight) }
                GridRow {
                    cell(.left)
                    Text("候选框").font(.caption).foregroundStyle(.secondary)
                        .frame(width: FrameCell.center, height: FrameCell.center)
                        .background(.quaternary, in: RoundedRectangle(cornerRadius: 7))
                    cell(.right)
                }
                GridRow { cell(.bottomLeft); cell(.bottom); cell(.bottomRight) }
            }
            Text("已设置 \(store.skinFrame.count) / 8 个位置")
                .font(.callout.monospacedDigit())
                .foregroundStyle(.secondary)
        }
    }

    private var pieceInspector: some View {
        VStack(alignment: .leading, spacing: 8) {
            if let piece = selectedPiece {
                let exists = options.framePieces[piece.rawValue] != nil
                HStack(spacing: 8) {
                    Text(Self.pieceTitle(piece)).fontWeight(.medium)
                    if store.skinBusy { ProgressView().controlSize(.small) }
                    Spacer(minLength: 0)
                    // 与表单里的图片行用同一种小号按钮，彼此留出间距，省略号不会被看成文字截断。
                    HStack(spacing: 6) {
                        Button(exists ? String(localized: "更换…") : String(localized: "选择图片…")) {
                            store.chooseSkinImage { store.importFramePiece(piece, from: $0) }
                        }
                        if exists {
                            Button("移除") { store.clearFramePiece(piece) }
                            Button {
                                store.reprocessPiece(piece) { $0 = FramePart() }
                            } label: {
                                Image(systemName: "arrow.counterclockwise")
                            }
                            .buttonStyle(.borderless)
                            .help("恢复默认")
                            .accessibilityLabel("恢复当前位置的默认设置")
                        }
                    }
                    .controlSize(.small)
                    .fixedSize()
                }
                if exists {
                    Divider()
                    partControls(piece)
                    Divider()
                    ViewThatFits(in: .horizontal) {
                        HStack(spacing: 16) { processingControls(piece) }
                        VStack(alignment: .leading, spacing: 10) { processingControls(piece) }
                    }
                    .toggleStyle(.switch)
                    .controlSize(.mini)
                    .tint(SyzygyTheme.accent)
                }
            } else {
                Text("选择一条边或一个角").foregroundStyle(.secondary)
            }
        }
        .frame(maxWidth: .infinity, alignment: .leading)
    }

    @ViewBuilder
    private func partControls(_ piece: FramePiece) -> some View {
        let part = options.partOptions[piece.rawValue] ?? FramePart()
        if !piece.isCorner {
            HStack {
                Text("边缘填充")
                Spacer(minLength: 8)
                Picker("边缘填充", selection: Binding(
                    get: { part.edge },
                    set: { v in store.updatePart(piece) { $0.edge = v } }
                )) {
                    Text("平铺").tag(SkinFrameEdge.tile)
                    Text("拉伸").tag(SkinFrameEdge.stretch)
                }
                .pickerStyle(.segmented)
                .labelsHidden()
                .frame(width: 128)
            }
        }
        let factor = part.pixelated ? 1.0 : 200.0
        sliderRow(title: String(localized: "缩放"),
                  value: Binding(get: { (store.appearance.part(piece).scale * factor).rounded() },
                                 set: { v in store.updatePart(piece) { $0.scale = v / factor } }),
                  range: part.pixelated ? 1...8 : 50...400, step: part.pixelated ? 1 : 5,
                  unit: part.pixelated ? "×" : "%", compact: true)
            .id("scale-\(piece.rawValue)-\(part.pixelated)")
        offsetRow(piece, String(localized: "X 轴偏移"), \.x)
        offsetRow(piece, String(localized: "Y 轴偏移"), \.y)
    }

    @ViewBuilder
    private func processingControls(_ piece: FramePiece) -> some View {
        let part = options.partOptions[piece.rawValue] ?? FramePart()
        Toggle("去除纯色背景", isOn: Binding(
            get: { part.removeBackground },
            set: { v in store.reprocessPiece(piece) { $0.removeBackground = v } }
        ))
        Toggle("还原像素画", isOn: Binding(
            get: { part.restorePixels },
            set: { v in store.reprocessPiece(piece) { $0.restorePixels = v } }
        ))
    }

    private func offsetRow(_ piece: FramePiece, _ title: String, _ key: WritableKeyPath<FramePart, Double>) -> some View {
        sliderRow(title: title,
                  value: Binding(get: { store.appearance.part(piece)[keyPath: key] },
                                 set: { v in store.updatePart(piece) { $0[keyPath: key] = v } }),
                  range: FramePart.offsetRange, step: 0.5, unit: "pt", compact: true)
            .id("\(piece.rawValue)-\(title)")
    }

    /// 切片位置：图标选边，下面调这条边
    private var sliceSides: some View {
        let keys: [(cell: StrokeModel.Cell, title: String, key: WritableKeyPath<AppearanceSettings, Double>)] = [
            (.top, String(localized: "距顶部"), \.frameSliceTop), (.right, String(localized: "距右侧"), \.frameSliceRight),
            (.bottom, String(localized: "距底部"), \.frameSliceBottom), (.left, String(localized: "距左侧"), \.frameSliceLeft),
        ]
        return SideSliders(sides: {
            let a = store.appearance
            return keys.map { k in
                let v = a[keyPath: k.key]
                return SideSliders.Side(cell: k.cell, title: k.title, on: v > 0, value: "\(NumericField.format(v, step: 1)) px")
            }
        }) { side in
            guard let k = keys.first(where: { $0.cell == side.cell }) else { return AnyView(EmptyView()) }
            return AnyView(sliceRow(k.title, k.key))
        }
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
            .controlSize(.small)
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

/// 悬停只更新当前格，避免鼠标经过九宫格时刷新整张表单。
private struct FrameCell: View {
    let piece: FramePiece
    let image: CGImage?
    let selected: Bool
    static let center: CGFloat = 52
    static let corner: CGFloat = 28
    let select: () -> Void
    @State private var hovered = false

    var body: some View {
        let horizontal = piece == .top || piece == .bottom
        let vertical = piece == .left || piece == .right
        return Button(action: select) {
            ZStack {
                RoundedRectangle(cornerRadius: 7)
                    .fill(selected ? SyzygyTheme.accent.opacity(0.22) : Color.secondary.opacity(0.10))
                if let image {
                    Image(decorative: image, scale: 1)
                        .resizable().scaledToFit().padding(3)
                } else {
                    Image(systemName: "plus").font(.caption)
                        .foregroundStyle(selected || hovered ? SyzygyTheme.accent : Color.secondary.opacity(0.65))
                }
                RoundedRectangle(cornerRadius: 7)
                    .strokeBorder(selected ? SyzygyTheme.accent : Color.secondary.opacity(0.42),
                                  style: StrokeStyle(lineWidth: selected ? 2 : 1,
                                                     dash: image == nil && !selected ? [3, 3] : []))
            }
            .frame(width: horizontal ? Self.center : Self.corner, height: vertical ? Self.center : Self.corner)
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .onHover { hovered = $0 }
        .help(AppearanceForm.pieceTitle(piece))
        .accessibilityLabel(AppearanceForm.pieceTitle(piece))
        .accessibilityValue(image == nil ? Text("未设置") : Text("已设置"))
        .accessibilityAddTraits(selected ? .isSelected : [])
    }
}
