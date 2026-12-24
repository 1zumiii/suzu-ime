import AppKit
import SwiftUI

// MARK: - 已学习词汇：搜索、筛选、多选与删除

struct LearnedWordsSheet: View {
    @Environment(\.dismiss) private var dismiss
    @Environment(\.syzygyActive) private var syzygyActive
    @ObservedObject var store: LearnedWordsStore
    @State private var filter: LearnedFilter
    @State private var lastToggled: String?
    @State private var clearing = false
    @State private var deleting = false
    @State private var selecting = false
    @State private var hoveredId: String?
    @State private var hoveredTrashId: String?
    @FocusState private var searchFocused: Bool
    /// 滚动条常驻时占去一截宽度，表头照着让开
    @State private var rowsWidth: CGFloat?

    init(store: LearnedWordsStore, range: LearnedRange) {
        self.store = store
        _filter = State(initialValue: LearnedFilter(range: range))
    }

    private var isMultiSelect: Bool { selecting || store.selectedCount > 0 }
    private var isDateFiltered: Bool { filter.range != .all }

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            // 顶部标题 + 胶囊搜索框
            HStack(alignment: .center, spacing: 10) {
                Text("已学习词汇")
                    .font(.title3.weight(.semibold))
                Text(filter.sameWords(LearnedFilter()) ? "\(store.allTotal) 条" : "\(store.total) / \(store.allTotal) 条")
                    .font(.caption.weight(.medium))
                    .monospacedDigit()
                    .foregroundStyle(.secondary)
                    .padding(.horizontal, 8)
                    .padding(.vertical, 3)
                    .background(Color.primary.opacity(0.06), in: Capsule())
                Spacer()
                searchField
            }

            toolbar

            list
                .frame(maxHeight: .infinity)
                .background(SyzygyTheme.cardSurface(syzygyActive: syzygyActive), in: RoundedRectangle(cornerRadius: 10))
                .clipShape(RoundedRectangle(cornerRadius: 10))
                .overlay(RoundedRectangle(cornerRadius: 10).stroke(Color.primary.opacity(0.07), lineWidth: 1))

