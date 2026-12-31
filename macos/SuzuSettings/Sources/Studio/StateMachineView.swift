import SwiftUI

/// 画布下面的“状态机”：左边选部件，右边上面是它的几种状态，下面一行一条切换条件。
/// 状态的样子在属性栏里改
struct StateMachineView: View {
    let studio: SceneStudio
    @State private var renaming: Int?
    @State private var name = ""

    private struct Row: Identifiable {
        let item: StructureItem, part: ScenePartID, count: Int
        var id: ScenePartID { part }
    }

    private var rows: [Row] {
        studio.structureGroups.flatMap(\.items).compactMap { item in
            guard !item.isDivider, let p = item.target.part, SceneStudio.reacts(p.kind) else { return nil }
            return Row(item: item, part: p, count: studio.scene?.prop(p, ["states"])?.items.count ?? 0)
        }
    }

    var body: some View {
        let rows = rows
        if rows.isEmpty {
            ContentUnavailableView {
                Label("没有可用的部件", systemImage: "point.3.connected.trianglepath.dotted")
            } description: {
                Text("可添加贴图、3D 模型或光晕，再为其设置状态。")
            }
        } else {
            GeometryReader { geo in
                // 窄的时候部件列表收成一个菜单
                let side = geo.size.width >= 480
                let layout = side ? AnyLayout(HStackLayout(spacing: 0)) : AnyLayout(VStackLayout(spacing: 0))
                layout {
                    if side {
                        ScrollView {
                            VStack(spacing: 3) { ForEach(rows) { partRow($0) } }.padding(8)
                        }
                        .frame(width: 172)
                    } else {
                        Picker("部件", selection: Binding(get: { studio.part }, set: { p in if let r = rows.first(where: { $0.part == p }) { studio.select(r.item.target) } })) {
                            if !rows.contains(where: { $0.part == studio.part }) { Text("未选择").tag(studio.part) }
                            ForEach(rows) { Text($0.item.name).tag(Optional($0.part)) }
                        }
                        .padding(.horizontal, 12)
                        .padding(.vertical, 6)
                    }
                    Divider().opacity(0.6)
                    Group {
                        if let row = rows.first(where: { $0.part == studio.part }) {
                            if row.count > 0 { machine(geo.size.width - (side ? 173 : 0)) } else { empty(row.item.name) }
                        } else {
                            Text("请选择一个部件。").font(.callout).foregroundStyle(.secondary)
                        }
                    }
                    .frame(maxWidth: .infinity, maxHeight: .infinity)
                }
            }
            .controlSize(.small)
        }
    }

    // MARK: 部件

