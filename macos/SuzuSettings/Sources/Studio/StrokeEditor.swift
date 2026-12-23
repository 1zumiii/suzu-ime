import SwiftUI

/// 分别设置描边的四边和四角。普通样式的候选框、选中框和场景里的底板共用，各自说明怎么读、怎么改
@MainActor
struct StrokeModel {
    /// 值是 scene.edit 的 outline.segment 里的 group
    enum Group: String { case sides, corners, spans }

    var parts: StrokeParts
    var segment: (Bool) -> Void
    var set: ([(Group, Int)], Double) -> Void
    var round: (Bool) -> Void
    var leftBar: () -> Void

    /// 九宫格从左到右、从上到下
    enum Cell: Int, CaseIterable {
        case topLeft, top, topRight, left, all, right, bottomLeft, bottom, bottomRight

        var title: String {
            switch self {
            case .topLeft: String(localized: "左上角")
            case .top: String(localized: "上边")
            case .topRight: String(localized: "右上角")
            case .left: String(localized: "左边")
            case .all: String(localized: "全部")
            case .right: String(localized: "右边")
            case .bottomLeft: String(localized: "左下角")
            case .bottom: String(localized: "下边")
            case .bottomRight: String(localized: "右下角")
            }
        }
        var side: Int? { switch self { case .top: 0; case .right: 1; case .bottom: 2; case .left: 3; default: nil } }
        var corner: Int? { switch self { case .topLeft: 0; case .topRight: 1; case .bottomRight: 2; case .bottomLeft: 3; default: nil } }
    }

    /// 一个位置的粗细；“全部”取最粗的
    func width(_ c: Cell) -> Double { c.side.map { parts.sides[$0] } ?? c.corner.map { parts.corners[$0] } ?? parts.widest }
    func setWidth(_ c: Cell, _ v: Double) {
        guard parts.segmented, v.isFinite, v != width(c) else { return }
        if let i = c.side { set([(Group.sides, i)], v) }
        else if let i = c.corner { set([(Group.corners, i)], v) }
        else { set((0..<4).flatMap { [(Group.sides, $0), (Group.corners, $0)] }, v) }
    }

    /// 边占的长度，百分比。角没有长度可调：它占的就是相邻两边让出来的部分
    func span(_ c: Cell) -> Double { ((c.side.map { parts.spans[$0] } ?? parts.spans.max() ?? 0) * 100).rounded() }
    func setSpan(_ c: Cell, _ v: Double) {
        guard parts.segmented, c.corner == nil, v.isFinite, v != span(c) else { return }
        let sides = c.side.map { [$0] } ?? [0, 1, 2, 3]
        set(sides.map { (Group.spans, $0) }, (v * 100).rounded() / 10000)
    }
}

/// 描边的边和角：开关、九宫格、选中位置的粗细和长度
struct StrokeEditor: View {
    let model: StrokeModel
    let slider: (_ title: String, _ value: Binding<Double>, _ range: ClosedRange<Double>, _ step: Double, _ unit: String) -> AnyView
    @State private var cell = StrokeModel.Cell.all

    var body: some View {
        Toggle("独立设置边角", isOn: Binding(get: { model.parts.segmented }, set: { if $0 != model.parts.segmented { model.segment($0) } }))
        if model.parts.segmented {
            grid
            slider(String(localized: "\(cell.title)粗细"), Binding(get: { model.width(cell) }, set: { model.setWidth(cell, $0) }), 0...8, 0.25, "pt")
            if cell.corner == nil {
                slider(String(localized: "长度"), Binding(get: { model.span(cell) }, set: { model.setSpan(cell, $0) }), 0...100, 5, "%")
            }
            Toggle("圆头端点", isOn: Binding(get: { model.parts.round }, set: { if $0 != model.parts.round { model.round($0) } }))
        }
        HStack {
            Spacer()
            Button("左侧强调条") { model.leftBar() }.controlSize(.small)
        }
    }

    private var grid: some View {
        LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: 4), count: 3), spacing: 4) {
            ForEach(StrokeModel.Cell.allCases, id: \.self) { c in
                let selected = c == cell, on = model.width(c) > 0
                Button { cell = c } label: {
                    Text(c.title)
                        .font(.callout)
                        .foregroundStyle(on ? .primary : .secondary)
                        .frame(maxWidth: .infinity, minHeight: 28)
                        .overlay {
                            RoundedRectangle(cornerRadius: 6)
                                .strokeBorder(selected ? AnyShapeStyle(.tint) : AnyShapeStyle(.separator), lineWidth: selected ? 2 : 1)
                        }
                        .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .accessibilityValue(on ? "\(model.width(c).formatted()) pt" : String(localized: "不画"))
                .accessibilityAddTraits(selected ? .isSelected : [])
            }
        }
    }
}
