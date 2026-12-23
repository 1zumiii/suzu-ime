import SwiftUI

/// 分别设置描边的四边和四角。普通样式的候选框、选中框和场景里的底板共用，各自说明怎么读、怎么改
@MainActor
struct StrokeModel {
    /// 值是 scene.edit 的 outline.segment 里的 group
    enum Group: String { case sides, corners, spans }

    /// 建好时的样子，界面照它显示；改完以后的要重新 read
    let parts: StrokeParts
    let read: () -> StrokeParts
    let segment: (Bool) -> Void
    let set: ([(Group, Int)], Double) -> Void
    let round: (Bool) -> Void
    let leftBar: () -> Void

    init(read: @escaping () -> StrokeParts, segment: @escaping (Bool) -> Void, set: @escaping ([(Group, Int)], Double) -> Void,
         round: @escaping (Bool) -> Void, leftBar: @escaping () -> Void) {
        parts = read()
        (self.read, self.segment, self.set, self.round, self.leftBar) = (read, segment, set, round, leftBar)
    }

    /// 按所在方位从左到右、从上到下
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

    /// 四边一样粗的完整边框；原来没有描边时给一个看得见的粗细
    func whole() {
        // 整圈的粗细不在 sides 里，先展开成边和角，才知道现在有没有描边；旧的“只分四边”也一并收成整圈
        if !parts.segmented { segment(true) }
        if read().widest <= 0 { set((0..<4).flatMap { [(Group.sides, $0), (Group.corners, $0)] }, 1.5) }
        segment(false)
    }

    /// 只留底部一条细线
    func bottomLine() {
        if !parts.segmented { segment(true) }
        set([0, 1, 3].map { (Group.sides, $0) } + (0..<4).map { (Group.corners, $0) }, 0)
        set([(Group.sides, 2)], 2)
        set([(Group.spans, 2)], 1)
        if read().round { round(false) }
    }

    /// 只留四个角
    func cornersOnly() {
        if !parts.segmented { segment(true) }
        set((0..<4).map { (Group.sides, $0) }, 0)
        set((0..<4).map { (Group.corners, $0) }, 2)
        set((0..<4).map { (Group.spans, $0) }, 0.7)
        if !read().round { round(true) }
    }
}

/// 描边的边和角：开关、一行预设、一排图标选位置，再调选中位置的粗细和长度
struct StrokeEditor: View {
    let model: StrokeModel
    let slider: (_ title: String, _ value: Binding<Double>, _ range: ClosedRange<Double>, _ step: Double, _ unit: String) -> AnyView
    @State private var cell = StrokeModel.Cell.all

    /// 图标的顺序：全部 | 上 右 下 左 | 左上 右上 右下 左下
    private static let order: [[StrokeModel.Cell]] = [[.all], [.top, .right, .bottom, .left], [.topLeft, .topRight, .bottomRight, .bottomLeft]]

    var body: some View {
        Toggle("独立设置边角", isOn: Binding(get: { model.parts.segmented }, set: { if $0 != model.parts.segmented { model.segment($0) } }))
        HStack(spacing: 6) {
            preset("完整", help: "四边统一的完整边框", select: .all) { model.whole() }
            preset("左侧条", help: "只留左侧强调条", select: .left) { model.leftBar() }
            preset("底边线", help: "只留底部细线", select: .bottom) { model.bottomLine() }
            preset("四角", help: "只留四个角", select: .all) { model.cornersOnly() }
        }
        .controlSize(.small)
        if model.parts.segmented {
            bar
            slider(String(localized: "\(cell.title)粗细"), Binding(get: { model.width(cell) }, set: { model.setWidth(cell, $0) }), 0...8, 0.25, "pt")
            if cell.corner == nil {
                slider(String(localized: "长度"), Binding(get: { model.span(cell) }, set: { model.setSpan(cell, $0) }), 0...100, 5, "%")
            }
            Toggle("圆头端点", isOn: Binding(get: { model.parts.round }, set: { if $0 != model.parts.round { model.round($0) } }))
        }
    }