            HStack {
                if let error = store.error {
                    Text(error).font(.caption).foregroundStyle(Color(nsColor: .systemRed))
                } else {
                    Text(isMultiSelect ? "按住 Shift 可连续多选" : "悬停单条可删除，或点击多选批量管理")
                        .font(.caption)
                        .foregroundStyle(.tertiary)
                }
                Spacer()
                Button("完成") { dismiss() }
                    .buttonStyle(.borderedProminent)
                    .keyboardShortcut(.cancelAction)
            }
        }
        .padding(20)
        .frame(width: 680, height: 540)
        .background(NoInitialFocus(trigger: true))
        .task(id: filter) {
            if !filter.query.isEmpty { try? await Task.sleep(for: .milliseconds(180)) }
            if !Task.isCancelled { store.load(filter) }
        }
        .confirmationDialog("清空全部已学习词汇？", isPresented: $clearing) {
            Button("清空", role: .destructive) {
                store.clear()
                selecting = false
            }
        } message: {
            Text("学习记录也会一并清空，无法恢复，之后会重新学习。候选映射不受影响。")
        }
        .confirmationDialog("删除选中的 \(store.selectedCount) 条词汇？", isPresented: $deleting) {
            Button("删除", role: .destructive) {
                store.removeSelected()
                selecting = false
            }
        } message: {
            Text("删除后不再出现，也不会再自动学习。")
        }
    }

    // MARK: - 搜索框

    private var searchField: some View {
        HStack(spacing: 6) {
            Image(systemName: "magnifyingglass")
                .font(.system(size: 12, weight: .medium))
                .foregroundStyle(.secondary)
            TextField("搜索词汇或拼音", text: $filter.query)
                .textFieldStyle(.plain)
                .font(.callout)
                .focused($searchFocused)
            if !filter.query.isEmpty {
                Button { filter.query = "" } label: {
                    Image(systemName: "xmark.circle.fill")
                        .font(.system(size: 12))
                        .foregroundStyle(.tertiary)
                }
                .buttonStyle(.plain)
                .help("清除搜索")
            }
        }
        .padding(.horizontal, 10)
        .padding(.vertical, 6)
        .frame(width: 230)
        .background(Color.primary.opacity(0.055), in: RoundedRectangle(cornerRadius: 8))
        .overlay(
            RoundedRectangle(cornerRadius: 8)
                .stroke(searchFocused ? AnyShapeStyle(.tint.opacity(0.65)) : AnyShapeStyle(Color.primary.opacity(0.08)), lineWidth: 1)
        )
    }

    // MARK: - 工具栏：常规筛选 vs 多选操作

    private var toolbar: some View {
        HStack(spacing: 8) {
            if isMultiSelect {
                Text("已选 \(store.selectedCount) 条")
                    .font(.callout.weight(.medium))
                    .monospacedDigit()
                Button("取消选择") {
                    store.selection = LearnedSelection()
                    selecting = false
                }
                .buttonStyle(.plain)
                .font(.callout)
                .foregroundStyle(.secondary)
                .padding(.horizontal, 8)
                .padding(.vertical, 4)
                .background(Color.primary.opacity(0.06), in: RoundedRectangle(cornerRadius: 6))

                Spacer()

                Button {
                    if store.selectedEverything { clearing = true } else { deleting = true }
                } label: {
                    Label("删除所选…", systemImage: "trash")
                        .font(.callout.weight(.medium))
                        .foregroundStyle(store.selectedCount > 0 ? Color(nsColor: .systemRed) : .secondary)
                        .padding(.horizontal, 10)
                        .padding(.vertical, 5)
                        .background(
                            (store.selectedCount > 0 ? Color(nsColor: .systemRed).opacity(0.12) : Color.primary.opacity(0.05)),
                            in: RoundedRectangle(cornerRadius: 7)
                        )
                }
                .buttonStyle(.plain)
                .disabled(store.selectedCount == 0 || store.busy)
            } else {
                // 日期筛选（仅在选中特定范围时亮主题色）
                HStack(spacing: 0) {
                    Menu {
                        Picker("学习日期", selection: $filter.range) {
                            ForEach([LearnedRange.all, .recent(7), .recent(30)], id: \.self) { Text($0.title).tag($0) }
                        }
                        .labelsHidden()
                        .pickerStyle(.inline)
                        Picker("按天", selection: $filter.range) {
                            ForEach(store.days, id: \.day) { d in
                                Text("\(LearnedDate.title(d.day))（\(d.count) 条）").tag(LearnedRange.day(d.day))
                            }
                        }
                        .pickerStyle(.inline)
                    } label: {
                        HStack(spacing: 5) {
                            Image(systemName: "calendar")
                                .font(.system(size: 11, weight: .medium))
                            Text(filter.range.title)
                                .font(.callout)
                            Image(systemName: "chevron.down")
                                .font(.system(size: 9, weight: .semibold))
                                .opacity(0.7)
                        }
                        .foregroundStyle(isDateFiltered ? AnyShapeStyle(.tint) : AnyShapeStyle(.primary.opacity(0.85)))
                        .padding(.horizontal, 10)
                        .padding(.vertical, 5)
                    }
                    .menuStyle(.borderlessButton)
                    .menuIndicator(.hidden)
                    .fixedSize()

                    if isDateFiltered {
                        Button { filter.range = .all } label: {
                            Image(systemName: "xmark")
                                .font(.system(size: 9, weight: .bold))
                                .foregroundStyle(.tint)
                                .padding(.trailing, 8)
                                .padding(.vertical, 5)
                                .contentShape(Rectangle())
                        }
                        .buttonStyle(.plain)
                        .help("显示全部日期")
                    }
                }
                .background(
                    isDateFiltered ? AnyShapeStyle(.tint.opacity(0.14)) : AnyShapeStyle(Color.primary.opacity(0.055)),
                    in: RoundedRectangle(cornerRadius: 7)
                )
                .overlay(
                    RoundedRectangle(cornerRadius: 7)
                        .stroke(isDateFiltered ? AnyShapeStyle(.tint.opacity(0.28)) : AnyShapeStyle(Color.primary.opacity(0.07)), lineWidth: 1)
                )

                // 排序菜单（中性低调）
                Menu {
                    Picker("排序", selection: $filter.sort) {
                        Text("最近学习").tag(LearnedFilter.Sort.recent)
                        Text("学习次数").tag(LearnedFilter.Sort.count)
                    }
                    .labelsHidden()
                    .pickerStyle(.inline)
                } label: {
                    HStack(spacing: 5) {
                        Image(systemName: "arrow.up.arrow.down")
                            .font(.system(size: 10, weight: .medium))
                        Text(filter.sort == .recent ? "最近学习" : "学习次数")
                            .font(.callout)
                        Image(systemName: "chevron.down")
                            .font(.system(size: 9, weight: .semibold))
                            .opacity(0.7)
                    }
                    .foregroundStyle(.primary.opacity(0.85))
                    .padding(.horizontal, 10)
                    .padding(.vertical, 5)
                    .background(Color.primary.opacity(0.055), in: RoundedRectangle(cornerRadius: 7))
                    .overlay(RoundedRectangle(cornerRadius: 7).stroke(Color.primary.opacity(0.07), lineWidth: 1))
                }
                .menuStyle(.borderlessButton)
                .menuIndicator(.hidden)
                .fixedSize()

                Spacer()

                // 多选入口
                Button {
                    withAnimation(.easeInOut(duration: 0.14)) { selecting = true }
                } label: {
                    Text("多选")
                        .font(.callout)
                        .foregroundStyle(.secondary)
                        .padding(.horizontal, 10)
                        .padding(.vertical, 5)
                        .background(Color.primary.opacity(0.05), in: RoundedRectangle(cornerRadius: 7))
                }
                .buttonStyle(.plain)
                .disabled(store.total == 0)

                // 更多操作（收纳高危“清空词汇”，避免误触与视觉喧宾夺主）
                Menu {
                    Button("清空词汇…", role: .destructive) { clearing = true }
                        .disabled(!store.canClear)
                } label: {
                    Image(systemName: "ellipsis")
                        .font(.system(size: 13, weight: .medium))
                        .foregroundStyle(.secondary)
                        .frame(width: 28, height: 26)
                        .background(Color.primary.opacity(0.05), in: RoundedRectangle(cornerRadius: 7))
                        .contentShape(Rectangle())
                }
                .menuStyle(.borderlessButton)
                .menuIndicator(.hidden)
                .fixedSize()
                .accessibilityLabel("更多操作")
            }
        }
        .frame(height: 28)
    }

    // MARK: - 列表

    private var emptyNote: LocalizedStringKey {
        if store.allTotal == 0 { return "还没有学习到词汇。继续输入，常用表达会出现在这里。" }
        // 只留最近的一批词，更早的日子只剩次数；之后又打过的词算在后来那天
        if case .day(let day) = filter.range, filter.query.isEmpty, store.activity.contains(where: { $0.day == day && $0.count > 0 }) {
            return "这一天只保留了学习次数，词汇已被后来学习的内容取代。"
        }
        return "没有符合条件的词汇。"
    }

    private var list: some View {
        VStack(spacing: 0) {
            HStack(spacing: 12) {
                if isMultiSelect {
                    Toggle("全选", isOn: Binding(
                        get: { store.total > 0 && store.selectedCount == store.total },
                        set: { store.selection.setAll($0) }
                    ))
                    .labelsHidden()
                    .toggleStyle(.checkbox)
                    .disabled(store.total == 0)
                    .help("全选符合筛选条件的词汇")
                }
                Text("词汇").frame(width: 176, alignment: .leading)
                Text("拼音").frame(maxWidth: .infinity, alignment: .leading)
                Text("学习次数").frame(width: 60, alignment: .trailing)
                Text("最近学习").frame(width: 72, alignment: .trailing)
                Color.clear.frame(width: 26, height: 1)
            }
            .font(.caption.weight(.medium))
            .foregroundStyle(.secondary)
            .padding(.horizontal, 16)
            .padding(.vertical, 9)
            .frame(maxWidth: store.entries.isEmpty ? nil : rowsWidth)
            .frame(maxWidth: .infinity, alignment: .leading)
            .background(Color.primary.opacity(0.025))

            Divider().opacity(0.7)

            if store.entries.isEmpty {
                Group {
                    if store.loading { ProgressView() } else if store.error == nil {
                        Text(emptyNote)
                    }
                }
                .font(.callout)
                .foregroundStyle(.secondary)
                .frame(maxWidth: .infinity, maxHeight: .infinity)
            } else {
                ScrollView {
                    LazyVStack(spacing: 0) {
                        ForEach(Array(store.entries.enumerated()), id: \.element.id) { idx, word in
                            row(word)
                            if idx < store.entries.count - 1 {
                                Divider().opacity(0.45).padding(.leading, 16)
                            }
                        }
                        if store.hasMore {
                            ProgressView().controlSize(.small).padding(10)
                                .onAppear { store.loadMore() }
                                .id(store.entries.count)
                        }
                    }
                    .onGeometryChange(for: CGFloat.self) { $0.size.width } action: { rowsWidth = $0 }
                }
            }
        }
    }

    private func row(_ word: LearnedWord) -> some View {
        let on = store.selection.contains(word.id)
        let hovered = hoveredId == word.id
        let trashHovered = hoveredTrashId == word.id

        return HStack(spacing: 12) {
            if isMultiSelect {
                Toggle(word.text, isOn: Binding(get: { on }, set: { toggle(word, $0) }))
                    .labelsHidden()
                    .toggleStyle(.checkbox)
            }
            Text(word.text)
                .fontWeight(.medium)
                .lineLimit(1)
                .frame(width: 176, alignment: .leading)
            Text(word.pinyin)
                .foregroundStyle(.secondary)
                .lineLimit(1)
                .frame(maxWidth: .infinity, alignment: .leading)
            Text("\(word.count)")
                .font(.callout.monospacedDigit())
                .foregroundStyle(.secondary)
                .frame(width: 60, alignment: .trailing)
            Text(LearnedDate.title(word.day))
                .font(.callout)
                .foregroundStyle(.tertiary)
                .lineLimit(1)
                .frame(width: 72, alignment: .trailing)

            Group {
                if hovered && !isMultiSelect {
                    Button { store.remove(word) } label: {
                        Image(systemName: "trash")
                            .font(.system(size: 12.5))
                            .foregroundStyle(trashHovered ? Color(nsColor: .systemRed) : .secondary)
                            .frame(width: 26, height: 24)
                            .background(
                                trashHovered ? Color(nsColor: .systemRed).opacity(0.12) : .clear,
                                in: RoundedRectangle(cornerRadius: 6)
                            )
                            .contentShape(Rectangle())
                    }
                    .buttonStyle(.plain)
                    .disabled(store.busy)
                    .onHover { hoveredTrashId = $0 ? word.id : (hoveredTrashId == word.id ? nil : hoveredTrashId) }
                    .help("删除后不再出现，也不会再自动学习")
                    .accessibilityLabel("删除 \(word.text)")
                } else {
                    Color.clear.frame(width: 26, height: 24)
                }
            }
        }
        .padding(.horizontal, 16)
        .padding(.vertical, 8)
        .background {
            if on {
                Rectangle().fill(.tint.opacity(0.14))
            } else if hovered {
                Rectangle().fill(Color.primary.opacity(0.04))
            }
        }
        .contentShape(Rectangle())
        .onHover { isOver in
            hoveredId = isOver ? word.id : (hoveredId == word.id ? nil : hoveredId)
            if !isOver && hoveredTrashId == word.id { hoveredTrashId = nil }
        }
        .onTapGesture {
            if isMultiSelect || NSEvent.modifierFlags.contains(.command) || NSEvent.modifierFlags.contains(.shift) {
                if !selecting { selecting = true }
                toggle(word, !on)
            }
        }
        .contextMenu {
            Button("复制词汇") {
                NSPasteboard.general.clearContents()
                NSPasteboard.general.setString(word.text, forType: .string)
            }
            Divider()
            Button("删除", role: .destructive) { store.remove(word) }
                .disabled(store.busy)
        }
    }

    /// 按住 Shift 时，从上次点的那条一直选到这条
    private func toggle(_ word: LearnedWord, _ on: Bool) {
        var ids = [word.id]
        if NSEvent.modifierFlags.contains(.shift),
           let a = store.entries.firstIndex(where: { $0.id == lastToggled }),
           let b = store.entries.firstIndex(where: { $0.id == word.id }) {
            ids = store.entries[min(a, b)...max(a, b)].map(\.id)
        }
        store.selection.set(ids, on)
        lastToggled = word.id
    }
}