    private func partRow(_ row: Row) -> some View {
        let on = studio.part == row.part
        return Button { studio.select(row.item.target) } label: {
            HStack(spacing: 8) {
                Image(systemName: row.item.symbol).foregroundStyle(on ? AnyShapeStyle(.tint) : AnyShapeStyle(.secondary)).frame(width: 18)
                Text(row.item.name).fontWeight(on ? .semibold : .regular).lineLimit(1)
                Spacer(minLength: 0)
                if row.count > 0 {
                    Text("\(row.count)").font(.caption).monospacedDigit().foregroundStyle(.secondary)
                        .padding(.horizontal, 6)
                        .background(Color.primary.opacity(0.08), in: Capsule())
                        .accessibilityLabel(String(localized: "\(row.count) 个状态"))
                }
            }
            .padding(.horizontal, 8)
            .frame(maxWidth: .infinity, minHeight: 28, alignment: .leading)
            .background(on ? AnyShapeStyle(.tint.opacity(0.18)) : AnyShapeStyle(.clear), in: RoundedRectangle(cornerRadius: 7))
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityAddTraits(on ? .isSelected : [])
    }

    private func empty(_ part: String) -> some View {
        VStack(spacing: 10) {
            Text("“\(part)”尚未设置状态机。").font(.callout).foregroundStyle(.secondary)
            Button("添加状态机") { studio.setStates(on: true) }.disabled(!studio.editable)
        }
    }

    // MARK: 状态与切换

    private func machine(_ width: CGFloat) -> some View {
        let names = studio.stateNames
        return ScrollView {
            VStack(alignment: .leading, spacing: 8) {
                HStack {
                    Text("状态").font(.headline)
                    Spacer()
                    preview
                    Button("添加状态") { studio.addState() }.disabled(names.count >= SceneStudio.maxStates)
                    Menu { Button("移除状态机", role: .destructive) { studio.setStates(on: false) } } label: { Image(systemName: "ellipsis") }
                        .menuIndicator(.hidden)
                        .fixedSize()
                        .accessibilityLabel(String(localized: "更多"))
                }
                LazyVGrid(columns: [GridItem(.adaptive(minimum: 104), spacing: 6)], alignment: .leading, spacing: 6) {
                    chip(String(localized: "自动运行"), "play.fill", on: studio.shownState == nil) { studio.shownState = nil }
                    ForEach(names.indices, id: \.self) { stateChip($0, names) }
                }
                Divider().padding(.vertical, 2)
                HStack {
                    Text("过渡").font(.headline)
                    if studio.stateMoves.count > 1 { Text("多个过渡同时满足时，按列表顺序优先执行。").font(.caption).foregroundStyle(.secondary).lineLimit(1) }
                    Spacer()
                    Button("添加过渡") { studio.addStateMove() }.disabled(studio.stateMoves.count >= SceneStudio.maxStateMoves)
                }
                ForEach(studio.stateMoves.indices, id: \.self) { moveRow($0, names, wide: width >= 560) }
            }
            .padding(12)
        }
        .disabled(!studio.editable)
        .alert("重命名状态", isPresented: Binding(get: { renaming != nil }, set: { if !$0 { renaming = nil } })) {
            TextField("名称", text: $name)
            Button("确定") { if let i = renaming { studio.renameState(i, name) } }
            Button("取消", role: .cancel) {}
        }
    }

    /// 模拟一件事，看各部件怎么换
    private var preview: some View {
        Menu("模拟触发") {
            ForEach([(3, String(localized: "输入")), (1, String(localized: "切换候选")), (2, String(localized: "翻页")), (0, String(localized: "出现"))], id: \.0) { e in
                Button(e.1) {
                    studio.shownState = nil
                    studio.playAction?(Int32(e.0))
                }
            }
        }
        .fixedSize()
    }

    private func chip(_ title: String, _ symbol: String?, on: Bool, _ act: @escaping () -> Void) -> some View {
        Button(action: act) {
            HStack(spacing: 5) {
                if let symbol { Image(systemName: symbol).font(.system(size: 9)).foregroundStyle(on ? AnyShapeStyle(.tint) : AnyShapeStyle(.secondary)) }
                Text(title).fontWeight(on ? .semibold : .regular).lineLimit(1)
            }
            .padding(.horizontal, 8)
            .frame(maxWidth: .infinity, minHeight: 28)
            .background(on ? AnyShapeStyle(.tint.opacity(0.2)) : AnyShapeStyle(Color.primary.opacity(0.05)), in: RoundedRectangle(cornerRadius: 7))
            .overlay(RoundedRectangle(cornerRadius: 7).strokeBorder(on ? AnyShapeStyle(.tint.opacity(0.5)) : AnyShapeStyle(.clear), lineWidth: 1))
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityAddTraits(on ? .isSelected : [])
    }

    private func stateChip(_ i: Int, _ names: [String]) -> some View {
        chip(names[i], i == 0 ? "flag.fill" : nil, on: studio.shownState == i) { studio.shownState = i }
            .help(i == 0 ? "默认状态，候选框出现时由此进入" : "在画布中预览此状态，并在属性栏中编辑")
            .contextMenu {
                Button("重命名…") {
                    name = names[i]
                    renaming = i
                }
                Button("设为默认状态") { studio.startWithState(i) }.disabled(i == 0)
                Divider()
                Button("删除", role: .destructive) { studio.removeState(i) }.disabled(names.count < 2)
            }
    }

    /// 从哪个状态、什么时候、换到哪个
    @ViewBuilder private func moveRow(_ i: Int, _ names: [String], wide: Bool) -> some View {
        if studio.stateMoves.indices.contains(i) {
            let move = studio.stateMoves[i], cue = studio.moveCue(i)
            HStack(spacing: 6) {
                Picker("源状态", selection: Binding(get: { move["from"]?.string ?? "" }, set: { studio.setMoveEnd(i, "from", $0) })) {
                    Text("任意状态").tag("")
                    ForEach(names, id: \.self) { Text($0).tag($0) }
                }
                .frame(width: wide ? 130 : nil, alignment: .leading)
                HStack(spacing: 4) {
                    Picker("触发条件", selection: Binding(get: { cue }, set: { studio.setMoveCue(i, $0) })) {
                        ForEach(studio.stateCues, id: \.id) { Text($0.title).tag($0.id) }
                        if cue == "leave", studio.anchor != "item" { Text("取消选中").tag("leave") }
                    }
                    .fixedSize()
                    if cue == "after" {
                        NumericField(title: String(localized: "延时"), value: studio.number(["next", "\(i)", "after"], 3), range: 0.05...600, step: 0.5) { studio.setNumber(["next", "\(i)", "after"], $0) }
                        Text("s").foregroundStyle(.secondary).fixedSize()
                    }
                }
                .frame(width: wide ? 200 : nil, alignment: .leading)
                Image(systemName: "arrow.right").foregroundStyle(.secondary).accessibilityHidden(true)
                Picker("目标状态", selection: Binding(get: { move["to"]?.string ?? "" }, set: { studio.setMoveEnd(i, "to", $0) })) {
                    ForEach(names, id: \.self) { Text($0).tag($0) }
                }
                .frame(width: wide ? 130 : nil, alignment: .leading)
                Spacer(minLength: 0)
                Button { studio.raiseStateMove(i) } label: { Label("上移", systemImage: "arrow.up").labelStyle(.iconOnly) }.disabled(i == 0).help("上移")
                Button { studio.removeStateMove(i) } label: { Label("删除", systemImage: "trash").labelStyle(.iconOnly) }.help("删除")
            }
            .labelsHidden()
            .buttonStyle(.borderless)
            .padding(.horizontal, 8)
            .padding(.vertical, 5)
            .background(Color.primary.opacity(0.04), in: RoundedRectangle(cornerRadius: 8))
        }
    }
}