    private func preset(_ title: LocalizedStringKey, help: LocalizedStringKey, select: StrokeModel.Cell, run: @escaping () -> Void) -> some View {
        Button {
            run()
            cell = select
        } label: {
            Text(title).frame(maxWidth: .infinity)
        }
        .help(help)
    }

    private var bar: some View {
        HStack(spacing: 2) {
            ForEach(Self.order.indices, id: \.self) { i in
                if i > 0 { Divider().frame(height: 16).padding(.horizontal, 2) }
                ForEach(Self.order[i], id: \.self) { button($0) }
            }
        }
        .padding(3)
        .background(.quaternary.opacity(0.5), in: RoundedRectangle(cornerRadius: 7))
    }

    private func button(_ c: StrokeModel.Cell) -> some View {
        let selected = c == cell, on = model.width(c) > 0
        let value = on ? "\(NumericField.format(model.width(c), step: 0.25)) pt" : String(localized: "不画")
        return Button { cell = c } label: {
            ZStack {
                if c != .all {
                    RoundedRectangle(cornerRadius: 2.5).strokeBorder(.secondary, lineWidth: 1).opacity(0.35).frame(width: 14, height: 14)
                }
                StrokeGlyph(cell: c)
                    .stroke(selected ? AnyShapeStyle(.tint) : on ? AnyShapeStyle(.primary) : AnyShapeStyle(.secondary),
                            style: StrokeStyle(lineWidth: 2, lineCap: .round, lineJoin: .round))
                    .opacity(selected || on ? 1 : 0.45)
                    .frame(width: 14, height: 14)
            }
            .frame(maxWidth: .infinity, minHeight: 28)
            .overlay(alignment: .bottom) {
                // 有描边的位置下面点一个小圆点
                if on, c != .all { Circle().fill(.tint).frame(width: 3.5, height: 3.5).padding(.bottom, 1.5) }
            }
            .background { if selected { RoundedRectangle(cornerRadius: 5).fill(.quaternary) } }
            .overlay { if selected { RoundedRectangle(cornerRadius: 5).strokeBorder(.tint, lineWidth: 1) } }
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .help(Text(verbatim: on && c.side != nil ? "\(c.title) · \(value) · \(Int(model.span(c)))%" : "\(c.title) · \(value)"))
        .accessibilityLabel(c.title)
        .accessibilityValue(value)
        .accessibilityAddTraits(selected ? .isSelected : [])
    }
}

/// 小方框上的一条边或一个角，“全部”是整圈
private struct StrokeGlyph: Shape {
    let cell: StrokeModel.Cell

    func path(in rect: CGRect) -> Path {
        let r = rect.insetBy(dx: 1, dy: 1)
        var p = Path()
        switch cell {
        case .all: p.addRoundedRect(in: r, cornerSize: CGSize(width: 2, height: 2))
        case .top: p.addLines([CGPoint(x: r.minX + 1, y: r.minY), CGPoint(x: r.maxX - 1, y: r.minY)])
        case .right: p.addLines([CGPoint(x: r.maxX, y: r.minY + 1), CGPoint(x: r.maxX, y: r.maxY - 1)])
        case .bottom: p.addLines([CGPoint(x: r.minX + 1, y: r.maxY), CGPoint(x: r.maxX - 1, y: r.maxY)])
        case .left: p.addLines([CGPoint(x: r.minX, y: r.minY + 1), CGPoint(x: r.minX, y: r.maxY - 1)])
        case .topLeft: p.addLines([CGPoint(x: r.minX, y: r.midY), CGPoint(x: r.minX, y: r.minY), CGPoint(x: r.midX, y: r.minY)])
        case .topRight: p.addLines([CGPoint(x: r.midX, y: r.minY), CGPoint(x: r.maxX, y: r.minY), CGPoint(x: r.maxX, y: r.midY)])
        case .bottomRight: p.addLines([CGPoint(x: r.maxX, y: r.midY), CGPoint(x: r.maxX, y: r.maxY), CGPoint(x: r.midX, y: r.maxY)])
        case .bottomLeft: p.addLines([CGPoint(x: r.midX, y: r.maxY), CGPoint(x: r.minX, y: r.maxY), CGPoint(x: r.minX, y: r.midY)])
        }
        return p
    }
}
